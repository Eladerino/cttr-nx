#!/bin/bash
# Build the 13 card-path DKSH shaders the Switch build stages (switch/cttr-ps2/shaders/) from source into OUT (default ./dksh).
# card/: the hardware-draw pipeline (vertex/fragment/compute); na/: raster + raster_mip; lite/: raster_lite; tc/: raster_tc.
set -u
cd "$(dirname "$0")" || exit 1
OUT="${OUT:-$PWD/dksh}"
mkdir -p "$OUT"
fail=0
( cd card && env -u OUT bash build-card.sh ) > "$OUT/card.log" 2>&1 || fail=1
( cd na && OUT=./dksh bash build-shaders.sh ) > "$OUT/na.log" 2>&1 || fail=1
( cd lite && OUT=./dksh bash build-shaders.sh ) > "$OUT/lite.log" 2>&1 || fail=1
( cd tc && OUT=./dksh bash build-shaders.sh ) > "$OUT/tc.log" 2>&1 || fail=1
for f in card_display card_fs card_fs_dual card_store card_store_z card_vs full_vs load_c_fs load_z_fs; do cp card/dksh/$f.dksh "$OUT/"; done
cp na/dksh/raster.dksh na/dksh/raster_mip.dksh "$OUT/"
cp lite/dksh/raster_lite.dksh "$OUT/raster_lite.dksh"
cp tc/dksh/raster_lite.dksh "$OUT/raster_tc.dksh"
[ $fail -eq 0 ] || { echo "CARD_SHADERS_FAILED (logs in $OUT)"; exit 1; }
ls "$OUT"/*.dksh | wc -l
echo CARD_SHADERS_DONE
