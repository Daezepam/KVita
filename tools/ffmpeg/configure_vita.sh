#!/usr/bin/env bash
set -e

export VITASDK=/opt/vitasdk
export PATH=$VITASDK/bin:$PATH

./configure \
    --arch=armv7-a \
    --target-os=none \
    --enable-cross-compile \
    --cross-prefix=arm-vita-eabi- \
    --disable-doc \
    --disable-programs \
    --disable-everything \
    --enable-avcodec \
    --enable-avformat \
    --enable-swscale \
    --enable-decoder=h264 \
    --enable-decoder=aac \
    --enable-decoder=mp3 \
    --enable-demuxer=mpegts \
    --enable-demuxer=aac \
    --enable-demuxer=mov \
    --enable-demuxer=hls \
    --enable-parser=h264 \
    --enable-parser=aac \
    --enable-protocol=file \
    --disable-pic \
    --disable-asm \
    --prefix=/opt/vitasdk/arm-vita-eabi \
    --extra-cflags="-O2 -march=armv7-a -mtune=cortex-a9 -ffast-math -Wno-incompatible-pointer-types"
