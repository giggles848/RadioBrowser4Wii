#!/bin/sh
# Rebuilds the FFmpeg libraries in this folder.
# Run it from a clean FFmpeg 7.1.6 source tree after: git apply tx_trim.patch
# devkitPPC must be on PATH.
set -e
./configure --prefix="$PWD/out" --enable-cross-compile --cross-prefix=powerpc-eabi- --arch=ppc --cpu=750 --target-os=none --cc=powerpc-eabi-gcc --enable-static --disable-shared --disable-everything --disable-programs --disable-doc --disable-network --disable-autodetect --disable-avdevice --disable-avfilter --disable-swresample --disable-swscale --disable-postproc --disable-debug --disable-runtime-cpudetect --disable-pthreads --disable-w32threads --disable-os2threads --disable-asm --disable-iconv --enable-decoder='h264,mpeg4,vp8,aac,mp3float,mp3,vorbis,mpeg2video,mpeg1video,flv,h263,msmpeg4v1,msmpeg4v2,msmpeg4v3,wmv1,wmv2,ac3,flac,mp2float,wmav1,wmav2,pcm_s16le,pcm_u8,pcm_s16be,pcm_s24le,pcm_s32le,pcm_f32le,pcm_alaw,pcm_mulaw,adpcm_ima_wav,adpcm_ms,adpcm_ima_qt' --enable-parser='h264,aac,mpegaudio,mpeg4video,vp8,mpegvideo,h263,ac3,flac' --enable-demuxer='mov,mp3,aac,avi,matroska,flv,asf,mpegps,mpegts,flac,ac3,wav,mpegvideo,m4v,h264' --enable-protocol=file --enable-small --extra-cflags='-mcpu=750 -meabi -mhard-float -O2 -DGEKKO'
make
make install
