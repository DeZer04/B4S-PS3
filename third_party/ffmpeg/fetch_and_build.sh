#!/bin/bash
# A minimal LGPL FFmpeg for the port's movies (cellVdec MPEG-2, cellAdec ATRAC3plus), as shared libraries
# that the engine opens at run time (engine/libs/codec/ffmpeg_runtime.c). The FFmpeg source is downloaded
# and checked here; it is never put into this repository. See README.md next to this script.
#
#   fetch_and_build.sh TARGET PREFIX
#     TARGET  android-arm64   NDK clang, android-30, arm64-v8a: libavcodec.so + libavutil.so (SONAME without
#                             the major, as an APK's lib/arm64-v8a needs them)
#             linux-x86_64    host clang/gcc: libavcodec.so.NN + libavutil.so.NN, for the x86 test build
#     PREFIX  install prefix: PREFIX/include (the headers the engine is built against), PREFIX/lib
#
# Environment: NDK (default ~/android-ndk-r28c), API (default 30), JOBS (default 8), WORK (download and build
# directory, default ~/ffmpeg-work), DECODERS (default mpeg2video,atrac3p; e.g. add h264 for AVC movies).
set -e
TARGET=$1; PREFIX=$2
[ -n "$TARGET" ] && [ -n "$PREFIX" ] || { sed -n '2,13p' "$0"; exit 1; }

FFMPEG_VERSION=9.1
FFMPEG_URL=https://ffmpeg.org/releases/ffmpeg-$FFMPEG_VERSION.tar.xz
FFMPEG_SHA256=1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433
NDK=${NDK:-$HOME/android-ndk-r28c}; API=${API:-30}; JOBS=${JOBS:-8}
WORK=${WORK:-$HOME/ffmpeg-work}; DECODERS=${DECODERS:-mpeg2video,atrac3p}

mkdir -p "$WORK"
TARBALL=$WORK/ffmpeg-$FFMPEG_VERSION.tar.xz
if [ ! -f "$TARBALL" ]; then
    curl -fL --retry 3 -o "$TARBALL.part" "$FFMPEG_URL"
    mv "$TARBALL.part" "$TARBALL"
fi
echo "$FFMPEG_SHA256  $TARBALL" | sha256sum -c - || { echo "sha256 mismatch: $TARBALL"; exit 1; }
SRC=$WORK/ffmpeg-$FFMPEG_VERSION
[ -d "$SRC" ] || tar -xJf "$TARBALL" -C "$WORK"

# LGPL-2.1-or-later only: no GPL or nonfree parts, no version3. Nothing but avcodec + avutil, only the decoders
# the movies need, no parsers (cellDmux cuts the access units), no programs, no autodetected system libraries.
COMMON=(
  --disable-gpl --disable-nonfree
  --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-debug
  --disable-avdevice --disable-avformat --disable-avfilter --disable-swscale --disable-swresample
  --disable-network
  --enable-shared --disable-static --enable-pic
  --enable-decoder="$DECODERS"
  --prefix="$PREFIX"
)

case $TARGET in
android-arm64)
    TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64
    EXTRA=(
      --target-os=android --arch=aarch64 --cpu=armv8-a --enable-cross-compile
      --cc=$TC/bin/aarch64-linux-android$API-clang --cxx=$TC/bin/aarch64-linux-android$API-clang++
      --ar=$TC/bin/llvm-ar --nm=$TC/bin/llvm-nm --ranlib=$TC/bin/llvm-ranlib --strip=$TC/bin/llvm-strip
      --sysroot=$TC/sysroot --enable-neon --enable-asm
      --extra-ldflags=-Wl,-z,max-page-size=16384
    )
    ;;
linux-x86_64)
    EXTRA=(--cc=${CC:-cc})
    command -v nasm >/dev/null || EXTRA+=(--disable-x86asm)
    ;;
*) echo "unknown target $TARGET"; exit 1 ;;
esac

B=$WORK/build-$TARGET
rm -rf "$B"; mkdir -p "$B"; cd "$B"
echo "configure ${COMMON[*]} ${EXTRA[*]}" > "$B/configure-line.txt"
"$SRC/configure" "${COMMON[@]}" "${EXTRA[@]}" > "$B/configure.log" 2>&1 || { tail -30 "$B/configure.log"; tail -30 ffbuild/config.log; exit 1; }
grep -E "^(License|Enabled decoders|Enabled parsers)" -A2 "$B/configure.log" || true
make -j"$JOBS" > "$B/make.log" 2>&1 || { grep -E "error|Error" "$B/make.log" | head -20; exit 1; }
make install > "$B/install.log" 2>&1
cp "$B/configure-line.txt" "$PREFIX/"
ls -la "$PREFIX/lib"
