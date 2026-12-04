#!/usr/bin/env bash
# Builds LGPL FFmpeg for Android (arm64-v8a, armeabi-v7a, x86_64) for
# JPV Media Toolkit. Adapted from the JPV Video Editor 1.1.0 script (same
# NDK / 16 KB page alignment / unversioned SONAME / per-ABI isolation fixes);
# the toolkit additionally needs:
#   - libavfilter (scaling, fit / fill / blur, fps, denoise, loudnorm, atempo...)
#   - LAME (LGPL) MP3 encoder and Opus (BSD) encoder, linked statically
# Also:
#   - MediaCodec hardware decoders / encoders (--enable-jni --enable-mediacodec)
#   - OpenH264 (BSD, Cisco) software H.264 encoder as fallback
#   - dav1d (BSD) AV1 decoder, libvpx (BSD) VP8 / VP9 encoder
# No GPL components (no x264 / x265); the script refuses a GPL configuration.
# Output layout (used by packages/jmt_engine/android/build.gradle.kts through
# JMT_FFMPEG_ANDROID):
#   $OUT/<abi>/include, $OUT/<abi>/lib        headers + .so for linking
#   $OUT/jniLibs/<abi>/*.so                   libraries packaged into the APK
#
# Usage: ANDROID_NDK_HOME=/path/to/ndk scripts/build_ffmpeg_android.sh [out-dir]
# Needs: NDK r27+ (r28 recommended), make, meson, ninja, cmake, nasm, pkg-config,
# git, curl, sha256sum.
# Takes 20-40 minutes for the three ABIs.
set -euo pipefail

OUT="$(mkdir -p "${1:-build/ffmpeg-android}" && cd "${1:-build/ffmpeg-android}" && pwd)"
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"
API="${ANDROID_API:-24}"
ABIS="${ABIS:-arm64-v8a armeabi-v7a x86_64}"
FFMPEG_TAG="${FFMPEG_TAG:-n8.0}"
OPENH264_TAG="${OPENH264_TAG:-v2.6.0}"
DAV1D_TAG="${DAV1D_TAG:-1.5.1}"
VPX_TAG="${VPX_TAG:-v1.15.2}"
OPUS_TAG="${OPUS_TAG:-v1.5.2}"
LAME_VERSION="3.100"
LAME_SHA256="ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e"
JOBS="$(nproc 2>/dev/null || echo 4)"
SRC="$OUT/src"

[[ -d "$NDK" ]] || { echo "Set ANDROID_NDK_HOME to the Android NDK (r27+)"; exit 1; }
HOST_TAG="linux-x86_64"
[[ "$(uname -s)" == "Darwin" ]] && HOST_TAG="darwin-x86_64"
TC="$NDK/toolchains/llvm/prebuilt/$HOST_TAG"
SYSROOT="$TC/sysroot"
export PATH="$TC/bin:$PATH"

mkdir -p "$SRC"
fetch() { # repo tag dir
  [[ -d "$SRC/$3" ]] || git clone --depth 1 --branch "$2" "$1" "$SRC/$3"
}
fetch https://github.com/FFmpeg/FFmpeg.git "$FFMPEG_TAG" ffmpeg
fetch https://github.com/cisco/openh264.git "$OPENH264_TAG" openh264
fetch https://code.videolan.org/videolan/dav1d.git "$DAV1D_TAG" dav1d
fetch https://chromium.googlesource.com/webm/libvpx "$VPX_TAG" libvpx
fetch https://github.com/xiph/opus.git "$OPUS_TAG" opus
# LAME has no git repository: official release tarball, checksum verified
if [[ ! -d "$SRC/lame" ]]; then
  curl -fsSL -o "$SRC/lame.tar.gz" "https://downloads.sourceforge.net/project/lame/lame/$LAME_VERSION/lame-$LAME_VERSION.tar.gz"
  echo "$LAME_SHA256  $SRC/lame.tar.gz" | sha256sum -c -
  mkdir -p "$SRC/lame" && tar -xzf "$SRC/lame.tar.gz" -C "$SRC/lame" --strip-components=1
fi

for ABI in $ABIS; do
  case "$ABI" in
    arm64-v8a)   TRIPLE=aarch64-linux-android;   FF_ARCH=aarch64; CPU=armv8-a;  OH_ARCH=arm64;  VPX_TARGET=arm64-android-gcc;   MESON_CPU=aarch64; MESON_FAMILY=aarch64 ;;
    armeabi-v7a) TRIPLE=armv7a-linux-androideabi; FF_ARCH=arm;   CPU=armv7-a;  OH_ARCH=arm;    VPX_TARGET=armv7-android-gcc;   MESON_CPU=armv7;   MESON_FAMILY=arm ;;
    x86_64)      TRIPLE=x86_64-linux-android;    FF_ARCH=x86_64;  CPU=x86-64;   OH_ARCH=x86_64; VPX_TARGET=x86_64-android-gcc;  MESON_CPU=x86_64;  MESON_FAMILY=x86_64 ;;
    *) echo "unknown ABI $ABI"; exit 1 ;;
  esac
  PREFIX="$OUT/$ABI"
  BUILD="$OUT/build-$ABI"
  mkdir -p "$PREFIX" "$BUILD" "$OUT/jniLibs/$ABI"
  CC="$TC/bin/${TRIPLE}${API}-clang"
  CXX="$TC/bin/${TRIPLE}${API}-clang++"
  # 16 KB page alignment for Android 15+
  LDFLAGS_ALIGN="-Wl,-z,max-page-size=16384"
  echo "==== $ABI ($TRIPLE, API $API)"

  # ---- OpenH264 (shared; Android builds have an unversioned SONAME)
  if [[ ! -f "$PREFIX/lib/libopenh264.so" ]]; then
    # OpenH264 builds in its source tree. Use a fresh checkout per ABI.
    rm -rf "$BUILD/openh264"
    mkdir -p "$BUILD/openh264"
    git clone --local --no-hardlinks "$SRC/openh264" "$BUILD/openh264"
    pushd "$BUILD/openh264" >/dev/null
    make -j"$JOBS" OS=android NDKROOT="$NDK" TARGET="android-$API" NDKLEVEL="$API" ARCH="$OH_ARCH" \
      NDK_TOOLCHAIN_VERSION=clang PREFIX="$PREFIX" LDFLAGS="$LDFLAGS_ALIGN" install-shared
    popd >/dev/null
  fi

  # ---- dav1d (static, AV1 decoder)
  if [[ ! -f "$PREFIX/lib/libdav1d.a" ]]; then
    cat > "$BUILD/cross.meson" <<EOF
[binaries]
c = '$CC'
cpp = '$CXX'
ar = '$TC/bin/llvm-ar'
strip = '$TC/bin/llvm-strip'
pkg-config = 'pkg-config'
[host_machine]
system = 'android'
cpu_family = '$MESON_FAMILY'
cpu = '$MESON_CPU'
endian = 'little'
EOF
    rm -rf "$BUILD/dav1d"
    meson setup "$BUILD/dav1d" "$SRC/dav1d" --cross-file "$BUILD/cross.meson" --prefix "$PREFIX" --libdir lib \
      --default-library static --buildtype release -Denable_tools=false -Denable_tests=false -Db_pie=true -Dc_args=-fPIC
    ninja -C "$BUILD/dav1d" install
  fi

  # ---- libvpx (static, VP8 / VP9 encoder + decoder)
  if [[ ! -f "$PREFIX/lib/libvpx.a" ]]; then
    rm -rf "$BUILD/vpx" && mkdir -p "$BUILD/vpx"
    pushd "$BUILD/vpx" >/dev/null
    VPX_EXTRA=()
    [[ "$ABI" == "armeabi-v7a" ]] && VPX_EXTRA+=(--enable-neon)
    VPX_AS="$CC"
    if [[ "$ABI" == "x86_64" ]]; then
      VPX_AS="$(command -v nasm)" || { echo "NASM required for x86_64 libvpx"; exit 1; }
    fi
    # shellcheck disable=SC2097,SC2098
    CC="$CC" CXX="$CXX" AR="$TC/bin/llvm-ar" AS="$VPX_AS" LD="$CC" STRIP="$TC/bin/llvm-strip" NM="$TC/bin/llvm-nm" \
      CROSS="" "$SRC/libvpx/configure" --target="$VPX_TARGET" --prefix="$PREFIX" --enable-pic --disable-examples --disable-tools \
      --disable-docs --disable-unit-tests --disable-install-bins --enable-vp8 --enable-vp9 --enable-vp8-decoder --enable-vp9-decoder --enable-vp8-encoder --enable-vp9-encoder --enable-vp9-highbitdepth --enable-runtime-cpu-detect "${VPX_EXTRA[@]}"
    make -j"$JOBS" && make install
    popd >/dev/null
  fi

  # ---- Opus (static, BSD)
  if [[ ! -f "$PREFIX/lib/libopus.a" ]]; then
    rm -rf "$BUILD/opus"
    cmake -S "$SRC/opus" -B "$BUILD/opus" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI="$ABI" -DANDROID_PLATFORM="android-$API" \
      -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
      -DBUILD_SHARED_LIBS=OFF -DOPUS_BUILD_PROGRAMS=OFF -DOPUS_BUILD_TESTING=OFF
    cmake --build "$BUILD/opus" --target install
  fi

  # ---- LAME (static, LGPL - MP3 encoder)
  if [[ ! -f "$PREFIX/lib/libmp3lame.a" ]]; then
    rm -rf "$BUILD/lame" && cp -r "$SRC/lame" "$BUILD/lame"
    # LAME 3.100's config.sub predates some Android triples: use the host's newer copies when present
    for f in config.sub config.guess; do
      for d in /usr/share/misc /usr/share/automake-*; do [[ -f "$d/$f" ]] && cp "$d/$f" "$BUILD/lame/$f" && break; done
    done
    pushd "$BUILD/lame" >/dev/null
    CC="$CC" AR="$TC/bin/llvm-ar" RANLIB="$TC/bin/llvm-ranlib" CFLAGS="-O2 -fPIC" \
      ./configure --host="$TRIPLE" --prefix="$PREFIX" --enable-static --disable-shared --disable-frontend --disable-decoder --with-pic
    make -j"$JOBS" && make install
    popd >/dev/null
  fi

  # Fail with a specific diagnostic if the installed archive cannot link.
  cat > "$BUILD/vpx-link-check.c" <<'EOF'
#include <vpx/vp8dx.h>
#include <vpx/vp8cx.h>
int main(void) {
  return !(vpx_codec_vp8_dx() && vpx_codec_vp9_dx() &&
           vpx_codec_vp8_cx() && vpx_codec_vp9_cx());
}
EOF
  "$CC" -I"$PREFIX/include" "$BUILD/vpx-link-check.c" "$PREFIX/lib/libvpx.a" -lm -o "$BUILD/vpx-link-check"
  # ---- FFmpeg (shared, LGPL)
  rm -rf "$BUILD/ffmpeg" && mkdir -p "$BUILD/ffmpeg"
  pushd "$BUILD/ffmpeg" >/dev/null
  FF_EXTRA=()
  [[ "$ABI" == "armeabi-v7a" ]] && FF_EXTRA+=(--enable-neon --enable-thumb)
  PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig" PKG_CONFIG_LIBDIR="$PREFIX/lib/pkgconfig" \
  "$SRC/ffmpeg/configure" \
    --prefix="$PREFIX" \
    --target-os=android --arch="$FF_ARCH" --cpu="$CPU" --enable-cross-compile \
    --cc="$CC" --cxx="$CXX" --ar="$TC/bin/llvm-ar" --nm="$TC/bin/llvm-nm" --ranlib="$TC/bin/llvm-ranlib" --strip="$TC/bin/llvm-strip" \
    --sysroot="$SYSROOT" --pkg-config=pkg-config --pkg-config-flags=--static \
    --extra-cflags="-I$PREFIX/include -fPIC -O2" --extra-ldflags="-L$PREFIX/lib $LDFLAGS_ALIGN" --extra-libs="-lm" \
    --enable-shared --disable-static --enable-pic \
    --disable-programs --disable-doc --disable-avdevice --disable-network \
    --disable-vulkan --disable-debug \
    --enable-jni --enable-mediacodec \
    --enable-libopenh264 --enable-libdav1d --enable-libvpx --enable-libmp3lame --enable-libopus \
    "${FF_EXTRA[@]}"
  # the configuration must stay LGPL
  if grep -q "CONFIG_GPL 1" config.h; then echo "GPL component enabled - refusing"; exit 1; fi
  make -j"$JOBS" && make install
  popd >/dev/null

  # ---- libraries packaged into the APK
  cp "$PREFIX"/lib/libavcodec.so "$PREFIX"/lib/libavformat.so "$PREFIX"/lib/libavutil.so "$PREFIX"/lib/libavfilter.so \
     "$PREFIX"/lib/libswscale.so "$PREFIX"/lib/libswresample.so "$PREFIX"/lib/libopenh264.so "$OUT/jniLibs/$ABI/"
  # OpenH264 may need the shared C++ runtime
  if "$TC/bin/llvm-readelf" -d "$PREFIX/lib/libopenh264.so" | grep "libc++_shared.so" >/dev/null; then
    RUNTIME_TRIPLE="$TRIPLE"
    [[ "$ABI" != "armeabi-v7a" ]] || RUNTIME_TRIPLE=arm-linux-androideabi
    cp "$SYSROOT/usr/lib/$RUNTIME_TRIPLE/libc++_shared.so" "$OUT/jniLibs/$ABI/"
  fi
  # SONAMEs must be unversioned for the Android loader
  for so in "$OUT/jniLibs/$ABI"/*.so; do
    soname="$("$TC/bin/llvm-readelf" -d "$so" | sed -n 's/.*Library soname: \[\(.*\)\]/\1/p')"
    [[ -z "$soname" || "$soname" == "$(basename "$so")" ]] || { echo "Versioned SONAME $soname in $so"; exit 1; }
  done
  echo "==== $ABI done: $(ls "$OUT/jniLibs/$ABI" | tr '\n' ' ')"
done

# license texts for THIRD_PARTY_LICENSES / the APK
mkdir -p "$OUT/licenses"
cp "$SRC/ffmpeg/COPYING.LGPLv2.1" "$OUT/licenses/FFmpeg-LGPL-2.1.txt"
cp "$SRC/openh264/LICENSE" "$OUT/licenses/OpenH264-BSD.txt"
cp "$SRC/dav1d/COPYING" "$OUT/licenses/dav1d-BSD.txt"
cp "$SRC/libvpx/LICENSE" "$OUT/licenses/libvpx-BSD.txt"
cp "$SRC/opus/COPYING" "$OUT/licenses/Opus-BSD.txt"
cp "$SRC/lame/COPYING" "$OUT/licenses/LAME-LGPL.txt"
echo "FFmpeg for Android: $OUT"
