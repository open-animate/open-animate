#!/bin/sh
# Builds the FFmpeg Linux's download carries (tools/package_linux.py): FFmpeg's own decoders, AV1 through dav1d, and MP4
# written with x264 and AAC. The system's has some hundred libraries behind it, for things the app never does.
#
#     sh tools/build_ffmpeg_linux.sh ffmpeg-8.0.2.tar.xz      (from ffmpeg.org/releases)
#
# The result is in build/ffmpeg. Needs nasm, libx264-dev, libdav1d-dev and zlib1g-dev. The source goes into the download's
# licences by name and version, so keep the file as it came.
set -e
source=$(realpath "$1")
root=$(dirname "$(dirname "$(realpath "$0")")")
work="$root/build/ffmpeg-build"
rm -rf "$work" "$root/build/ffmpeg"
mkdir -p "$work"
cd "$work"
tar xf "$source" --strip-components=1
./configure --prefix=/ffmpeg --enable-shared --disable-static --disable-programs --disable-doc --disable-debug \
  --disable-autodetect --disable-network --disable-avdevice --disable-avfilter --disable-everything \
  --enable-gpl --enable-zlib --enable-libx264 --enable-libdav1d \
  --enable-decoders --enable-demuxers --enable-parsers --enable-bsfs --enable-protocol=file \
  --enable-encoder=libx264,aac --enable-muxer=mp4,mov --extra-ldflags="${EXTRA_LDFLAGS:-}" > configure.txt
make -j"$(nproc)" > make.txt 2>&1
make install DESTDIR="$root/build" > install.txt
cp COPYING.GPLv2 "$root/build/ffmpeg/LICENSE.txt"
{ basename "$source"; sha256sum "$source" | cut -d' ' -f1; } > "$root/build/ffmpeg/SOURCE.txt"
rm -rf "$work"
