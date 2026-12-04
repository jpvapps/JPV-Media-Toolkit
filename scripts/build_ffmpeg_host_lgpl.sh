#!/usr/bin/env bash
# Builds FFmpeg n8.0 for the Linux test machine (CI and development) with the
# same LGPL codec set as the shipped builds (OpenH264, libvpx, dav1d, LAME,
# Opus; avfilter enabled; no libx264 / libx265), so the native tests exercise
# the encoder paths users actually get. Adapted from JPV Video Editor 1.1.0.
#   bash scripts/build_ffmpeg_host_lgpl.sh <prefix>
# Needs: build-essential nasm pkg-config git libopenh264-dev libvpx-dev libdav1d-dev libmp3lame-dev libopus-dev
set -euo pipefail
PREFIX="${1:?usage: build_ffmpeg_host_lgpl.sh <install prefix>}"
WORK="$(mktemp -d)"
git clone --depth 1 --branch n8.0 https://github.com/FFmpeg/FFmpeg.git "$WORK/ffmpeg"
cd "$WORK/ffmpeg"
./configure --prefix="$PREFIX" --enable-shared --disable-static --disable-programs --disable-doc \
  --disable-avdevice --disable-network \
  --enable-libopenh264 --enable-libdav1d --enable-libvpx --enable-libmp3lame --enable-libopus
# refuse any GPL / non-free configuration
if grep -q "CONFIG_GPL 1\|CONFIG_NONFREE 1" config.h; then
  echo "GPL or non-free configuration detected - refusing" >&2
  exit 1
fi
make -j"$(nproc)"
make install
rm -rf "$WORK"
echo "FFmpeg (LGPL) installed in $PREFIX"
