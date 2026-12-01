# FFmpeg (LGPL-2.1-or-later), for the movies

The game's movies (`nativePS3/movie/*.pam`, 153 PAMF files: MPEG-2 video 1280x720 at 29.97 fps, main
profile @ high level, with ATRAC3plus audio, stereo or 5.1, in 149 of them) are demuxed by the engine's
cellDmux and decoded by cellVdec (MPEG-2) and cellAdec (ATRAC3plus) through FFmpeg's libavcodec. FFmpeg is
**not linked**: `engine/libs/codec/ffmpeg_runtime.c` opens `libavutil` and `libavcodec` with `dlopen` the
first time a decoder is created, so the engine is built against the FFmpeg headers only, and a binary
without the libraries plays no movie pictures (the demuxer then stays the null one, see below).

Nothing of FFmpeg is in this repository except this note, the build script and the licence text. The
source is downloaded by the script, checked, and built outside the tree.

## Version and source

| | |
|---|---|
| Release | FFmpeg **9.1** "Gauss" (libavcodec 63.24.100, libavutil 61.19.100), unmodified |
| Source | <https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz> |
| sha256 | `1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433` |
| Signature | <https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz.asc>, good, by the FFmpeg release signing key `FCF9 86EA 15E6 E293 A564 4F10 B432 2F04 D676 58D8` (<https://ffmpeg.org/ffmpeg-devel.asc>), checked 2026-12-01 |
| Licence | LGPL version 2.1 or later (`COPYING.LGPLv2.1`, FFmpeg's own copy); configure reports "License: LGPL version 2.1 or later" |

## Build

`fetch_and_build.sh TARGET PREFIX` downloads, checks the sha256, configures and installs into `PREFIX`
(`include/` for the engine build, `lib/` for the run). On `<build-host>` (WSL Ubuntu 24.04, NDK r28c):

    bash third_party/ffmpeg/fetch_and_build.sh android-arm64 ~/ag/movie/ffmpeg-android
    bash third_party/ffmpeg/fetch_and_build.sh linux-x86_64  ~/ag/movie/ffmpeg-x86

Each takes about 25 s. The configure line (both targets):

    --disable-gpl --disable-nonfree --disable-everything --disable-autodetect --disable-programs
    --disable-doc --disable-debug --disable-avdevice --disable-avformat --disable-avfilter
    --disable-swscale --disable-swresample --disable-network --enable-shared --disable-static --enable-pic
    --enable-decoder=mpeg2video,atrac3p --prefix=PREFIX

plus, for `android-arm64` (`$TC` = `$NDK/toolchains/llvm/prebuilt/linux-x86_64`):

    --target-os=android --arch=aarch64 --cpu=armv8-a --enable-cross-compile
    --cc=$TC/bin/aarch64-linux-android30-clang --cxx=$TC/bin/aarch64-linux-android30-clang++
    --ar=$TC/bin/llvm-ar --nm=$TC/bin/llvm-nm --ranlib=$TC/bin/llvm-ranlib --strip=$TC/bin/llvm-strip
    --sysroot=$TC/sysroot --enable-neon --enable-asm --extra-ldflags=-Wl,-z,max-page-size=16384

and for `linux-x86_64`: `--cc=cc`, plus `--disable-x86asm` when there is no nasm (`<build-host>` has none; the
x86 build is only for testing). The exact line of a build is written to `PREFIX/configure-line.txt`.

Only two decoders (`mpeg2video`, `atrac3p`) and no parsers: cellDmux cuts the access units itself.
`DECODERS=mpeg2video,atrac3p,h264 fetch_and_build.sh ...` adds H.264 for a title with AVC movies.

### Output (android-arm64, built 2026-12-01)

| File | Size | SONAME | NEEDED |
|---|---|---|---|
| `libavcodec.so` | 607,472 bytes | `libavcodec.so` | `libavutil.so`, `libm.so`, `libc.so` |
| `libavutil.so` | 757,544 bytes | `libavutil.so` | `libm.so`, `libc.so` |

Stripped, 16 KB-aligned LOAD segments. `--target-os=android` drops the major from the file and SONAME,
which is what an APK's `lib/arm64-v8a` needs; `ffmpeg_runtime.c` opens `libavcodec.so` / `libavutil.so`
on Android and still rejects a library whose `avcodec_version()` major differs from the headers' (63).
The built libraries are kept outside the repository (`F:\basara_work\ffmpeg-android\`).

## Using it

- Engine/port build: `-DPS3RECOMP_FFMPEG_RUNTIME=ON -DPS3RECOMP_FFMPEG_INCLUDE_DIR=PREFIX/include`. The
  define and include path are PRIVATE to `ps3recomp_runtime`, so the lifted chunks keep their ccache entries.
- Run time: the libraries are found by name (Linux: `libavcodec.so.63` on the loader path; Android: the
  app's `nativeLibraryDir`), or from `PS3RECOMP_FFMPEG_DIR=<dir>`, or per library with
  `PS3RECOMP_FFMPEG_AVCODEC` / `PS3RECOMP_FFMPEG_AVUTIL`. `PS3RECOMP_FFMPEG=0` turns them off.
- With FFmpeg loaded, cellDmux demuxes PAMF for real; without it, it stays the null demuxer whose movies
  end at once (as before). `PS3_DMUX=null|pamf` forces either.
- The APK carries both `.so` files in `lib/arm64-v8a` (android-app `tools/build_apk.sh`, `FFMPEG_LIBS`) and
  this directory's `COPYING.LGPLv2.1` and README under `assets/licenses/ffmpeg/`.

## LGPL notes for distributing the APK

FFmpeg is used as separate shared libraries, unmodified, loaded at run time; anyone can rebuild them from
the source above with the configure line above and put them in place of the bundled ones. The licence
text and this note (version, source URL, configure line) go into the APK. No GPL or nonfree part of FFmpeg
is enabled (`--disable-gpl --disable-nonfree`, no `--enable-version3`).
