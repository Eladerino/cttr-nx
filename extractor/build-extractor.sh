#!/bin/bash
# Build the cttr-nx setup (extractor) NRO + run its host test.
# Small standalone build (five small TUs).
set -u
# Work from this script's own folder (extractor/), wherever the repo is cloned.
cd "$(dirname "$0")" || { echo EXTRACTOR_DIR_MISSING; exit 1; }
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
GPP=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-g++
SPECS=$DEVKITPRO/libnx/switch.specs
MARCH="-march=armv8-a+fp+simd -mtune=cortex-a57 -mtp=soft"
# Required: set CTTR_GOLDEN to your PC port install's games/cttr_us folder
# (the one holding disc.iso and keys.ini), e.g.:
#   CTTR_GOLDEN=$HOME/CTTR-PC-Port/engine/games/cttr_us ./build-extractor.sh
# There is no default: the host test compares against that install, so the
# script stops here with a clear message instead of testing nothing.
if [ -z "${CTTR_GOLDEN:-}" ]; then
  echo "CTTR_GOLDEN is not set: set it to your PC port install's games/cttr_us folder (see above)." >&2
  exit 1
fi
GOLDEN="$CTTR_GOLDEN"
# Optional: CTTR_DOWNLOADS is the folder checked for a standalone .iso
# (default: ~/Downloads); CTTR_STAGED is the SD-card staging folder that
# holds switch/cttr-ps2/ (default: ~/cttr-ps2-sd).
CTTR_DOWNLOADS="${CTTR_DOWNLOADS:-$HOME/Downloads}"
CTTR_STAGED="${CTTR_STAGED:-$HOME/cttr-ps2-sd}"
# The install's disc.iso is the game image itself (port.sh hard-links or
# copies the user's ISO there), so the host test runs against disc.iso.
ISO="$GOLDEN/disc.iso"
ls -la "$CTTR_DOWNLOADS"/*.iso 2>/dev/null || echo "no standalone .iso in $CTTR_DOWNLOADS"
mkdir -p build out

echo "=== golden keys.ini (install) ==="
cat "$GOLDEN/keys.ini" 2>/dev/null || echo NO_KEYS_INI
od -c "$GOLDEN/keys.ini" 2>/dev/null | head -6
echo "=== staged keys.ini (SD staging) ==="
cat "$CTTR_STAGED/switch/cttr-ps2/games/cttr_us/keys.ini" 2>/dev/null || echo NO_STAGED_KEYS

echo "=== host test ==="
g++ -O2 -std=gnu++20 -Wall -Wextra -I. host_test.cpp src/iso9660.cpp src/sha256.cpp src/pnach.cpp -o build/host_test || { echo HOST_BUILD_FAILED; exit 1; }
./build/host_test "$ISO" "$GOLDEN"
echo "HOST_TEST_EXIT=$?"

echo "=== install test (write step vs the golden tree) ==="
g++ -O2 -std=gnu++20 -Wall -Wextra -I. install_test.cpp src/iso9660.cpp src/sha256.cpp src/pnach.cpp src/setup_core.cpp -o build/install_test || { echo INSTALL_TEST_BUILD_FAILED; exit 1; }
rm -rf build/install-test-work
./build/install_test "$ISO" "$GOLDEN" build/install-test-work
echo "INSTALL_TEST_EXIT=$?"

echo "=== switch build ==="
fail=0
for f in main iso9660 sha256 pnach setup_core; do
  $GPP $MARCH -fPIE -O2 -std=gnu++20 -Wall -Wextra -I src -I$DEVKITPRO/libnx/include -c src/$f.cpp -o build/$f.o || fail=1
done
[ $fail = 0 ] || { echo SWITCH_COMPILE_FAILED; exit 1; }
$GPP -specs=$SPECS $MARCH -fPIE build/main.o build/iso9660.o build/sha256.o build/pnach.o build/setup_core.o -L$DEVKITPRO/libnx/lib -lnx -lsysbase -o out/cttr-nx-setup.elf 2> build/link.txt
echo "LINK_EXIT=$?"
cat build/link.txt
$DEVKITPRO/tools/bin/nacptool --create "cttr-nx setup" "Nyxborn and Elad" "1.1.0" out/cttr-nx-setup.nacp || { echo NACP_FAILED; exit 1; }
$DEVKITPRO/tools/bin/elf2nro out/cttr-nx-setup.elf out/cttr-nx-setup.nro --nacp=out/cttr-nx-setup.nacp 2>&1 | tail -2
ls -la out/
sha256sum out/cttr-nx-setup.nro
echo "--- NRO0 magic + NACP strings:"
head -c 4 out/cttr-nx-setup.nro; echo
strings out/cttr-nx-setup.nro | grep -E "cttr-nx setup|Nyxborn and Elad" | head -3
echo "EXTRACTOR_BUILD_DONE"
