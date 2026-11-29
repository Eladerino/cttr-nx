#!/bin/bash
# Switch (deko3d) build: the card-path renderer, the VU thread work and the menu, on top of a full CMake build.
#
# Recompiles the translation units this port changes with the Switch flags, swaps them into a copy of the
# Release runtime archive and of the host objects, links build-switch-deko/cttr-nx.nro and stages it with
# its shaders, config.txt and prompts.bin under build-switch-deko/stage/switch/cttr-ps2/.
#
# Expects, from the full build (paths can be overridden):
#   REL_LIB   the Release runtime archive        (default build-switch-rel/libps2runtime.a)
#   HOST_OBJ  the host object folder             (default build-switch-host/obj)
#   GAME_LIB  the recompiled game library        (default build-switch-game/libps2game.a; built from your
#             own disc, never committed: see docs/switch-build.md for the VU steps it needs)
# Options: HWSRC=gpu_hw_stubs builds without the card path; CARD_SHADERS=source builds the shaders from
# source (runtime/src/gs/gpu/card_shaders/build-all.sh) instead of staging the prebuilt set. UPDATER=0 builds
# without the in-app updater (it needs switch-curl and switch-zlib's minizip from the devkitPro portlibs).
# FIRST_RUN=0 builds without the first-start setup screen (extractor/src, switch/first_run.cpp).
# The version comes from the VERSION file; release/package.sh turns the result into the release zip.
cd "$(dirname "$0")" || exit 1
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
# Set LLVM_MINGW_ROOT to your llvm-mingw install root (the folder that contains bin/clang++ and bin/llvm-ar).
LLVM_MINGW_ROOT="${LLVM_MINGW_ROOT:-/opt/llvm-mingw}"
CLANGXX="${CLANGXX:-$LLVM_MINGW_ROOT/bin/clang++}"
LLVMAR="${LLVMAR:-$LLVM_MINGW_ROOT/bin/llvm-ar}"
if [ ! -x "$CLANGXX" ] || [ ! -x "$LLVMAR" ]; then
  echo "llvm-mingw tools not found: CLANGXX=$CLANGXX LLVMAR=$LLVMAR" >&2
  echo "Set LLVM_MINGW_ROOT to your llvm-mingw install root (see above)." >&2
  exit 1
fi
DKA64="${DEVKITPRO}/devkitA64"
REL_LIB="${REL_LIB:-build-switch-rel/libps2runtime.a}"
HOST_OBJ="${HOST_OBJ:-build-switch-host/obj}"
GAME_LIB="${GAME_LIB:-build-switch-game/libps2game.a}"
HWSRC="${HWSRC:-hwdraw_deko}"
UPDATER="${UPDATER:-1}"
FIRST_RUN="${FIRST_RUN:-1}"
VERSION=$(tr -d ' \r\n' < VERSION)
OUT=build-switch-deko
rm -rf $OUT/obj $OUT/hostobj
mkdir -p $OUT/obj $OUT/hostobj
for f in "$REL_LIB" "$GAME_LIB"; do [ -f "$f" ] || { echo "missing $f (run the full build first, or set REL_LIB / GAME_LIB)" >&2; exit 1; }; done
[ -d "$HOST_OBJ" ] || { echo "missing $HOST_OBJ (run the full build first, or set HOST_OBJ)" >&2; exit 1; }

SYS="--target=aarch64-none-elf --sysroot=$DKA64/aarch64-none-elf -I$DKA64/aarch64-none-elf/include/c++/16.1.0 -I$DKA64/aarch64-none-elf/include/c++/16.1.0/aarch64-none-elf -I$DKA64/aarch64-none-elf/include -Wno-invalid-constexpr"
RTFLAGS="$SYS -DPS2_NO_LIVE=1 -DPS2_CONFIG_FILE=1 -DPS2_SOFT_TLS=1 -fPIE -O3 -DNDEBUG -std=gnu++20 -Wall -Wextra -I$PWD/recomp -I$PWD/runtime/include"
DEKO="-DPS2_GPU -DPS2_DEKO -I$DEVKITPRO/libnx/include -I$PWD/runtime/src/gs/gpu/deko_include"
HOSTBASE="$SYS -I$DEVKITPRO/libnx/include -std=gnu++20 -fPIE -O2 -DPS2_NO_LIVE=1 -DPS2_CONFIG_FILE=1 -DPS2_WINDOW=1 -D__SWITCH__ -DPS2_DEKO -I$PWD/runtime/include -I$PWD/runtime/src -I$PWD/host -I$DEVKITPRO/portlibs/switch/include/SDL2 -I$DEVKITPRO/portlibs/switch/include -D_REENTRANT"
[ "$UPDATER" = 1 ] && HOSTBASE="$HOSTBASE -DCTTR_UPDATER=1 -I$PWD/switch"
[ "$FIRST_RUN" = 1 ] && HOSTBASE="$HOSTBASE -DCTTR_FIRST_RUN=1 -I$PWD/switch"
HOSTTU="$HOSTBASE -DPS2_SOFT_TLS=1"

fail=0
cc() {  # source object flags...
    local src=$1 obj=$2; shift 2
    $CLANGXX "$@" -c $src -o $obj 2> $obj.err
    local rc=$?
    echo "COMPILE $src -> rc=$rc errors=$(grep -c 'error:' $obj.err)"
    if [ $rc -ne 0 ]; then grep -m4 'error:' $obj.err; fail=1; fi
}
echo '=== runtime: painter and card path (deko3d) ==='
for src in runtime/src/gs/gs.cpp runtime/src/gs/gpu/gpu.cpp runtime/src/gs/gpu/tiles.cpp runtime/src/gs/gpu/hwstat.cpp runtime/src/gs/gpu/$HWSRC.cpp; do
    cc $src $OUT/obj/$(basename $src).obj $RTFLAGS $DEKO
done
echo '=== runtime: VU thread, VIF, queue, disc, memory card, raster, sound ==='
for src in runtime/src/system.cpp runtime/src/gs/queue.cpp runtime/src/gs/gif.cpp runtime/src/vu_micro.cpp runtime/src/vif.cpp \
           runtime/src/disc.cpp runtime/src/os.cpp runtime/src/iop/sio2.cpp runtime/src/gs/raster.cpp runtime/src/iop/spu2.cpp; do
    cc $src $OUT/obj/$(basename $src).obj $RTFLAGS -I$PWD/runtime/src
done
echo '=== host: menu, window, keys, cheats, sound pipe; entry and crash report ==='
for t in window quickmenu keymap cheats stretch; do cc host/$t.cpp $OUT/hostobj/host_$t.o $HOSTTU; done
cc switch/switch_entry.cpp $OUT/obj/switch_entry.o $HOSTBASE
cc host/switch_crash.cpp $OUT/obj/switch_crash.o $HOSTBASE
UPD_OBJS=; UPD_LIBS=
if [ "$UPDATER" = 1 ]; then
    echo "=== updater (version $VERSION) ==="
    # SELFUPD_TRANSPORT_CURL: the core's libcurl transport. SELFUPD_PORTABLE_SHA256: its own SHA-256, no mbedTLS needed.
    cc switch/self_updater.cpp $OUT/obj/self_updater.o $HOSTBASE -DSELFUPD_TRANSPORT_CURL -DSELFUPD_PORTABLE_SHA256
    cc switch/updater_cttr.cpp $OUT/obj/updater_cttr.o $HOSTBASE -DCTTR_NX_VERSION="\"$VERSION\""
    UPD_OBJS="$OUT/obj/self_updater.o $OUT/obj/updater_cttr.o"
    UPD_LIBS="-lcurl -lminizip -lz"
fi
if [ "$FIRST_RUN" = 1 ]; then
    echo "=== first-run setup (the extractor's setup core) ==="
    for src in switch/first_run.cpp extractor/src/setup_core.cpp extractor/src/iso9660.cpp extractor/src/pnach.cpp extractor/src/sha256.cpp; do
        cc $src $OUT/obj/fr_$(basename $src .cpp).o $HOSTBASE -I$PWD/extractor/src
        UPD_OBJS="$UPD_OBJS $OUT/obj/fr_$(basename $src .cpp).o"
    done
fi
if [ $fail -ne 0 ]; then echo 'DEKO_BUILD_FAILED_AT_COMPILE'; exit 1; fi

echo '=== archive surgery ==='
cp "$REL_LIB" $OUT/libps2runtime.a
$LLVMAR r $OUT/libps2runtime.a $OUT/obj/*.cpp.obj
echo "OBJECTS=$($LLVMAR t $OUT/libps2runtime.a | wc -l) (rel has $($LLVMAR t "$REL_LIB" | wc -l))"
# host objects: the full build's, with this build's own in place of theirs
for o in "$HOST_OBJ"/*.o; do b=$(basename $o); [ "$b" = switch_entry.o ] && continue; [ -f $OUT/hostobj/$b ] || cp $o $OUT/hostobj/$b; done

echo '=== link ==='
GPP=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-g++
$GPP -specs=$DEVKITPRO/libnx/switch.specs -march=armv8-a+fp+simd -mtune=cortex-a57 -mtp=soft -fPIE \
  $OUT/hostobj/*.o $OUT/obj/switch_entry.o $OUT/obj/switch_crash.o $UPD_OBJS \
  -Wl,--start-group "$GAME_LIB" $OUT/libps2runtime.a \
  $DEVKITPRO/portlibs/switch/lib/libSDL2.a \
  -L$DEVKITPRO/portlibs/switch/lib -L$DEVKITPRO/libnx/lib \
  $UPD_LIBS -lnx -lsysbase -ldeko3dd -lEGL -lglapi -ldrm_nouveau -Wl,--end-group \
  -o $OUT/cttr-nx.elf 2> $OUT/link.txt
echo "LINK_EXIT=$?"
grep 'undefined' $OUT/link.txt | sed 's/.*undefined reference to //' | sort -u | head -40
grep -v 'undefined' $OUT/link.txt | head -8
[ -f $OUT/cttr-nx.elf ] || exit 1
$DEVKITPRO/tools/bin/nacptool --create "cttr-nx" "Nyxborn and Elad" "$VERSION" $OUT/cttr-nx.nacp
$DEVKITPRO/tools/bin/elf2nro $OUT/cttr-nx.elf $OUT/cttr-nx.nro --nacp=$OUT/cttr-nx.nacp 2>&1 | tail -2
ls -la $OUT/cttr-nx.nro
sha256sum $OUT/cttr-nx.nro
NM=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-nm
echo "UNDEF_SYMBOLS=$($NM $OUT/cttr-nx.elf 2>/dev/null | grep -c ' U ')"
echo "TPIDR_CENSUS=$($DEVKITPRO/devkitA64/bin/aarch64-none-elf-objdump -d $OUT/cttr-nx.elf | grep -c 'tpidr_el0')"

echo '=== stage (switch/cttr-ps2/: nro, shaders, config.txt, prompts.bin) ==='
S=$OUT/stage/switch/cttr-ps2
rm -rf $OUT/stage; mkdir -p $S/shaders
cp $OUT/cttr-nx.nro $S/cttr-nx.nro
if [ "${CARD_SHADERS:-prebuilt}" = source ]; then
    UAM="${UAM:-$DEVKITPRO/tools/bin/uam}" OUT="$PWD/$OUT/shaders" ./runtime/src/gs/gpu/card_shaders/build-all.sh || exit 1
    cp $OUT/shaders/*.dksh $S/shaders/
else
    cp runtime/src/gs/gpu/card_shaders/prebuilt/*.dksh $S/shaders/
fi
cp release/config.txt $S/config.txt
cp assets/prompts/prompts.bin $S/prompts.bin
# The updater's HTTPS needs a CA bundle next to the NRO; release/package.sh fetches it into build-release/.
[ -f build-release/cacert.pem ] && cp build-release/cacert.pem $S/cacert.pem
( cd $S && sha256sum cttr-nx.nro config.txt prompts.bin shaders/*.dksh | cut -c1-8,65- )
echo 'DEKO_BUILD_DONE'
