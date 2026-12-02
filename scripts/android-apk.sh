#!/usr/bin/env bash
# Offline Android APK packager using Android SDK Build-Tools 37.0.0
# (aapt2 + javac + d8 + zipalign -P 16 + apksigner) — produces a 16KB-aligned
# debug APK targeting Android 16 (minSdk 36) / Android 17 (targetSdk 37).
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ANDROID_HOME="${ANDROID_HOME:-/opt/android-sdk}"
ANDROID_NDK_HOME="${ANDROID_NDK_HOME:-$ANDROID_HOME/ndk/30.0.16248370}"
BUILD_TOOLS="${ANDROID_HOME}/build-tools/37.0.0"
PLATFORM_JAR="${ANDROID_HOME}/platforms/android-36/android.jar"
ABI="${ANDROID_ABI:-arm64-v8a}"

OUT_DIR="$PROJECT_DIR/dist/android"
WORK_DIR="$PROJECT_DIR/build/android-apk"
APK_UNSIGNED="$WORK_DIR/xemu-unsigned.apk"
APK_ALIGNED="$WORK_DIR/xemu-aligned.apk"
APK_SIGNED="$OUT_DIR/xemu-debug.apk"
KEYSTORE="$OUT_DIR/debug.keystore"

LIBXEMU="$PROJECT_DIR/build/libxemu.so"
LIBCXX="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"
SDL3_JAR="$PROJECT_DIR/android-libs/$ABI/share/java/SDL3/SDL3-3.4.20.jar"

if [[ ! -f "$LIBXEMU" ]]; then
  echo "Error: $LIBXEMU not found. Run ./build.sh -p android first." >&2
  exit 1
fi

rm -rf "$WORK_DIR"
mkdir -p "$WORK_DIR/classes" "$WORK_DIR/dex" "$WORK_DIR/stage/lib/$ABI" "$OUT_DIR"

echo ">>> Compiling Android resources (ic_launcher mipmaps) with aapt2"
RES_ZIP="$WORK_DIR/res.zip"
"$BUILD_TOOLS/aapt2" compile \
  --dir "$PROJECT_DIR/android/app/src/main/res" \
  -o "$RES_ZIP"

VERSION_CODE="${ANDROID_VERSION_CODE:-$(git -C "$PROJECT_DIR" rev-list --count HEAD 2>/dev/null || echo 100)}"
SHORT_SHA="$(git -C "$PROJECT_DIR" rev-parse --short HEAD 2>/dev/null || echo dev)"
VERSION_NAME="${ANDROID_VERSION_NAME:-0.8.139-android-${SHORT_SHA}}"
echo ">>> Linking AndroidManifest.xml + resources with aapt2 (minSdk=36, targetSdk=37, versionCode=$VERSION_CODE, versionName=$VERSION_NAME)"
sed 's/<manifest /<manifest package="app.xemu.xemu" /' \
  "$PROJECT_DIR/android/app/src/main/AndroidManifest.xml" > "$WORK_DIR/AndroidManifest.xml"
"$BUILD_TOOLS/aapt2" link \
  --manifest "$WORK_DIR/AndroidManifest.xml" \
  -I "$PLATFORM_JAR" \
  --min-sdk-version 36 \
  --target-sdk-version 37 \
  --version-code "$VERSION_CODE" \
  --version-name "$VERSION_NAME" \
  -o "$APK_UNSIGNED" \
  "$RES_ZIP"

echo ">>> Compiling LauncherActivity, XemuActivity & TouchGamepadOverlay"
javac -source 17 -target 17 \
  -classpath "$PLATFORM_JAR:$SDL3_JAR" \
  -d "$WORK_DIR/classes" \
  "$PROJECT_DIR/android/app/src/main/java/app/xemu/xemu/LauncherActivity.java" \
  "$PROJECT_DIR/android/app/src/main/java/app/xemu/xemu/XemuActivity.java" \
  "$PROJECT_DIR/android/app/src/main/java/app/xemu/xemu/TouchGamepadOverlay.java"

echo ">>> Converting classes + SDL3.jar to classes.dex with d8"
"$BUILD_TOOLS/d8" \
  --min-api 36 \
  --lib "$PLATFORM_JAR" \
  --output "$WORK_DIR/dex" \
  "$SDL3_JAR" \
  $(find "$WORK_DIR/classes" -name '*.class')

echo ">>> Staging uncompressed 16KB-aligned native libraries ($ABI)"
cp "$LIBXEMU" "$WORK_DIR/stage/lib/$ABI/libxemu.so"
cp "$LIBCXX" "$WORK_DIR/stage/lib/$ABI/libc++_shared.so"
cp "$WORK_DIR/dex/classes.dex" "$WORK_DIR/stage/classes.dex"

# Strip debug symbols from APK copy to keep APK compact while preserving build/libxemu.so
"$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" \
  "$WORK_DIR/stage/lib/$ABI/libxemu.so"

# Add classes.dex (deflated) and native .so libs (stored uncompressed for 16KB page alignment)
(
  cd "$WORK_DIR/stage"
  zip -q "$APK_UNSIGNED" classes.dex
  zip -q -0 "$APK_UNSIGNED" "lib/$ABI/libxemu.so" "lib/$ABI/libc++_shared.so"
)

echo ">>> Aligning APK to 16KB page boundaries (zipalign -P 16)"
"$BUILD_TOOLS/zipalign" -f -P 16 4 "$APK_UNSIGNED" "$APK_ALIGNED"

echo ">>> Signing debug APK with apksigner"
if [[ ! -f "$KEYSTORE" ]]; then
  keytool -genkeypair -v -keystore "$KEYSTORE" \
    -storepass android -keypass android -alias androiddebugkey \
    -keyalg RSA -keysize 2048 -validity 10000 \
    -dname "CN=xemu Debug,O=xemu,C=US" >/dev/null 2>&1
fi

"$BUILD_TOOLS/apksigner" sign \
  --ks "$KEYSTORE" \
  --ks-pass pass:android \
  --key-pass pass:android \
  --ks-key-alias androiddebugkey \
  --out "$APK_SIGNED" \
  "$APK_ALIGNED"

echo ">>> Running automated native symbol & ABI verification gates"
LLVM_NM="${ANDROID_NDK_HOME:-/opt/android-sdk/ndk/30.0.16248370}/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-nm"
IMGUI_VK_OBJ="$PROJECT_DIR/build/subprojects/imgui/libimgui.a.p/backends_imgui_impl_vulkan.cpp.o"
if [ -x "$LLVM_NM" ] && [ -f "$IMGUI_VK_OBJ" ]; then
  if "$LLVM_NM" -u "$IMGUI_VK_OBJ" | grep -E ' U vk[A-Z]'; then
    echo "ERROR: Direct vk* symbol found in imgui_impl_vulkan.cpp.o (missing IMGUI_IMPL_VULKAN_NO_PROTOTYPES)!" >&2
    exit 1
  fi
fi
if [ -x "$LLVM_NM" ]; then
  if "$LLVM_NM" -u "$LIBXEMU" | grep -E ' U (epoxy_|__errno_location|gnu_get_libc_version)'; then
    echo "ERROR: Forbidden GL/glibc undefined symbol found in libxemu.so!" >&2
    exit 1
  fi
fi

echo ">>> Verifying APK signature and 16KB page alignment"
"$BUILD_TOOLS/apksigner" verify --verbose "$APK_SIGNED" | head -n 10
"$BUILD_TOOLS/zipalign" -c -P 16 4 "$APK_SIGNED"
ls -lh "$APK_SIGNED"
