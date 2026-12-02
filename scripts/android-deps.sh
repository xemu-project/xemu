#!/usr/bin/env bash
# Cross-compile xemu's native C/C++ dependencies for Android (arm64-v8a, API 36+).
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ABI="${ANDROID_ABI:-arm64-v8a}"
API_LEVEL="${ANDROID_API_LEVEL:-36}"
ANDROID_HOME="${ANDROID_HOME:-/opt/android-sdk}"
ANDROID_NDK_HOME="${ANDROID_NDK_HOME:-$ANDROID_HOME/ndk/30.0.16248370}"

if [[ ! -d "$ANDROID_NDK_HOME" ]]; then
  echo "Error: ANDROID_NDK_HOME not found at $ANDROID_NDK_HOME" >&2
  exit 1
fi

case "$ABI" in
  arm64-v8a)
    TRIPLE="aarch64-linux-android"
    CPU_FAMILY="aarch64"
    CPU="armv8-a"
    ;;
  *)
    echo "Unsupported ANDROID_ABI: $ABI (expected arm64-v8a)" >&2
    exit 1
    ;;
esac

TOOLCHAIN="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64"
SYSROOT="$TOOLCHAIN/sysroot"
CC="$TOOLCHAIN/bin/${TRIPLE}${API_LEVEL}-clang"
CXX="$TOOLCHAIN/bin/${TRIPLE}${API_LEVEL}-clang++"
AR="$TOOLCHAIN/bin/llvm-ar"
RANLIB="$TOOLCHAIN/bin/llvm-ranlib"
STRIP="$TOOLCHAIN/bin/llvm-strip"
NM="$TOOLCHAIN/bin/llvm-nm"

PREFIX="$PROJECT_DIR/android-libs/$ABI"
SRC_DIR="$PROJECT_DIR/android-libs/.src"
BUILD_DIR="$PROJECT_DIR/android-libs/.build-$ABI"
PKG_CONFIG_DIR="$PREFIX/lib/pkgconfig"
CROSS_FILE="$PREFIX/meson-cross.ini"

JOBS="$(nproc 2>/dev/null || echo 8)"

mkdir -p "$PREFIX/lib/pkgconfig" "$PREFIX/include" "$SRC_DIR" "$BUILD_DIR"

COMMON_CFLAGS="-fPIC -O2 -I$PREFIX/include"
COMMON_LDFLAGS="-L$PREFIX/lib -Wl,-z,max-page-size=16384"

# Generate reusable Meson cross file for Android dependencies
cat > "$CROSS_FILE" <<EOF
[binaries]
c = '$CC'
cpp = '$CXX'
ar = '$AR'
strip = '$STRIP'
nm = '$NM'
pkg-config = 'pkg-config'
cmake = '$(command -v cmake)'

[built-in options]
c_args = ['-fPIC', '-O2', '-I$PREFIX/include']
cpp_args = ['-fPIC', '-O2', '-I$PREFIX/include']
c_link_args = ['-L$PREFIX/lib', '-Wl,-z,max-page-size=16384']
cpp_link_args = ['-L$PREFIX/lib', '-Wl,-z,max-page-size=16384']

[properties]
pkg_config_libdir = '$PKG_CONFIG_DIR'
needs_exe_wrapper = true

[host_machine]
system = 'android'
cpu_family = '$CPU_FAMILY'
cpu = '$CPU'
endian = 'little'
EOF

export PKG_CONFIG_LIBDIR="$PKG_CONFIG_DIR"
export PKG_CONFIG_PATH=""

# 0. Provide zlib.pc for NDK's built-in libz so Meson never falls back to host /usr/include
cat > "$PKG_CONFIG_DIR/zlib.pc" <<EOF
prefix=$SYSROOT/usr
exec_prefix=\${prefix}
libdir=\${exec_prefix}/lib
includedir=\${prefix}/include

Name: zlib
Description: Android NDK built-in zlib
Version: 1.3.1
Libs: -lz
EOF

fetch_and_extract() {
  local name="$1"
  local url="$2"
  local archive="$SRC_DIR/$(basename "$url")"
  local target_dir="$SRC_DIR/$name"

  if [[ -d "$target_dir" ]]; then
    return
  fi

  if [[ ! -f "$archive" ]]; then
    echo ">>> Downloading $name from $url"
    curl -fSL "$url" -o "$archive"
  fi

  echo ">>> Extracting $name"
  mkdir -p "$target_dir"
  tar -xf "$archive" -C "$target_dir" --strip-components=1
}

# 1. libffi 3.4.6
if [[ ! -f "$PKG_CONFIG_DIR/libffi.pc" ]]; then
  fetch_and_extract "libffi-3.4.6" \
    "https://github.com/libffi/libffi/releases/download/v3.4.6/libffi-3.4.6.tar.gz"
  rm -rf "$BUILD_DIR/libffi"
  mkdir -p "$BUILD_DIR/libffi"
  (
    cd "$BUILD_DIR/libffi"
    CC="$CC" CXX="$CXX" AR="$AR" RANLIB="$RANLIB" STRIP="$STRIP" \
      CFLAGS="$COMMON_CFLAGS" LDFLAGS="$COMMON_LDFLAGS" \
      "$SRC_DIR/libffi-3.4.6/configure" \
        --host="$TRIPLE" \
        --prefix="$PREFIX" \
        --enable-static \
        --disable-shared \
        --disable-docs
    make -j"$JOBS"
    make install
  )
fi

# 2. pcre2 10.44
if [[ ! -f "$PKG_CONFIG_DIR/libpcre2-8.pc" ]]; then
  fetch_and_extract "pcre2-10.44" \
    "https://github.com/PCRE2Project/pcre2/releases/download/pcre2-10.44/pcre2-10.44.tar.gz"
  rm -rf "$BUILD_DIR/pcre2"
  cmake -S "$SRC_DIR/pcre2-10.44" -B "$BUILD_DIR/pcre2" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$ABI" \
    -DANDROID_PLATFORM="android-$API_LEVEL" \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" \
    -DCMAKE_C_FLAGS="-fPIC -O2" \
    -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-z,max-page-size=16384" \
    -DBUILD_SHARED_LIBS=OFF \
    -DPCRE2_BUILD_PCRE2_8=ON \
    -DPCRE2_BUILD_PCRE2GREP=OFF \
    -DPCRE2_BUILD_TESTS=OFF \
    -DPCRE2_SUPPORT_JIT=OFF
  cmake --build "$BUILD_DIR/pcre2" -j"$JOBS"
  cmake --install "$BUILD_DIR/pcre2"
fi

# 3. glib 2.82.4 (static, no NLS/gettext, no libmount/selinux)
if [[ ! -f "$PKG_CONFIG_DIR/glib-2.0.pc" ]]; then
  fetch_and_extract "glib-2.82.4" \
    "https://download.gnome.org/sources/glib/2.82/glib-2.82.4.tar.xz"
  rm -rf "$BUILD_DIR/glib"
  meson setup "$BUILD_DIR/glib" "$SRC_DIR/glib-2.82.4" \
    --cross-file="$CROSS_FILE" \
    --prefix="$PREFIX" \
    --libdir=lib \
    --default-library=static \
    --buildtype=release \
    -Dnls=disabled \
    -Dtests=false \
    -Dinstalled_tests=false \
    -Dintrospection=disabled \
    -Dlibmount=disabled \
    -Dselinux=disabled \
    -Dxattr=false \
    -Dlibelf=disabled \
    -Dman-pages=disabled \
    -Ddtrace=disabled \
    -Dsystemtap=disabled \
    -Dsysprof=disabled
  ninja -C "$BUILD_DIR/glib" -j"$JOBS"
  ninja -C "$BUILD_DIR/glib" install
fi

# 4. pixman 0.44.2 (static)
if [[ ! -f "$PKG_CONFIG_DIR/pixman-1.pc" ]]; then
  fetch_and_extract "pixman-0.44.2" \
    "https://www.cairographics.org/releases/pixman-0.44.2.tar.gz"
  rm -rf "$BUILD_DIR/pixman"
  meson setup "$BUILD_DIR/pixman" "$SRC_DIR/pixman-0.44.2" \
    --cross-file="$CROSS_FILE" \
    --prefix="$PREFIX" \
    --libdir=lib \
    --default-library=static \
    --buildtype=release \
    -Dtests=disabled \
    -Ddemos=disabled \
    -Dgtk=disabled \
    -Dlibpng=disabled \
    -Da64-neon=enabled
  ninja -C "$BUILD_DIR/pixman" -j"$JOBS"
  ninja -C "$BUILD_DIR/pixman" install
fi

# 5. libsamplerate 0.2.2 (static)
if [[ ! -f "$PKG_CONFIG_DIR/samplerate.pc" ]]; then
  fetch_and_extract "libsamplerate-0.2.2" \
    "https://github.com/libsndfile/libsamplerate/releases/download/0.2.2/libsamplerate-0.2.2.tar.xz"
  rm -rf "$BUILD_DIR/libsamplerate"
  cmake -S "$SRC_DIR/libsamplerate-0.2.2" -B "$BUILD_DIR/libsamplerate" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$ABI" \
    -DANDROID_PLATFORM="android-$API_LEVEL" \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" \
    -DCMAKE_C_FLAGS="-fPIC -O2" \
    -DBUILD_SHARED_LIBS=OFF \
    -DBUILD_TESTING=OFF \
    -DLIBSAMPLERATE_EXAMPLES=OFF
  cmake --build "$BUILD_DIR/libsamplerate" -j"$JOBS"
  cmake --install "$BUILD_DIR/libsamplerate"
fi

# 6. libslirp 4.8.0 (static)
if [[ ! -f "$PKG_CONFIG_DIR/slirp.pc" ]]; then
  fetch_and_extract "libslirp-4.8.0" \
    "https://gitlab.freedesktop.org/slirp/libslirp/-/archive/v4.8.0/libslirp-v4.8.0.tar.gz"
  rm -rf "$BUILD_DIR/libslirp"
  meson setup "$BUILD_DIR/libslirp" "$SRC_DIR/libslirp-4.8.0" \
    --cross-file="$CROSS_FILE" \
    --prefix="$PREFIX" \
    --libdir=lib \
    --default-library=static \
    --buildtype=release
  ninja -C "$BUILD_DIR/libslirp" -j"$JOBS"
  ninja -C "$BUILD_DIR/libslirp" install
fi

# 7. SDL3 (static, built with NDK Android toolchain for full Android/AAudio/Vulkan/JNI support)
if [[ ! -f "$PKG_CONFIG_DIR/sdl3.pc" ]]; then
  SDL3_SRC="$PROJECT_DIR/subprojects/sdl3"
  if [[ ! -d "$SDL3_SRC" ]]; then
    SDL3_SRC="$SRC_DIR/sdl3"
    if [[ ! -d "$SDL3_SRC" ]]; then
      echo ">>> Cloning SDL3 (f00dc919ca35b9756316e86c4777392de442f9b2)"
      git clone --depth 1 --revision=f00dc919ca35b9756316e86c4777392de442f9b2 \
        https://github.com/libsdl-org/SDL "$SDL3_SRC"
    fi
  fi
  rm -rf "$BUILD_DIR/sdl3"
  cmake -S "$SDL3_SRC" -B "$BUILD_DIR/sdl3" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$ABI" \
    -DANDROID_PLATFORM="android-$API_LEVEL" \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" \
    -DCMAKE_C_FLAGS="-fPIC -O2" \
    -DSDL_STATIC=ON \
    -DSDL_SHARED=OFF \
    -DSDL_VULKAN=ON \
    -DSDL_CAMERA=OFF \
    -DSDL_DISKAUDIO=OFF \
    -DSDL_DUMMYVIDEO=OFF \
    -DSDL_FRIBIDI=OFF \
    -DSDL_GPU=OFF \
    -DSDL_HAPTIC=OFF \
    -DSDL_LIBTHAI=OFF \
    -DSDL_POWER=OFF \
    -DSDL_RENDER=OFF \
    -DSDL_SENSOR=OFF \
    -DSDL_TEST_LIBRARY=OFF \
    -DSDL_TRAY=OFF \
    -DSDL_VIRTUAL_JOYSTICK=OFF
  cmake --build "$BUILD_DIR/sdl3" -j"$JOBS"
  cmake --install "$BUILD_DIR/sdl3"
fi

# 8. dsp56300-emu-ffi 0.1.3 (Rust staticlib for aarch64-linux-android)
if [[ ! -f "$PKG_CONFIG_DIR/dsp56300-emu-ffi.pc" ]]; then
  fetch_and_extract "dsp56300-0.1.3" \
    "https://github.com/xemu-project/dsp56300/archive/refs/tags/v0.1.3.tar.gz"
  (
    cd "$SRC_DIR/dsp56300-0.1.3"
    rustup target add aarch64-linux-android
    CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$CC" \
    CARGO_TARGET_AARCH64_LINUX_ANDROID_AR="$AR" \
    CC_aarch64_linux_android="$CC" \
    AR_aarch64_linux_android="$AR" \
      cargo build --release --target aarch64-linux-android -p dsp56300-emu-ffi
    cp target/aarch64-linux-android/release/libdsp56300_emu_ffi.a "$PREFIX/lib/"
    find . -name 'dsp56300.h' -exec cp {} "$PREFIX/include/" \;
  )
  cat > "$PKG_CONFIG_DIR/dsp56300-emu-ffi.pc" <<EOF
prefix=$PREFIX
exec_prefix=\${prefix}
libdir=\${exec_prefix}/lib
includedir=\${prefix}/include

Name: dsp56300-emu-ffi
Description: Motorola DSP56300 emulator FFI (Android)
Version: 0.1.3
Libs: -L\${libdir} -ldsp56300_emu_ffi -ldl -lm
Cflags: -I\${includedir}
EOF
fi

echo "=== Android dependencies ready in $PREFIX ==="
pkg-config --modversion libffi libpcre2-8 glib-2.0 gmodule-no-export-2.0 pixman-1 samplerate slirp sdl3 dsp56300-emu-ffi
