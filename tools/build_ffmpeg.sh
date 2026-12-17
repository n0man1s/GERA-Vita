#!/bin/bash
# Builds the minimal FFmpeg GERA links for movie playback: libavcodec + libavutil with only the VP6 decoder
# (On2 VP6, as in DATA/SHARED/MOVIES/*.vp6), NEON on, LGPL 2.1. Installs into $VITASDK/arm-vita-eabi.
# Patched with tools/ffmpeg-vp6-gera.patch (the same decoded pictures):
# the VP6 Huffman tables reused while their model is unchanged, and every IDCT on the NEON one (not the C idct10).
# Usage: tools/build_ffmpeg.sh [workdir]    (VITASDK must be set; configure is slow if the SDK sits on a
# Windows mount: a copy of the SDK on the Linux disk makes it ~10 s)
set -e
P=$(cd "$(dirname "$0")" && pwd)/ffmpeg-vp6-gera.patch
W=${1:-$HOME/ff}; V=n7.1.1
mkdir -p "$W"; cd "$W"
[ -d FFmpeg-$V ] || { curl -fsSL -o ff.tgz https://github.com/FFmpeg/FFmpeg/archive/refs/tags/$V.tar.gz; tar xzf ff.tgz; }
cd FFmpeg-$V
if [ ! -f .gera-patched ]; then patch -p1 < "$P"; touch .gera-patched; fi
export PATH=$VITASDK/bin:$PATH
./configure --prefix="$W/install" --enable-cross-compile --cross-prefix=arm-vita-eabi- --arch=arm --cpu=cortex-a9 \
  --target-os=none --enable-static --disable-shared --disable-everything --disable-programs --disable-doc --disable-network \
  --disable-avdevice --disable-avformat --disable-swscale --disable-swresample --disable-avfilter --disable-postproc \
  --disable-debug --disable-runtime-cpudetect --enable-neon --disable-pic --enable-decoder=vp6 \
  --extra-cflags="-mfpu=neon -mfloat-abi=hard -O3 -Wno-incompatible-pointer-types -Wno-int-conversion"
make -j4
make install
cp "$W/install/lib/libavcodec.a" "$W/install/lib/libavutil.a" "$VITASDK/arm-vita-eabi/lib/"
cp -r "$W/install/include/libavcodec" "$W/install/include/libavutil" "$VITASDK/arm-vita-eabi/include/"
