#!/bin/bash
# Host test for the in-app updater (see updater_host_test.cpp). Needs g++, zip and minizip:
# either the system's (libminizip-dev) or the source folder from zlib's contrib/minizip,
# given as MINIZIP_SRC=/path/to/zlib-x.y.z/contrib/minizip.
set -euo pipefail
cd "$(dirname "$0")/../.."
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
ROOT=$W/sd/switch/cttr-ps2

if [ -n "${MINIZIP_SRC:-}" ]; then
    mkdir -p "$W/inc/minizip"
    cp "$MINIZIP_SRC"/unzip.h "$MINIZIP_SRC"/ioapi.h "$MINIZIP_SRC"/crypt.h "$W/inc/minizip/"
    MZ="-I$W/inc -I$MINIZIP_SRC $MINIZIP_SRC/unzip.c $MINIZIP_SRC/ioapi.c -lz"
else
    MZ="-lminizip -lz"
fi
g++ -std=c++17 -O1 -Wall -Wextra -Wno-unused-parameter -Iswitch -DCTTR_NX_VERSION='"0.1.0"' -DCTTR_UPDATE_ROOT="\"$ROOT\"" \
    tests/updater/updater_host_test.cpp switch/self_updater.cpp switch/updater_cttr.cpp \
    -x c $MZ -x none -pthread -o "$W/t" 2> "$W/build.txt" || { cat "$W/build.txt"; exit 1; }

# A fake release laid out the way release/package.sh lays one out (no directory entries).
P=$W/pkg/switch/cttr-ps2
mkdir -p "$P/shaders" "$P/games/cttr_us"
{ printf 'XXXXXXXXXXXXXXXXNRO0'; head -c 100000 /dev/zero; } > "$P/cttr-nx.nro"
echo NEW > "$P/shaders/raster.dksh"
echo "PS2_SCALE=1" > "$P/config.txt"
echo HOSTILE > "$P/games/cttr_us/memcard.ps2"   # a release must never be able to write here
echo HOSTILE > "$P/stderr.log"
( cd "$W/pkg" && find switch -type f | sort | zip -q -X -D "$W/good.zip" -@ )
( cd "$W/pkg" && zip -q -X -r "$W/bad.zip" switch )   # with directory entries: must be refused

json() {  # zip -> release list naming it
    local sum size; sum=$(sha256sum "$1" | cut -d' ' -f1); size=$(stat -c %s "$1")
    cat > "$2" <<J
[{"tag_name":"v0.0.9","draft":false,"assets":[]},
 {"tag_name":"v0.2.0","draft":false,"assets":[{"name":"cttr-nx-0.2.0.zip.sha256","size":90,"browser_download_url":"https://x/sum","digest":null},
  {"name":"cttr-nx-0.2.0.zip","size":$size,"browser_download_url":"https://x/zip","digest":"sha256:$sum"}]},
 {"tag_name":"v9.0.0","draft":true,"assets":[]}]
J
}
json "$W/good.zip" "$W/good.json"
json "$W/bad.zip" "$W/bad.json"

fresh() {
    rm -rf "$W/sd"; mkdir -p "$ROOT/games/cttr_us" "$ROOT/shaders"
    { printf 'XXXXXXXXXXXXXXXXNRO0'; echo OLD; } > "$ROOT/cttr-nx.nro"
    echo OLD > "$ROOT/shaders/raster.dksh"
    echo "PS2_GPU_MHZ=384" > "$ROOT/config.txt"
    echo MYSAVE > "$ROOT/games/cttr_us/memcard.ps2"
    echo MYLOG > "$ROOT/stderr.log"
    echo "-----BEGIN CERTIFICATE-----" > "$ROOT/cacert.pem"   # the core refuses to go online without a CA bundle
}
mine_intact() {
    [ "$(cat "$ROOT/config.txt")" = "PS2_GPU_MHZ=384" ] || { echo "config.txt was replaced"; exit 1; }
    [ "$(cat "$ROOT/games/cttr_us/memcard.ps2")" = MYSAVE ] || { echo "memory card was touched"; exit 1; }
    [ "$(cat "$ROOT/stderr.log")" = MYLOG ] || { echo "log was touched"; exit 1; }
}

"$W/t" policy "$W/good.json" "$W/good.zip"

fresh
"$W/t" install "$W/good.json" "$W/good.zip"
cmp -s "$ROOT/cttr-nx.nro" "$P/cttr-nx.nro" || { echo "NRO not installed"; exit 1; }
[ "$(cat "$ROOT/shaders/raster.dksh")" = NEW ] || { echo "shader not installed"; exit 1; }
mine_intact
[ ! -e "$ROOT/update-staging" ] && [ ! -e "$ROOT/update.zip" ] && [ ! -e "$ROOT/update-pending.txt" ] || { echo "leftovers after install"; exit 1; }

fresh
"$W/t" refuse "$W/bad.json" "$W/bad.zip"
grep -q OLD "$ROOT/cttr-nx.nro" || { echo "refused zip still changed the NRO"; exit 1; }
mine_intact

fresh
"$W/t" later "$W/good.json" "$W/good.zip"
grep -q OLD "$ROOT/cttr-nx.nro" || { echo "Later installed anyway"; exit 1; }
"$W/t" resume "$W/good.json" "$W/good.zip"
cmp -s "$ROOT/cttr-nx.nro" "$P/cttr-nx.nro" || { echo "resumed update not installed"; exit 1; }
mine_intact

fresh
mkdir -p "$ROOT/cttr-nx.nro.upd-bak/x"   # the old NRO cannot be moved aside, so the apply fails at its last step
"$W/t" blocked "$W/good.json" "$W/good.zip"
grep -q OLD "$ROOT/cttr-nx.nro" || { echo "failed apply lost the old NRO"; exit 1; }
[ "$(cat "$ROOT/shaders/raster.dksh")" = OLD ] || { echo "failed apply did not put the old shader back"; exit 1; }
[ ! -e "$ROOT/shaders/raster.dksh.upd-bak" ] || { echo "backup left behind after rollback"; exit 1; }
mine_intact
rm -rf "$ROOT/cttr-nx.nro.upd-bak"
"$W/t" resume "$W/good.json" "$W/good.zip"   # staging is whole again, so the waiting update still installs
cmp -s "$ROOT/cttr-nx.nro" "$P/cttr-nx.nro" || { echo "update after a failed apply not installed"; exit 1; }
[ "$(cat "$ROOT/shaders/raster.dksh")" = NEW ] || { echo "shader after a failed apply not installed"; exit 1; }
[ ! -e "$ROOT/cttr-nx.nro.upd-bak" ] && [ ! -e "$ROOT/shaders/raster.dksh.upd-bak" ] || { echo "backups left after install"; exit 1; }
mine_intact

echo "UPDATER_HOST_TEST_OK"
