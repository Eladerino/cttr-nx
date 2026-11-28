#!/bin/bash
# Card path (hardware draw) shaders for deko3d. Assembles and compiles with uam into ./dksh.
set -u
cd "$(dirname "$0")" || exit 1
UAM=/opt/devkitpro/tools/bin/uam
NA=../na/src
HDR='#version 460
#define SCALE 1u
#define TILE 8u
#define SHARP 1u
#define EXPLICIT_FMA false
#define HAS_MIP false
'
mkdir -p build dksh
fail=0
mk() {  # name stage parts...
    local name=$1 stage=$2; shift 2
    { for p in "$@"; do if [ "$p" = HDR ]; then printf '%s' "$HDR"; elif [ "$p" = V ]; then printf '#version 460\n'; else cat "$p"; echo; fi; done; } > build/$name.glsl
    $UAM -s $stage -o dksh/$name.dksh build/$name.glsl > dksh/$name.log 2>&1
    local rc=$?
    echo "COMPILE $name ($stage) rc=$rc dksh=$(stat -c%s dksh/$name.dksh 2>/dev/null || echo NA)"
    if [ $rc -ne 0 ] || [ -s dksh/$name.log ]; then cat dksh/$name.log | head -30; fi
    [ $rc -ne 0 ] && fail=1
}
mk card_vs vert V src/card_vs.glsl
mk card_fs frag V src/card_common.glsl src/card_fs.glsl
mk card_fs_dual frag V src/card_common.glsl src/card_fs_dual.glsl
mk full_vs vert V src/full_vs.glsl
mk load_z_fs frag V src/card_common.glsl src/load_z_fs.glsl
mk load_c_fs frag V src/card_common.glsl src/load_c_fs.glsl
mk card_store comp HDR $NA/common.glsl src/card_store.glsl
mk card_store_z comp HDR $NA/common.glsl src/card_store_z.glsl
mk card_display comp HDR $NA/common.glsl src/card_display.glsl
[ $fail -ne 0 ] && { echo CARD_SHADERS_FAILED; exit 1; }
sha256sum dksh/*.dksh | cut -c1-8,65-
echo CARD_SHADERS_DONE
