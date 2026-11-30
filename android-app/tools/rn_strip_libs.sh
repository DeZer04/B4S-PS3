#!/bin/bash
# B4S PS3 app, in <build-host>'s WSL (tools/build_apk.sh fetch runs it): strip libmain.so and libadrenotools' hooks
# from ~/ag/apk3/build-android-app into C:\Users\user\apk3_libs, and list what libmain.so exports to Java.
set -e
B=$HOME/ag/apk3/build-android-app
BIN=$HOME/android-ndk-r28c/toolchains/llvm/prebuilt/linux-x86_64/bin
O=/mnt/c/Users/user/apk3_libs
rm -rf $O; mkdir -p $O
$BIN/llvm-strip --strip-unneeded -o $O/libmain.so $B/libmain.so
for h in libhook_impl.so libmain_hook.so libfile_redirect_hook.so libgsl_alloc_hook.so; do
    $BIN/llvm-strip --strip-unneeded -o $O/$h $(find $B/adrenotools -name $h | head -1)
done
ls -la $O
echo "JNI entry points: $($BIN/llvm-nm -D --defined-only $O/libmain.so | grep -c ' Java_')"
$BIN/llvm-nm -D --defined-only $O/libmain.so |
    grep -E " (SDL_main|JNI_OnLoad|ps3recomp_vulkan_get_instance_proc_addr|ps3recomp_pad_overlay|Java_io_github_dezer04_b4sps3_GameActivity_nativeSetTouchState)$"
