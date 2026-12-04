#!/bin/bash
# Builds the bare-metal profile library for the profile-guided Switch build (build-pgo/libclang_rt.profile-aarch64.a) from
# compiler-rt's profile sources (llvm-project tag llvmorg-23.1.5, Apache-2.0 WITH LLVM-exception: LICENSE.TXT is fetched with them).
# Only the buffer path is built: no file output, no start-up code, no value profiling; the library needs nothing from the C
# library but memcpy and memset. host/pgo_dump.cpp writes the buffer to the SD card.
#
# The sources are fetched file by file from GitHub and each is checked against the sha256 below. To build from a copy you
# already have, set PROFILE_RT_SRC to a folder with the same layout (LICENSE.TXT, include/profile/, lib/profile/); it is checked
# the same way. The raw profile format changes between LLVM releases, so the library must come from the same release as the clang
# that compiles the game library: the script stops if they differ.
# Same variables as deko-build.sh: LLVM_MINGW_ROOT, DEVKITPRO. Output: $OUT (default build-pgo/).
cd "$(dirname "$0")/.." || exit 1
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
LLVM_MINGW_ROOT="${LLVM_MINGW_ROOT:-/opt/llvm-mingw}"
CLANG="${CLANG:-$LLVM_MINGW_ROOT/bin/clang}"
LLVMAR="${LLVMAR:-$LLVM_MINGW_ROOT/bin/llvm-ar}"
LLVMNM="${LLVMNM:-$LLVM_MINGW_ROOT/bin/llvm-nm}"
DKA64="${DEVKITPRO}/devkitA64"
OUT="${OUT:-build-pgo}"
TAG=llvmorg-23.1.5
URL=https://raw.githubusercontent.com/llvm/llvm-project/$TAG/compiler-rt
SUMS='1a8f1058753f1ba890de984e48f0242a3a5c29a6a8f2ed9fd813f36985387e8d  LICENSE.TXT
d05cf0aeefda190df340b848de8030b01b5ca78b00f5f716f28f81c48de5878a  include/profile/InstrProfData.inc
258f2f52ee8edfb65fc5013fedb528cf98435bc602efa3ddfd9f5c26107d458a  include/profile/MIBEntryDef.inc
436b2be03266c012dbc3f28d4f6e50e837e3812569fb49b84b62f1e9c7204b8c  include/profile/MemProfData.inc
e799e4872db5104692980bd2a7349d383d1dfeee9fe02eb3e5ede302dc23c7e0  include/profile/instr_prof_interface.h
a573ba08d49b9d015523b1975c643e7987e0b2e0cabf2780df04dc350cf2dcd0  lib/profile/InstrProfiling.c
21214fae3d438d4b722afca35f81c2bc02ac0ffeb6e17d0236b983b172024504  lib/profile/InstrProfiling.h
3cc2eb35f0d8872e809db2d297fb0dfea9aced3d18e0b29f1d0e42f030c0866f  lib/profile/InstrProfilingBuffer.c
bc9fd759ec4a14f5fe359a10266b62bb8d9a997217f7232d2c43054c733973ea  lib/profile/InstrProfilingInternal.c
c53135f76a7b75151920eb857f2b9b55a74e719ea0f013de98a3b7c46f39667d  lib/profile/InstrProfilingInternal.h
7f94805fe61285411f843db3b3c69d64e6d1f2bff10b4552d2254afd8a8a5f73  lib/profile/InstrProfilingNameVar.c
006f62fac5291e878463e562502ee7d60fea11f03738d870edaa08483091f676  lib/profile/InstrProfilingPlatformLinux.c
19055831ea9fd98b8d056b906a272323484ee4d948962ad597c263a77332fbb5  lib/profile/InstrProfilingPort.h
8acefed462a4370ef552627de3267e1fd98ec309f93776cd51403e741b75740c  lib/profile/InstrProfilingUtil.h
f13fe99b4a6cc607599569a4273013c69af24e68249203bf9d46f44930dbc525  lib/profile/InstrProfilingVersionVar.c
254fd97fdc0710e648feb89e62b826c3f990532b6b2870aa573a3d99bf95c020  lib/profile/InstrProfilingWriter.c'
have=$("$CLANG" --version | sed -n 's/.*clang version \([0-9][0-9.]*\).*/\1/p' | head -1)
[ "$have" = "${TAG#llvmorg-}" ] || { echo "clang is $have but this script builds the profile library of ${TAG#llvmorg-}: change TAG and SUMS to match" >&2; exit 1; }

rm -rf "$OUT/src" "$OUT/rt"
SRC="$OUT/src"
mkdir -p "$SRC" "$OUT/rt"
echo "$SUMS" | while read -r sum f; do
    mkdir -p "$SRC/$(dirname "$f")"
    if [ -n "${PROFILE_RT_SRC:-}" ]; then cp "$PROFILE_RT_SRC/$f" "$SRC/$f"; else curl -fsSL "$URL/$f" -o "$SRC/$f"; fi || { echo "could not get $f" >&2; exit 1; }
done || exit 1
(cd "$SRC" && echo "$SUMS" | sha256sum -c --quiet -) || { echo "profile sources do not match $TAG" >&2; exit 1; }

FLAGS="--target=aarch64-none-elf --sysroot=$DKA64/aarch64-none-elf -I$DKA64/aarch64-none-elf/include -O2 -fPIE -ffunction-sections -fdata-sections -DCOMPILER_RT_PROFILE_BAREMETAL=1 -DCOMPILER_RT_HAS_ATOMICS=1 -I$SRC/lib -I$SRC/include"
fail=0
for f in InstrProfiling InstrProfilingBuffer InstrProfilingInternal InstrProfilingPlatformLinux InstrProfilingVersionVar InstrProfilingWriter InstrProfilingNameVar; do
    "$CLANG" $FLAGS -c "$SRC/lib/profile/$f.c" -o "$OUT/rt/$f.o" || fail=1
done
[ $fail = 0 ] || { echo "PROFILE_RT_BUILD_FAILED" >&2; exit 1; }
rm -f "$OUT/libclang_rt.profile-aarch64.a"
"$LLVMAR" rcs "$OUT/libclang_rt.profile-aarch64.a" "$OUT"/rt/*.o
# everything the objects need from outside the library (expected: memcpy memset, plus weak __start_/__stop_ section bounds)
outside=$("$LLVMNM" -u "$OUT"/rt/*.o | awk 'NF==2 {print $2}' | sort -u | while read s; do "$LLVMNM" --defined-only "$OUT"/rt/*.o | awk '{print $3}' | grep -qx "$s" || echo "$s"; done | grep -v '^__start___llvm\|^__stop___llvm' | tr '\n' ' ')
echo "PROFILE_RT_OK clang $have objects $(ls "$OUT"/rt/*.o | wc -l) needs: $outside"
