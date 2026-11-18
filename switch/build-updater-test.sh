#!/bin/bash
# Updater skeleton build + test. Two halves:
#  1. host g++ build of the module + test main, run against the real
#     captured GitHub API fixture — the logic genuinely executes.
#  2. devkitA64 cross build of the same sources into a test NRO —
#     link verification only (never shipped, never booted here).
# Run from anywhere: the script cds to the repo root (its parent folder).
# Not part of any shipping build.
set -u
cd "$(dirname "$0")/.." || exit 1
SRC="switch/updater_core.cpp switch/updater_sha256.cpp switch/updater_transport_file.cpp switch/updater_transport_curl.cpp switch/updater_test_main.cpp"
OUT=build-switch-updatertest
mkdir -p $OUT

echo '=== host build ==='
g++ -std=c++17 -O1 -Wall -Wextra -Iswitch -o $OUT/updater_test_host $SRC 2> $OUT/host-build.txt
echo "HOST_BUILD_EXIT=$?"
grep -E 'error|warning' $OUT/host-build.txt | head -10

echo '=== host run ==='
cp switch/updater-test-fixture.json $OUT/fixture.json
$OUT/updater_test_host $OUT/fixture.json $OUT/work > $OUT/host-run.txt 2>&1
echo "HOST_RUN_EXIT=$?"
cat $OUT/host-run.txt

echo '=== switch cross build (link check) ==='
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
GPP=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-g++
$GPP -specs=$DEVKITPRO/libnx/switch.specs -march=armv8-a+fp+simd -mtune=cortex-a57 -mtp=soft -fPIE \
  -std=c++17 -O1 -Wall -Iswitch -o $OUT/updater_test.elf $SRC \
  -L$DEVKITPRO/libnx/lib -lnx 2> $OUT/switch-link.txt
echo "SWITCH_LINK_EXIT=$?"
grep -E 'undefined|error' $OUT/switch-link.txt | head -10
if [ -f $OUT/updater_test.elf ]; then
  $DEVKITPRO/tools/bin/nacptool --create "cttr-updater-test" "Nyxborn and Elad" "0.0.0" $OUT/updater_test.nacp > /dev/null
  $DEVKITPRO/tools/bin/elf2nro $OUT/updater_test.elf $OUT/updater_test.nro --nacp=$OUT/updater_test.nacp 2>&1 | tail -1
  ls -la $OUT/updater_test.nro
  sha256sum $OUT/updater_test.nro
fi
echo UPDATER_TEST_BUILD_DONE
