#!/bin/bash
# Builds the release deko3d library the Switch build links (build-deko3d/lib/libdeko3d.a): devkitPro's deko3d 0.5.0 with the
# local fixes in switch/deko3d/fixes.patch, compiled with -mtp=soft like the rest of the NRO. devkitPro's own libdeko3d.a has
# neither fix and reads the thread pointer directly. See switch/deko3d/README.md.
#
# The source is fetched from GitHub (tag v0.5.0) and checked against a pinned sha256 of its files. To build from a copy you
# already have, set DEKO3D_SRC to the unpacked upstream folder (the one holding include/ and source/); it is checked the same way.
# Same variables as deko-build.sh: DEVKITPRO. Output: $OUT (default build-deko3d/).
cd "$(dirname "$0")/.." || exit 1
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
DKA64="${DEVKITPRO}/devkitA64"
CXX="${CXX:-$DKA64/bin/aarch64-none-elf-g++}"
AR="${AR:-$DKA64/bin/aarch64-none-elf-ar}"
OUT="${OUT:-build-deko3d}"
URL=https://github.com/devkitPro/deko3d/archive/refs/tags/v0.5.0.tar.gz
# sha256 of the list "sha256sum <file>" over include/, source/ and LICENSE, sorted by name (C locale)
FILES_SHA256=41ed33d79dbfa8a7cf72fe0f78694d99ee811035a638731c1435192aa7cc0536
HERE=switch/deko3d
[ -x "$CXX" ] || { echo "devkitA64 g++ not found: $CXX (set DEVKITPRO)" >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT/obj" "$OUT/lib"
SRC="$OUT/src"
if [ -n "${DEKO3D_SRC:-}" ]; then
    mkdir -p "$SRC"; cp -a "$DEKO3D_SRC/include" "$DEKO3D_SRC/source" "$DEKO3D_SRC/LICENSE" "$SRC/" || exit 1
else
    curl -fsSL "$URL" -o "$OUT/deko3d-0.5.0.tar.gz" || { echo "download failed: $URL" >&2; exit 1; }
    mkdir -p "$SRC"
    tar -xzf "$OUT/deko3d-0.5.0.tar.gz" -C "$SRC" --strip-components=1 deko3d-0.5.0/include deko3d-0.5.0/source deko3d-0.5.0/LICENSE || exit 1
fi
have=$(cd "$SRC" && find include source LICENSE -type f | LC_ALL=C sort | xargs sha256sum | sha256sum | cut -d' ' -f1)
[ "$have" = "$FILES_SHA256" ] || { echo "deko3d sources do not match deko3d 0.5.0 (files sha256 $have, want $FILES_SHA256)" >&2; exit 1; }
(cd "$SRC" && patch -p1 --no-backup-if-mismatch) < "$HERE/fixes.patch" || { echo "fixes.patch does not apply" >&2; exit 1; }
# the headers upstream's Makefile generates with dekotools, which devkitA64 does not ship
cp -a "$HERE/generated" "$SRC/generated"

INC="-I$SRC/include -I$SRC/generated -I$SRC/source -I$SRC/source/maxwell -I$DEVKITPRO/libnx/include"
FLAGS="-O2 -fno-rtti -fno-exceptions -std=gnu++17 -D__DK_INTERNAL__ -D__SWITCH__ -fPIE -march=armv8-a+fp+simd -mtune=cortex-a57 -mtp=soft -Wall -DNDEBUG=1 $INC"
fail=0
for src in "$SRC"/source/*.cpp "$SRC"/source/maxwell/*.cpp; do
    "$CXX" $FLAGS -c "$src" -o "$OUT/obj/$(basename "$src" .cpp).o" || fail=1
done
[ $fail = 0 ] || { echo "DEKO3D_BUILD_FAILED" >&2; exit 1; }
(cd "$OUT/obj" && LC_ALL=C "$AR" rcsD ../lib/libdeko3d.a $(LC_ALL=C ls *.o)) || exit 1
echo "DEKO3D_OK $OUT/lib/libdeko3d.a sha256 $(sha256sum "$OUT/lib/libdeko3d.a" | cut -d' ' -f1) members $("$AR" t "$OUT/lib/libdeko3d.a" | wc -l)"
