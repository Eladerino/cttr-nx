#!/bin/bash
# D1 deko3d backend build: recompiles the painter TUs with -DPS2_GPU
# -DPS2_DEKO against deko3d, swaps them into a copy of the Release runtime
# archive, and links a separate NRO in build-switch-deko/. The existing
# CPU-path build (build-switch-rel + build-switch-full3) is untouched:
# without PS2_DEKO the patched gpu.cpp compiles the original text.
#
# Expects (staged by the D1 session):
#   - gpu.cpp / switch_entry.cpp already patched (deko-patch.py)
#   - runtime/src/gs/gpu/gpu_hw_stubs.cpp and deko_include/ in the tree
#   - build-switch-deko/shaders/*.dksh (the 10 D0 programs, built from
#     source by runtime/src/gs/gpu/deko_shaders/build-shaders.sh) for staging
# Run from anywhere: work from the repo root (this script's own folder).
cd "$(dirname "$0")" || exit 1
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
# Set LLVM_MINGW_ROOT to your llvm-mingw install root (the folder that
# contains bin/clang++ and bin/llvm-ar), e.g.:
#   LLVM_MINGW_ROOT=$HOME/llvm-mingw ./deko-build.sh
# Defaults to the standard /opt/llvm-mingw location. CLANGXX / LLVMAR can
# also be set directly to override the compiler / archiver binaries.
LLVM_MINGW_ROOT="${LLVM_MINGW_ROOT:-/opt/llvm-mingw}"
CLANGXX="${CLANGXX:-$LLVM_MINGW_ROOT/bin/clang++}"
LLVMAR="${LLVMAR:-$LLVM_MINGW_ROOT/bin/llvm-ar}"
if [ ! -x "$CLANGXX" ] || [ ! -x "$LLVMAR" ]; then
  echo "llvm-mingw tools not found: CLANGXX=$CLANGXX LLVMAR=$LLVMAR" >&2
  echo "Set LLVM_MINGW_ROOT to your llvm-mingw install root (see above)." >&2
  exit 1
fi
DKA64="${DEVKITPRO}/devkitA64"
OUT=build-switch-deko
mkdir -p $OUT/obj

echo '=== archive member names (must match the objects built below) ==='
ar t build-switch-rel/libps2runtime.a | grep -E 'gs\.cpp|gpu|tiles' || true

# The Release runtime flags verbatim (build-switch-rel flags.make), plus
# the backend defines and the two extra include roots (libnx for deko3d.h,
# deko_include for the type-only webgpu stand-ins).
RTFLAGS="--target=aarch64-none-elf --sysroot=$DKA64/aarch64-none-elf -I$DKA64/aarch64-none-elf/include/c++/16.1.0 -I$DKA64/aarch64-none-elf/include/c++/16.1.0/aarch64-none-elf -I$DKA64/aarch64-none-elf/include -Wno-invalid-constexpr -DPS2_NO_LIVE=1 -DPS2_CONFIG_FILE=1 -DPS2_SOFT_TLS=1 -fPIE -O3 -DNDEBUG -std=gnu++20 -Wall -Wextra -I$PWD/recomp -I$PWD/runtime/include"
DEKO="-DPS2_GPU -DPS2_DEKO -I$DEVKITPRO/libnx/include -I$PWD/runtime/src/gs/gpu/deko_include"

fail=0
for src in runtime/src/gs/gs.cpp runtime/src/gs/gpu/gpu.cpp runtime/src/gs/gpu/tiles.cpp runtime/src/gs/gpu/hwstat.cpp runtime/src/gs/gpu/gpu_hw_stubs.cpp; do
    obj=$OUT/obj/$(basename $src).obj
    $CLANGXX $RTFLAGS $DEKO -c $src -o $obj 2> $obj.err
    rc=$?
    errs=$(grep -c 'error:' $obj.err)
    echo "COMPILE $src -> rc=$rc errors=$errs"
    if [ $rc -ne 0 ]; then grep -m4 'error:' $obj.err; fail=1; fi
done
if [ $fail -ne 0 ]; then echo 'DEKO_BUILD_FAILED_AT_COMPILE'; exit 1; fi

echo '=== archive surgery ==='
cp build-switch-rel/libps2runtime.a $OUT/libps2runtime.a
$LLVMAR r $OUT/libps2runtime.a $OUT/obj/gs.cpp.obj $OUT/obj/gpu.cpp.obj $OUT/obj/tiles.cpp.obj $OUT/obj/hwstat.cpp.obj $OUT/obj/gpu_hw_stubs.cpp.obj
echo "OBJECTS=$(ar t $OUT/libps2runtime.a | wc -l) (rel has $(ar t build-switch-rel/libps2runtime.a | wc -l))"

echo '=== switch_entry (host flags used for the shipping build, plus PS2_DEKO) ==='
HOSTBASE="--target=aarch64-none-elf --sysroot=$DKA64/aarch64-none-elf -I$DKA64/aarch64-none-elf/include/c++/16.1.0 -I$DKA64/aarch64-none-elf/include/c++/16.1.0/aarch64-none-elf -I$DKA64/aarch64-none-elf/include -I$DEVKITPRO/libnx/include -Wno-invalid-constexpr -std=gnu++20 -fPIE -O2 -DPS2_NO_LIVE=1 -DPS2_CONFIG_FILE=1 -DPS2_WINDOW=1 -D__SWITCH__ -DPS2_DEKO -I$PWD/runtime/include -I$PWD/runtime/src -I$PWD/host -I$DEVKITPRO/portlibs/switch/include/SDL2 -I$DEVKITPRO/portlibs/switch/include -D_REENTRANT"
$CLANGXX $HOSTBASE -c switch/switch_entry.cpp -o $OUT/obj/switch_entry.o 2> $OUT/obj/switch_entry.o.err
echo "ENTRY rc=$? errors=$(grep -c 'error:' $OUT/obj/switch_entry.o.err)"
grep -m3 'error:' $OUT/obj/switch_entry.o.err

echo '=== link (the shipping link recipe + the deko entry object + -ldeko3dd) ==='
GPP=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-g++
HOSTOBJS=$(ls build-switch-host/obj/*.o | grep -v 'switch_entry\.o')
$GPP -specs=$DEVKITPRO/libnx/switch.specs -march=armv8-a+fp+simd -mtune=cortex-a57 -mtp=soft -fPIE \
  $HOSTOBJS $OUT/obj/switch_entry.o \
  -Wl,--start-group build-switch-game/libps2game.a $OUT/libps2runtime.a \
  $DEVKITPRO/portlibs/switch/lib/libSDL2.a \
  -L$DEVKITPRO/portlibs/switch/lib -L$DEVKITPRO/libnx/lib \
  -lnx -lsysbase -ldeko3dd -lEGL -lglapi -ldrm_nouveau -Wl,--end-group \
  -o $OUT/cttr-nx.elf 2> $OUT/link.txt
echo "LINK_EXIT=$?"
grep 'undefined' $OUT/link.txt | sed 's/.*undefined reference to //' | sort -u | head -40
grep -v 'undefined' $OUT/link.txt | head -8
if [ -f $OUT/cttr-nx.elf ]; then
  $DEVKITPRO/tools/bin/nacptool --create "cttr-nx" "Nyxborn and Elad" "1.0.0" $OUT/cttr-nx.nacp
  $DEVKITPRO/tools/bin/elf2nro $OUT/cttr-nx.elf $OUT/cttr-nx.nro --nacp=$OUT/cttr-nx.nacp 2>&1 | tail -2
  ls -la $OUT/cttr-nx.nro
  sha256sum $OUT/cttr-nx.nro
  NM=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-nm
  echo "UNDEF_SYMBOLS=$($NM $OUT/cttr-nx.elf 2>/dev/null | grep -c ' U ')"
  echo "DK_SYMBOLS=$($NM $OUT/cttr-nx.elf 2>/dev/null | grep -c ' T dk')"
  echo "TPIDR_CENSUS=$($DEVKITPRO/devkitA64/bin/aarch64-none-elf-objdump -d $OUT/cttr-nx.elf | grep -c 'tpidr_el0')"
  echo '=== strings checks ==='
  strings $OUT/cttr-nx.nro | grep -m2 'gpu-deko'
  strings $OUT/cttr-nx.nro | grep -m1 'switch/cttr-ps2/shaders'
  strings $OUT/cttr-nx.nro | grep -m2 'nd Elad'
  echo '=== stage for the gate boot (nro + shaders side by side) ==='
  mkdir -p $OUT/stage/switch/cttr-ps2/shaders
  cp $OUT/cttr-nx.nro $OUT/stage/switch/cttr-ps2/cttr-nx.nro
  # D4 shader-source port: build the DKSH from source instead of staging prebuilt files.
  UAM="${UAM:-/opt/devkitpro/tools/bin/uam}" OUT="$OUT/shaders" ./runtime/src/gs/gpu/deko_shaders/build-shaders.sh || exit 1
  cp $OUT/shaders/*.dksh $OUT/stage/switch/cttr-ps2/shaders/
  ls -la $OUT/stage/switch/cttr-ps2/shaders/ | head -13
fi
echo 'DEKO_BUILD_DONE'
