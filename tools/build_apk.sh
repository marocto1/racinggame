#!/usr/bin/env bash
# Builds the Android APK of Drift Project.
#
# Needs: Android NDK (r26+), cmake, aapt, zipalign, apksigner, keytool and an
# android.jar (any API >= 23). On Ubuntu/Debian:
#   sudo apt install cmake aapt zipalign apksigner openjdk-17-jdk-headless android-sdk-platform-23
# The NDK is taken from $ANDROID_NDK_HOME, or downloaded from dl.google.com.
#
# Usage: tools/build_apk.sh [output.apk]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$ROOT/DriftProject.apk}"
WORK="${WORK:-/tmp/drift-android}"
ABIS="${ABIS:-arm64-v8a armeabi-v7a x86_64}"
NDK_VERSION="r27c"

# ---------------------------------------------------------------- NDK
if [ -z "${ANDROID_NDK_HOME:-}" ]; then
    for d in "$HOME/android-ndk-$NDK_VERSION" /opt/android-ndk /usr/lib/android-ndk "$HOME"/Android/Sdk/ndk/*; do
        if [ -f "$d/build/cmake/android.toolchain.cmake" ]; then ANDROID_NDK_HOME="$d"; break; fi
    done
fi
if [ -z "${ANDROID_NDK_HOME:-}" ]; then
    echo ">> NDK not found: downloading android-ndk-$NDK_VERSION from dl.google.com"
    mkdir -p "$HOME"
    curl -fL --retry 3 -o "/tmp/android-ndk-$NDK_VERSION.zip" \
        "https://dl.google.com/android/repository/android-ndk-$NDK_VERSION-linux.zip"
    (cd "$HOME" && unzip -q "/tmp/android-ndk-$NDK_VERSION.zip")
    ANDROID_NDK_HOME="$HOME/android-ndk-$NDK_VERSION"
fi
echo ">> NDK: $ANDROID_NDK_HOME"
TOOLCHAIN="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake"
STRIP="$(ls "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin/llvm-strip | head -1)"

ANDROID_JAR="${ANDROID_JAR:-}"
if [ -z "$ANDROID_JAR" ]; then
    ANDROID_JAR="$(ls -d /usr/lib/android-sdk/platforms/android-*/android.jar "$HOME"/Android/Sdk/platforms/android-*/android.jar 2>/dev/null | sort -V | tail -1)"
fi
[ -f "$ANDROID_JAR" ] || { echo "android.jar not found (set ANDROID_JAR)"; exit 1; }
echo ">> android.jar: $ANDROID_JAR"

# ---------------------------------------------------------------- native code
rm -rf "$WORK/stage"
mkdir -p "$WORK/stage/lib" "$WORK/stage/assets"
for ABI in $ABIS; do
    echo ">> building libmain.so for $ABI"
    cmake -S "$ROOT" -B "$WORK/build-$ABI" -G "Unix Makefiles" \
        -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" -DANDROID_ABI="$ABI" -DANDROID_PLATFORM=android-26 \
        -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release > "$WORK/cmake-$ABI.log"
    cmake --build "$WORK/build-$ABI" -j"$(nproc)" 2>&1 | grep -E "error|warning" | grep -v deprecated || true
    test -f "$WORK/build-$ABI/libmain.so"
    mkdir -p "$WORK/stage/lib/$ABI"
    "$STRIP" --strip-unneeded -o "$WORK/stage/lib/$ABI/libmain.so" "$WORK/build-$ABI/libmain.so"
done

# ---------------------------------------------------------------- package
cp -r "$ROOT/assets/models" "$WORK/stage/assets/models"
cp -r "$ROOT/assets/sounds" "$WORK/stage/assets/sounds"
rm -f "$WORK/unsigned.apk" "$WORK/aligned.apk"
aapt package -f -M "$ROOT/android/AndroidManifest.xml" -S "$ROOT/android/res" -A "$WORK/stage/assets" \
    -I "$ANDROID_JAR" -F "$WORK/unsigned.apk"
if ls "$WORK"/stage/lib/*/libmain.so > /dev/null 2>&1; then
    (cd "$WORK/stage" && aapt add "$WORK/unsigned.apk" lib/*/libmain.so > /dev/null)
fi
zipalign -f -p 4 "$WORK/unsigned.apk" "$WORK/aligned.apk"

# Signing key: keep it! An update of the app must be signed with the same key.
KEYSTORE="${KEYSTORE:-$ROOT/android/drift-release.keystore}"
if [ ! -f "$KEYSTORE" ]; then
    echo ">> creating signing key $KEYSTORE"
    keytool -genkeypair -keystore "$KEYSTORE" -alias drift -keyalg RSA -keysize 2048 -validity 10000 \
        -storepass driftproject -keypass driftproject -dname "CN=Drift Project, O=Drift Project, C=UZ" > /dev/null
fi
apksigner sign --ks "$KEYSTORE" --ks-key-alias drift --ks-pass pass:driftproject --key-pass pass:driftproject \
    --min-sdk-version 26 --out "$OUT" "$WORK/aligned.apk"
apksigner verify --min-sdk-version 26 "$OUT"
echo ">> done: $OUT ($(du -h "$OUT" | cut -f1))"
