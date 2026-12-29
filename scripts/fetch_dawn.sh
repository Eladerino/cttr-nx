#!/bin/sh
# Downloads the pinned Dawn package for Android (aarch64) into third_party/dawn-android and checks its SHA-256 before
# unpacking. This is the wgpu the Android build links (cmake/android_app.cmake): the same package, version and digest
# the other ports' Android builds pin (theofficialgman/dawn-build). Desktop and Switch builds do not use it; the
# desktop wgpu-native comes from fetch_wgpu.sh.
set -e
version=v20260603.191052
sha256=0e63e8cbf53551f703f582d1306f4257c0380353f66b53369d96952ce6d9f934
here=$(cd "$(dirname "$0")/.." && pwd)
target="$here/third_party/dawn-android"
mkdir -p "$target"
url="https://github.com/theofficialgman/dawn-build/releases/download/$version/dawn-android-aarch64.tar.gz"
# fetch_download retries, and uses a file saved by hand in downloads/ (scripts/fetch_lib.sh, docs/fetch-retry.md).
. "$here/scripts/fetch_lib.sh"
fetch_download dawn-android "$target" dawn.tar.gz "$url" "$sha256" || exit 1
got=$(fetch_sha256 "$target/dawn.tar.gz")
if [ "$got" != "$sha256" ]; then rm -f "$target/dawn.tar.gz"; echo "dawn-android: wrong SHA-256 $got (expected $sha256)" >&2; exit 1; fi
tar -xzf "$target/dawn.tar.gz" -C "$target"
rm "$target/dawn.tar.gz"
echo "dawn-android $version in $target"
