#!/bin/bash
# B4S PS3 app, on the Linux build host (<build-host> WSL): the Android arm64 builds of SDL2 2.32.10 (static, its Java
# side is in app/src/main/java/org/libsdl/app) and glslang 15.1.0 (static, HLSL front end, no optimizer) that
# port/ links into libmain.so with -DPORT_ANDROID_APP=ON (rn_build_android.sh).
#   bash rn_android_deps.sh [DEPS_DIR]      (default ~/b4s-android-deps; NDK=~/android-ndk-r28c)
# Out: DEPS_DIR/sdl2/lib/cmake/SDL2 (SDL2_DIR) and DEPS_DIR/glslang/lib/cmake/glslang (glslang_DIR).
# The tarballs are downloaded once into DEPS_DIR/dl. Every build holds the shared measure lock (flock -s).
set -e
D=${1:-$HOME/b4s-android-deps}; NDK=${NDK:-$HOME/android-ndk-r28c}; LOCK=${LOCK:-$HOME/b4s/measure.lock}
mkdir -p $D/dl $D/src
fetch() { [ -s $D/dl/$1 ] || curl -fL -o $D/dl/$1 "$2"; }
fetch SDL2-2.32.10.tar.gz https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz
fetch glslang-15.1.0.tar.gz https://github.com/KhronosGroup/glslang/archive/refs/tags/15.1.0.tar.gz
cd $D/src
[ -d SDL2-2.32.10 ] || tar xzf $D/dl/SDL2-2.32.10.tar.gz
[ -d glslang-15.1.0 ] || tar xzf $D/dl/glslang-15.1.0.tar.gz
TC="-DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache -G Ninja"
cmake -S $D/src/SDL2-2.32.10 -B $D/build-sdl2 $TC -DCMAKE_INSTALL_PREFIX=$D/sdl2 \
  -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_STATIC_PIC=ON -DSDL_TEST=OFF > $D/cfg-sdl2.log 2>&1 || { tail -20 $D/cfg-sdl2.log; exit 1; }
flock -s $LOCK cmake --build $D/build-sdl2 -j4 > $D/build-sdl2.log 2>&1 || { grep -E "error|FAILED" $D/build-sdl2.log | head; exit 1; }
cmake --install $D/build-sdl2 > /dev/null
cmake -S $D/src/glslang-15.1.0 -B $D/build-glslang $TC -DCMAKE_INSTALL_PREFIX=$D/glslang \
  -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DENABLE_HLSL=ON -DENABLE_OPT=OFF \
  -DGLSLANG_TESTS=OFF -DENABLE_GLSLANG_BINARIES=OFF -DENABLE_SPVREMAPPER=OFF -DGLSLANG_ENABLE_INSTALL=ON \
  -DBUILD_EXTERNAL=OFF -DENABLE_CTEST=OFF > $D/cfg-glslang.log 2>&1 || { tail -20 $D/cfg-glslang.log; exit 1; }
flock -s $LOCK cmake --build $D/build-glslang -j4 > $D/build-glslang.log 2>&1 || { grep -E "error|FAILED" $D/build-glslang.log | head; exit 1; }
cmake --install $D/build-glslang > /dev/null
echo "SDL2_DIR=$D/sdl2/lib/cmake/SDL2"
echo "glslang_DIR=$D/glslang/lib/cmake/glslang"
