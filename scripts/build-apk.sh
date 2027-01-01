#!/bin/bash
#
# The Android app package: from the libraries scripts/build-android.sh
# built to a signed APK in one run, with the Android SDK's own tools and
# no Gradle. This replaces the hand-assembled M1 packaging.
#
#   scripts/build-apk.sh [version-name] [out dir]
#
#   version-name   default 0.1.3-test. The version code is derived from
#                  its numeric part: major*10000 + minor*100 + patch,
#                  minimum 1. Bump the version name for a new release;
#                  test builds of one base version share its code.
#   out dir        default build-android/apk. The APK lands there as
#                  cttr-nx-android-<version-name>.apk; the work folder
#                  beside it is rebuilt every run.
#
# Inputs are build-android.sh's outputs, in the build tree:
#   libmain.so    build-android/libmain.so
#   libSDL2.so    build-android/_deps/sdl2-build/libSDL2.so
#   SDL2's Java side and resources, from the same fetched SDL2 source
#                 build-android/_deps/sdl2-src/android-project/...
# (CTTR_LIBMAIN / CTTR_LIBSDL2 / CTTR_SDL_SRC override any of them.)
# Run scripts/build-android.sh first if they are missing.
#
# Signing: CTTR_KEYSTORE names the keystore and CTTR_KEYSTORE_PASS a file
# holding its password (CTTR_KEY_ALIAS overrides the key alias, default
# cttr-android). The lane's builds sign with the one continuing keystore
# kept outside this repo, so a new APK installs over the old one; the
# signer certificate is printed after signing so it can be checked
# against the recorded fingerprint. With no keystore in the environment
# a throwaway key is minted in the work folder instead, which is fine
# for a one-off test but cannot update an installed app: Android only
# installs an update over an app signed with the same key.
#
# Which app it is: CTTR_APP_ID is the package id, org.cttrnx.test (the
# bring-up app's) unless it is set. The game's own is
# io.github.eladerino.cttrnx. An app under another id is another app, with
# files of its own: the disc is set up again there, and a save goes over
# with Copy save out and Bring a save in on the menu's INFO page.
# CTTR_BADGE=test puts the orange flask on the icon and =trainer the navy
# T; without it the icon is plain. CTTR_LABEL is the name under the icon.
#
# The native libraries are stripped (the unstripped libmain.so carries
# the full debug info) and stored compressed in the APK, the shape the
# M1 package proved on device; page-aligned zipalign keeps the door
# open to revisit stored-vs-extracted deliberately later.
set -euo pipefail
cd "$(dirname "$0")/.."

VER="${1:-0.1.3-test}"
OUT="${2:-build-android/apk}"
case "$OUT" in /*) ;; *) OUT="$PWD/$OUT" ;; esac
APP_ID="${CTTR_APP_ID:-org.cttrnx.test}"
LABEL="${CTTR_LABEL:-CTTR}"
BADGE="${CTTR_BADGE:-}"
case "$BADGE" in ''|test|trainer) ;; *) echo "CTTR_BADGE is test, trainer or nothing" >&2; exit 1 ;; esac
[[ "$APP_ID" =~ ^[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+$ ]] || { echo "CTTR_APP_ID is not a package id: $APP_ID" >&2; exit 1; }
[[ "$LABEL" =~ ^[A-Za-z0-9\ ]+$ ]] || { echo "CTTR_LABEL holds letters, digits and spaces only" >&2; exit 1; }
API=26            # the oldest Android the app runs on (the M1 badging)
ABI=arm64-v8a     # 64-bit ARM only

SDK="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/Android/Sdk}}"
[ -d "$SDK" ] || { echo "Android SDK not found at $SDK (set ANDROID_SDK_ROOT)" >&2; exit 1; }
BT=$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)
JAR=$(ls -d "$SDK"/platforms/android-* | sort -V | tail -1)/android.jar
TARGET=$(basename "$(dirname "$JAR")" | sed 's/android-//')
NDK=$(ls -d "$SDK"/ndk/* 2>/dev/null | sort -V | tail -1 || true)
[ -n "$NDK" ] || { echo "Android NDK not found under $SDK/ndk (needed for llvm-strip)" >&2; exit 1; }
STRIP=$(ls "$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip | head -1)
if [ -n "${JAVA_HOME:-}" ]; then export PATH="$JAVA_HOME/bin:$PATH"; fi
command -v javac >/dev/null || { echo "javac not found (set JAVA_HOME to a JDK 17 or later)" >&2; exit 1; }

LIBMAIN="${CTTR_LIBMAIN:-build-android/libmain.so}"
LIBSDL2="${CTTR_LIBSDL2:-build-android/_deps/sdl2-build/libSDL2.so}"
SDLSRC="${CTTR_SDL_SRC:-build-android/_deps/sdl2-src}"
SDLJAVA="$SDLSRC/android-project/app/src/main/java"
SDLRES="$SDLSRC/android-project/app/src/main/res"
for f in "$LIBMAIN" "$LIBSDL2"; do
    [ -f "$f" ] || { echo "missing $f: run scripts/build-android.sh first" >&2; exit 1; }
done
[ -d "$SDLJAVA" ] || { echo "missing SDL2's Java sources at $SDLJAVA: run scripts/build-android.sh first" >&2; exit 1; }

read -r va vb vc _ <<<"$(printf '%s' "$VER" | sed -n 's/^\([0-9]*\)\.\([0-9]*\)\.\([0-9]*\).*/\1 \2 \3/p') 0 0 0"
VCODE=$(( va * 10000 + vb * 100 + vc )); [ "$VCODE" -gt 0 ] || VCODE=1
echo "SDK $(basename "$(dirname "$BT")")/$(basename "$BT"), platform android-$TARGET, NDK $(basename "$NDK"); version $VER (code $VCODE)"

W="$OUT/apk-work"
rm -rf "$W"
mkdir -p "$W/lib/$ABI" "$W/gen" "$W/classes" "$W/dex"
APK="$OUT/cttr-nx-android-$VER.apk"

echo "== native libraries (stripped)"
cp "$LIBSDL2" "$LIBMAIN" "$W/lib/$ABI/"
"$STRIP" --strip-unneeded "$W/lib/$ABI/libSDL2.so" "$W/lib/$ABI/libmain.so"

echo "== resources and manifest"
# SDL's android-project resources (its launcher icon and values), as the
# M1 package used; the port's own icon belongs under android/res/, which
# is compiled in too whenever it exists.
RESZIPS=()
"$BT/aapt2" compile --dir "$SDLRES" -o "$W/res-sdl.zip"
RESZIPS+=("$W/res-sdl.zip")
if [ -d android/res ]; then
    "$BT/aapt2" compile --dir android/res -o "$W/res-app.zip"
    RESZIPS+=("$W/res-app.zip")
fi
BADGED=()
if [ -n "$BADGE" ]; then
    "$BT/aapt2" compile --dir "android/res-$BADGE" -o "$W/res-badge.zip"
    BADGED=(-R "$W/res-badge.zip")  # over the plain icon of the same name
fi
# The id is the package's alone: the Java classes keep their names, which the manifest spells out in full. The log provider's
# authority has to follow the id, or two of these apps could not be on one phone.
sed -e "s/package=\"org\.cttrnx\.test\"/package=\"$APP_ID\"/" \
    -e "s/android:authorities=\"org\.cttrnx\.test\.logs\"/android:authorities=\"$APP_ID.logs\"/" \
    -e "s/android:label=\"CTTR\"/android:label=\"$LABEL\"/" android/AndroidManifest.xml > "$W/AndroidManifest.xml"
echo "app: $APP_ID, \"$LABEL\"${BADGE:+, $BADGE badge}"
"$BT/aapt2" link -o "$W/base.apk" -I "$JAR" --manifest "$W/AndroidManifest.xml" \
    --min-sdk-version $API --target-sdk-version "$TARGET" \
    --version-code "$VCODE" --version-name "$VER" \
    --java "$W/gen" ${BADGED[@]+"${BADGED[@]}"} "${RESZIPS[@]}"

echo "== Java and dex"
find "$SDLJAVA" android/java "$W/gen" -name '*.java' > "$W/sources.txt"
javac -source 11 -target 11 -nowarn -Xlint:-options -encoding UTF-8 \
      -cp "$JAR" -d "$W/classes" @"$W/sources.txt"
find "$W/classes" -name '*.class' > "$W/classes.txt"
"$BT/d8" --release --min-api $API --lib "$JAR" --output "$W/dex" $(cat "$W/classes.txt")

echo "== package"
cp "$W/base.apk" "$W/unsigned.apk"
(cd "$W/dex" && zip -q -X "$W/unsigned.apk" classes.dex)
(cd "$W" && zip -q -X -r unsigned.apk lib)
"$BT/zipalign" -p -f 4 "$W/unsigned.apk" "$W/aligned.apk"

echo "== sign"
if [ -n "${CTTR_KEYSTORE:-}" ]; then
    [ -n "${CTTR_KEYSTORE_PASS:-}" ] && [ -f "$CTTR_KEYSTORE_PASS" ] || {
        echo "CTTR_KEYSTORE is set but CTTR_KEYSTORE_PASS does not name a file holding its password" >&2; exit 1; }
    # Only --ks-pass is named: apksigner falls back to the keystore
    # password for the key, while a second file: read would consume the
    # password file's second line and fail.
    SIGN=(--ks "$CTTR_KEYSTORE" --ks-pass "file:$CTTR_KEYSTORE_PASS"
          --ks-key-alias "${CTTR_KEY_ALIAS:-cttr-android}")
    echo "keystore: $CTTR_KEYSTORE"
else
    echo "WARNING: CTTR_KEYSTORE is not set, minting a throwaway key in the work folder." >&2
    echo "An APK signed with it cannot update an app installed from any other key." >&2
    TPASS=$(head -c 18 /dev/urandom | base64 | tr -d '/+=' | head -c 24)
    printf '%s' "$TPASS" > "$W/throwaway.pass"
    keytool -genkeypair -keystore "$W/throwaway.keystore" -alias throwaway \
        -keyalg RSA -keysize 2048 -validity 3650 \
        -dname "CN=CTTR throwaway test key" \
        -storepass "$TPASS" -keypass "$TPASS" >/dev/null 2>&1
    SIGN=(--ks "$W/throwaway.keystore" --ks-pass "file:$W/throwaway.pass"
          --ks-key-alias throwaway)
fi
"$BT/apksigner" sign "${SIGN[@]}" --out "$APK" "$W/aligned.apk"

echo "== signer certificate"
"$BT/apksigner" verify --print-certs "$APK"
ls -l "$APK"
if command -v sha256sum >/dev/null; then sha256sum "$APK"; else shasum -a 256 "$APK"; fi
echo "APK: $APK"
