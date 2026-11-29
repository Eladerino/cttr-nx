#!/bin/bash
# Builds the release zip: dist/cttr-nx-<version>.zip, laid out like the SD card
# (switch/cttr-ps2/...), so players unzip it onto the root of the card and the
# in-app updater can install it in place.
#
# The zip is assembled fresh, file by file, from a fixed list. Only the NRO
# comes from the build output; everything else comes from this repository.
# Nothing from a games/ folder, no logs and no diagnostic shaders can get in:
# the finished zip is listed and checked against the same list before it is
# kept.
#
# Usage: release/package.sh [path/to/cttr-nx.nro]
#   default NRO: build-switch-deko/cttr-nx.nro (deko-build.sh's output)
# Environment:
#   CACERT   a Mozilla CA bundle to ship as cacert.pem (the updater's HTTPS
#            needs it). Default: downloaded once from curl.se into
#            build-release/cacert.pem and reused.
#   SHADERS  folder of .dksh files to ship (default: the prebuilt set,
#            verified against its SHA256SUMS).
set -euo pipefail
cd "$(dirname "$0")/.."

VERSION=$(tr -d ' \r\n' < VERSION)
[[ $VERSION =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?$ ]] || { echo "VERSION '$VERSION' is not X.Y.Z" >&2; exit 1; }
NRO=${1:-build-switch-deko/cttr-nx.nro}
SHADERS=${SHADERS:-runtime/src/gs/gpu/card_shaders/prebuilt}
WORK=build-release
DIST=dist
ZIP=$DIST/cttr-nx-$VERSION.zip
APP=switch/cttr-ps2

die() { echo "package: $*" >&2; exit 1; }

# --- the NRO: right file, right version ---------------------------------
[ -f "$NRO" ] || die "missing $NRO (run deko-build.sh first, or pass the NRO path)"
[ "$(dd if="$NRO" bs=1 skip=16 count=4 2>/dev/null)" = NRO0 ] || die "$NRO is not an NRO"
# The NACP sits in the NRO's asset section: name, author and version strings.
grep -aq 'Nyxborn and Elad' "$NRO" || die "$NRO has no 'Nyxborn and Elad' author string (wrong NACP?)"
grep -aq "$VERSION" "$NRO" || die "$NRO does not carry version $VERSION (rebuild after changing VERSION)"
strings -n 8 "$NRO" | grep "cttr-nx-updater" >/dev/null || die "$NRO was built without the updater (switch/updater_cttr.cpp)"

# --- the CA bundle --------------------------------------------------------
mkdir -p "$WORK"
if [ -z "${CACERT:-}" ]; then
    CACERT=$WORK/cacert.pem
    if [ ! -s "$CACERT" ]; then
        echo "fetching the Mozilla CA bundle (curl.se/ca/cacert.pem)"
        curl -fsSL -o "$CACERT.part" https://curl.se/ca/cacert.pem
        mv "$CACERT.part" "$CACERT"
    fi
fi
grep -q 'BEGIN CERTIFICATE' "$CACERT" || die "$CACERT is not a PEM bundle"

# --- shaders: the production set only -----------------------------------
if [ -f "$SHADERS/SHA256SUMS" ]; then
    ( cd "$SHADERS" && sha256sum --quiet -c SHA256SUMS ) || die "shader set does not match $SHADERS/SHA256SUMS"
    mapfile -t SHADER_LIST < <(awk '{print $2}' "$SHADERS/SHA256SUMS")
else
    mapfile -t SHADER_LIST < <(cd "$SHADERS" && ls *.dksh)
fi
[ ${#SHADER_LIST[@]} -gt 0 ] || die "no shaders in $SHADERS"

# --- assemble -------------------------------------------------------------
STAGE=$WORK/stage
rm -rf "$STAGE"
mkdir -p "$STAGE/$APP/shaders" "$STAGE/$APP/licenses"
cp "$NRO" "$STAGE/$APP/cttr-nx.nro"
cp release/config.txt "$STAGE/$APP/config.txt"
cp assets/prompts/prompts.bin "$STAGE/$APP/prompts.bin"
cp release/README.md "$STAGE/$APP/README.md"
cp "$CACERT" "$STAGE/$APP/cacert.pem"
for s in "${SHADER_LIST[@]}"; do cp "$SHADERS/$s" "$STAGE/$APP/shaders/$s"; done
cp LICENSE "$STAGE/$APP/licenses/LICENSE.txt"
cp NOTICE.md "$STAGE/$APP/licenses/NOTICE.md"
cp LICENSES/*.txt "$STAGE/$APP/licenses/"
cp release/licenses-extra/*.txt "$STAGE/$APP/licenses/"

# --- check the set against the list --------------------------------------
expected=$(
    printf '%s\n' "$APP/cttr-nx.nro" "$APP/config.txt" "$APP/prompts.bin" "$APP/README.md" "$APP/cacert.pem"
    for s in "${SHADER_LIST[@]}"; do echo "$APP/shaders/$s"; done
    echo "$APP/licenses/LICENSE.txt"; echo "$APP/licenses/NOTICE.md"
    for f in LICENSES/*.txt release/licenses-extra/*.txt; do echo "$APP/licenses/$(basename "$f")"; done
)
actual=$(cd "$STAGE" && find . -type f | sed 's|^\./||')
diff <(sort <<<"$expected") <(sort <<<"$actual") || die "staged set differs from the expected list"
if grep -E -i '(^|/)games/|\.log$|\.ps2$|\.iso$|SLUS|keys\.ini|patches' <<<"$actual"; then die "player or game files in the stage"; fi

# --- zip ------------------------------------------------------------------
# -D: no directory entries. The updater requires every entry to start with
# switch/cttr-ps2/, so a bare "switch/" entry would make it refuse the zip.
# -X: no extra attributes, so the same inputs give the same bytes.
mkdir -p "$DIST"
rm -f "$ZIP"
( cd "$STAGE" && find switch -type f | LC_ALL=C sort | TZ=UTC zip -q -X -D -9 "../../$ZIP" -@ )
listed=$(unzip -Z1 "$ZIP")
diff <(sort <<<"$expected") <(sort <<<"$listed") || die "zip contents differ from the expected list"
grep -v "^$APP/" <<<"$listed" && die "zip has entries outside $APP/"
( cd "$DIST" && sha256sum "$(basename "$ZIP")" > "$(basename "$ZIP").sha256" )

echo
echo "release zip: $ZIP ($(stat -c %s "$ZIP") bytes)"
echo "  NRO sha256: $(sha256sum "$NRO" | cut -d' ' -f1)"
echo "  zip sha256: $(cut -d' ' -f1 "$ZIP.sha256")"
echo
echo "Publish: a GitHub release tagged v$VERSION on Eladerino/CTTR-NX with this zip attached."
echo "The in-app updater picks the newest release tag above its own version and downloads"
echo "the asset whose name starts with cttr-nx and ends in .zip."
