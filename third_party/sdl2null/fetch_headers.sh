#!/bin/bash
# Puts the SDL2 2.32.10 headers (zlib licence, SDL2-LICENSE.txt) into include/SDL2 next to this script, so
# SDL2Config.cmake + sdl2_null.c can stand in for SDL2 in headless builds (-DSDL2_DIR=<this dir>).
#   fetch_headers.sh                       download the release tarball from GitHub
#   fetch_headers.sh /path/SDL2-2.32.10.tar.gz   use a local copy (e.g. F:/basara_work/ps3/third_party/dl)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
VER=2.32.10
SHA=5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
if [ -n "$1" ]; then cp "$1" "$TMP/sdl.tgz"
else curl -fsSL -o "$TMP/sdl.tgz" "https://github.com/libsdl-org/SDL/releases/download/release-$VER/SDL2-$VER.tar.gz"; fi
echo "$SHA  $TMP/sdl.tgz" | sha256sum -c --quiet
tar xzf "$TMP/sdl.tgz" -C "$TMP" "SDL2-$VER/include"
mkdir -p "$HERE/include/SDL2"
cp "$TMP/SDL2-$VER/include/"*.h "$HERE/include/SDL2/"
echo "SDL2 $VER headers in $HERE/include/SDL2 ($(ls "$HERE/include/SDL2" | wc -l) files)"
