#!/bin/bash
# FFmpeg for arm64 Android, only what the game's films need: build-ffmpeg.sh <ffmpeg source> <ndk> <output folder>
set -e
SRC="$(cd "$1" && pwd)" OUT=$3
T="$(ls -d "$2"/toolchains/llvm/prebuilt/*/bin | head -1)"
W="$(mktemp -d)"; cd "$W"
"$SRC/configure" --prefix="$OUT" --enable-cross-compile --target-os=android --arch=aarch64 \
  --cc="$T/aarch64-linux-android29-clang" --cxx="$T/aarch64-linux-android29-clang++" --ar="$T/llvm-ar" --ranlib="$T/llvm-ranlib" --nm="$T/llvm-nm" --strip="$T/llvm-strip" \
  --enable-static --disable-shared --enable-pic --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-network \
  --disable-avdevice --disable-avfilter --disable-postproc --enable-decoder=mpeg2video,mpeg1video --enable-parser=mpegvideo --enable-swscale --enable-swresample
make -j"$(nproc)" install
