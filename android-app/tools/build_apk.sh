#!/bin/bash
# B4S PS3 app: stage the native libraries built on <build-host> and package the APK here (Git Bash).
#   bash tools/build_apk.sh [fetch|stage|apk|all] [version] [code]
#
# fetch: the stripped libmain.so (port/CMakeLists.txt, -DPORT_ANDROID_APP=ON, built in <build-host>
#        ~/ag/apk3/build-android-app) and libadrenotools' hook libraries, stripped there with the NDK's llvm-strip,
#        copied to build/native/jniLibs/arm64-v8a. They must sit in nativeLibraryDir (app/build.gradle keeps
#        useLegacyPackaging).
#        With FFMPEG_LIBS (default /f/basara_work/ffmpeg-android/arm64-v8a) holding libavcodec.so and
#        libavutil.so (third_party/ffmpeg/fetch_and_build.sh android-arm64), they go there too: the movies.
# stage: the Turnip build the PS4-base app bundles (B4S-Android third_party/drivers/vauzi-710-v4.6, Mesa, MIT) to
#        build/native/assets/gpu_driver; FFmpeg's licence and build note to build/native/assets/licenses/ffmpeg.
# apk:   gradle (offline, AGP 8.13.1 / Gradle 9.1 as B4S-Android), signed with the debug key.
# Output: build/apk/b4s-ps3-<version>-android-arm64.apk
#
# Only packaging runs on this PC (short on RAM); every compile is on <build-host>.
set -e
MODE=${1:-all}; VERSION=${2:-0.1.1}; CODE=${3:-2}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
NATIVE=$ROOT/build/native
LIBS=$NATIVE/jniLibs/arm64-v8a
DRIVER=/f/basara_work/B4S-Android/third_party/drivers/vauzi-710-v4.6/libvulkan_freedreno.so
FFMPEG_LIBS=${FFMPEG_LIBS:-/f/basara_work/ffmpeg-android/arm64-v8a}
rn() { ssh -o BatchMode=yes ${BUILD_HOST:-build-host} "$@" 2>&1 | tr -d '\0' | grep -v bogus; }

fetch() {
    # rn_strip_libs.sh (in <build-host>'s WSL) strips the libraries into C:\Users\user\apk3_libs. The remote shell is
    # cmd.exe: no pipes or quotes in the remote command.
    scp -q -o BatchMode=yes "$ROOT/tools/rn_strip_libs.sh" ${BUILD_HOST:-build-host}:apk3_strip.sh
    rn "wsl.exe -d Ubuntu -- bash /mnt/c/Users/user/apk3_strip.sh"
    rm -rf "$LIBS"
    mkdir -p "$LIBS"
    for f in libmain.so libhook_impl.so libmain_hook.so libfile_redirect_hook.so libgsl_alloc_hook.so; do
        scp -q -o BatchMode=yes "${BUILD_HOST:-build-host}:apk3_libs/$f" "$LIBS/$f"
        echo "lib $f $(stat -c %s "$LIBS/$f") bytes"
    done
    if [ -f "$FFMPEG_LIBS/libavcodec.so" ] && [ -f "$FFMPEG_LIBS/libavutil.so" ]; then
        for f in libavcodec.so libavutil.so; do
            cp "$FFMPEG_LIBS/$f" "$LIBS/$f"
            echo "lib $f $(stat -c %s "$LIBS/$f") bytes (FFmpeg, LGPL)"
        done
    else
        echo "no FFmpeg in $FFMPEG_LIBS: the movies are skipped"
    fi
}

stage() {
    rm -rf "$NATIVE/assets"
    mkdir -p "$NATIVE/assets/gpu_driver"
    cp "$DRIVER" "$NATIVE/assets/gpu_driver/"
    echo "bundled driver $(basename "$DRIVER") ($(( $(stat -c %s "$DRIVER") / 1024 )) KB)"
    mkdir -p "$NATIVE/assets/licenses/ffmpeg"
    cp "$ROOT/../third_party/ffmpeg/COPYING.LGPLv2.1" "$ROOT/../third_party/ffmpeg/README.md" \
       "$NATIVE/assets/licenses/ffmpeg/"
}

apk() {
    export JAVA_HOME='E:\Installers\andr\jbr'
    local gradle
    gradle=$(ls -d "$USERPROFILE"/.gradle/wrapper/dists/gradle-9.1.0-all/*/gradle-9.1.0/bin/gradle.bat 2>/dev/null | head -1)
    [ -n "$gradle" ] || { echo "Gradle 9.1 not found"; exit 1; }
    mkdir -p "$ROOT/build/logs"
    local t0; t0=$(date +%s)
    (cd "$ROOT" && cmd.exe //c "$(cygpath -w "$gradle")" --offline assembleRelease \
        -Pb4sVersionCode=$CODE -Pb4sVersionName=$VERSION) > "$ROOT/build/logs/gradle.log" 2>&1 || {
        grep -E "BUILD|error:|FAIL|went wrong|What went wrong" -A3 "$ROOT/build/logs/gradle.log" | head -30; exit 1; }
    grep -E "BUILD" "$ROOT/build/logs/gradle.log" | head -3
    local apk; apk=$(ls -t "$ROOT"/app/build/outputs/apk/release/*.apk | head -1)
    [ -n "$apk" ] && [ "$(stat -c %Y "$apk")" -ge "$t0" ] || { echo "gradle produced no new APK"; exit 1; }
    mkdir -p "$ROOT/build/apk"
    local out=$ROOT/build/apk/b4s-ps3-$VERSION-android-arm64.apk
    cp "$apk" "$out"
    echo "built $out ($(( $(stat -c %s "$out") / 1048576 )) MB) sha256 $(sha256sum "$out" | cut -c1-64)"
}

case $MODE in
    fetch) fetch ;;
    stage) stage ;;
    apk) apk ;;
    all) fetch; stage; apk ;;
    *) echo "usage: build_apk.sh [fetch|stage|apk|all] [version] [code]"; exit 1 ;;
esac
