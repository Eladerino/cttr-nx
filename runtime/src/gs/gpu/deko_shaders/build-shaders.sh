#!/bin/bash
# Build the deko DKSH shaders from source (D4-SHADER-SOURCE-PORT.md).
#
# Proposed repo home: runtime/src/gs/gpu/deko_shaders/build-shaders.sh,
# beside assemble.py and src/. It assembles the GLSL programs and
# compiles each with the stock uam tool (1.1.0) into OUT (default
# ./dksh). No machine paths are hardcoded: UAM and OUT are env
# overrides, and the script cds to its own directory.
#
# Wiring into a stock build: deko-build.sh currently stages prebuilt
# build-switch-deko/shaders/*.dksh. The one-line change is to run this
# script first and stage its OUT instead (exact diff in
# D4-SHADER-SOURCE-PORT.md section 6). Until that wiring lands, this
# script is the standalone proof that a stock build can produce the
# priced L2R pair from source.
set -u
cd "$(dirname "$0")" || exit 1
UAM="${UAM:-/opt/devkitpro/tools/bin/uam}"
OUT="${OUT:-./dksh}"
python3 assemble.py || { echo "ASSEMBLE_FAILED"; exit 1; }
mkdir -p "$OUT"
fail=0
for src in build/*.glsl; do
    name=$(basename "$src" .glsl)
    "$UAM" -s comp -o "$OUT/$name.dksh" "$src" > "$OUT/$name.log" 2>&1
    rc=$?
    bytes=$(stat -c%s "$OUT/$name.dksh" 2>/dev/null || echo NA)
    logbytes=$(stat -c%s "$OUT/$name.log" 2>/dev/null || echo NA)
    echo "COMPILE $name -> rc=$rc dksh=$bytes log=$logbytes"
    if [ "$rc" -ne 0 ]; then echo "COMPILE_FAILED $name"; cat "$OUT/$name.log"; fail=1; fi
    if [ -s "$OUT/$name.log" ]; then echo "--- $name log ---"; cat "$OUT/$name.log"; echo "--- end ---"; fi
done
if [ "$fail" -ne 0 ]; then echo "BUILD_SHADERS_FAILED"; exit 1; fi
sha256sum "$OUT"/raster.dksh "$OUT"/raster_mip.dksh
echo "BUILD_SHADERS_DONE"
