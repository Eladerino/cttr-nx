#!/bin/bash
# Android build: libmain.so for SDL2's Android port. M1 (Dec 27) was the CPU
# rasteriser alone; M2 (Dec 28) adds the WGSL GPU painter on Dawn
# (cmake/android_app.cmake), the rasteriser staying as its fallback.
# Counterpart of deko-build.sh for the phone target.
#
#   scripts/build-android.sh [generated-folder]
#
# The optional argument is the PS2_GENERATED folder (the game library generated
# from your own disc; never committed). Without it the app library still links,
# with register_generated_code / register_generated_vu undefined: a build proof,
# not a bootable app.
#
# Inputs: the Android SDK + NDK under $ANDROID_SDK_ROOT (default ~/Android/Sdk,
# newest NDK in it), cmake + ninja from the SDK's cmake package when present.
# SDL2 2.32.10 is fetched and hash-checked by CMake (cmake/android_app.cmake).
# PS2_WGPU_DIR is pointed at an empty folder on purpose: the main CMakeLists
# turns PS2_GPU on whenever a wgpu-native sits in third_party/, and a desktop
# wgpu staged there for the native runner must not leak into the Android
# build. Dawn is the wgpu-for-Android source instead (scripts/fetch_dawn.sh,
# run below when the package is absent).
set -e
cd "$(dirname "$0")/.."

if [ ! -f third_party/dawn-android/lib/cmake/Dawn/DawnConfig.cmake ]; then
    sh scripts/fetch_dawn.sh
fi

SDK="${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}"
NDK="${ANDROID_NDK_HOME:-}"
if [ -z "$NDK" ]; then
    NDK=$(ls -d "$SDK"/ndk/* 2>/dev/null | sort -V | tail -1)
fi
[ -n "$NDK" ] && [ -f "$NDK/build/cmake/android.toolchain.cmake" ] || {
    echo "Android NDK not found (looked in $SDK/ndk and \$ANDROID_NDK_HOME)" >&2; exit 1; }
CMAKE=cmake; NINJA=ninja
for d in "$SDK"/cmake/*/bin; do
    [ -x "$d/cmake" ] && CMAKE="$d/cmake"
    [ -x "$d/ninja" ] && NINJA="$d/ninja"
done
export PATH="$(dirname "$CMAKE"):$PATH"

GEN="${1:-}"
BUILD=build-android
ARGS=(-S . -B "$BUILD" -G Ninja
    -DCMAKE_MAKE_PROGRAM="$NINJA"
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake"
    -DANDROID_ABI=arm64-v8a
    -DANDROID_PLATFORM=android-26
    -DANDROID_STL=c++_static
    -DCMAKE_BUILD_TYPE=Release
    -DPS2_WGPU_DIR="$PWD/build-android/no-wgpu"
    -DPS2_ANDROID=ON
    -DPS2_NO_STORE_WATCH=ON
    -DPS2_GAME_DIRECT_FLAGS=ON)
[ -n "$GEN" ] && ARGS+=(-DPS2_GENERATED="$GEN")

echo "NDK: $NDK"
echo "cmake: $CMAKE"
"$CMAKE" "${ARGS[@]}"
"$CMAKE" --build "$BUILD" --target main -j "${JOBS:-4}"
echo "libmain.so: $BUILD/libmain.so"
