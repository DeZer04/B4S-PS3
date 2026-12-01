#!/bin/bash
# B4S PS3 app, on the Linux build host (<build-host> WSL): configure and build the app's libmain.so
# (port/ with -DPORT_ANDROID_APP=ON -DPS3RECOMP_RSX_VULKAN=ON) with the NDK.
#   bash rn_build_android.sh [configure|build|all]
# Paths (environment, defaults for an agent workspace laid out like ~/ag/apk3):
#   WS       the workspace: $WS/engine (or $WS/ps3recomp) and $WS/port            default ~/ag/apk3
#   LIFT     the Android lift: tools/patch_lift_optnone.py applied (NDK clang 19 crashes in the machine
#            scheduler on func_0003C7F0, func_0003C848 and func_0003D830 otherwise)      default $WS/lift-android
#   EBOOT    the decrypted EBOOT.elf (SPU images are found in it)                     default $WS/eboot/EBOOT.elf
#   SPUJOBS  lift_spurs_jobs.py output; FLASHPIC lift_flash_pic.py output              default $WS/spujobs, $WS/flashpic
#   DEPS     rn_android_deps.sh output                                                default ~/b4s-android-deps
#   BUILD    the build tree                                                           default $WS/build-android-app
# The lifted chunks (-O1 -g0: the NDK adds -g to every TU, ~6 GB of clang each) are built in batches sized to
# the memory free at the time (~3.6 GB per chunk; other builds share the host), largest first; then the rest
# and the link with -j6. Every step holds the shared measure lock (flock -s).
set -e
WS=${WS:-$HOME/ag/apk3}; NDK=${NDK:-$HOME/android-ndk-r28c}; LOCK=${LOCK:-$HOME/b4s/measure.lock}
ENGINE=$WS/engine; [ -d $ENGINE ] || ENGINE=$WS/ps3recomp
LIFT=${LIFT:-$WS/lift-android}; EBOOT=${EBOOT:-$WS/eboot/EBOOT.elf}
SPUJOBS=${SPUJOBS:-$WS/spujobs}; FLASHPIC=${FLASHPIC:-$WS/flashpic}
DEPS=${DEPS:-$HOME/b4s-android-deps}; B=${BUILD:-$WS/build-android-app}; L=$B.log
# research/spu-xfloat: the audio SPU programs (MultiStream, flashATRAC, I3DL2) get the run-time switch for
# approximate floats (PS3RECOMP_SPU_XFLOAT_APPROX); the configure checks that exactly XFEXPECT sources match.
XFTUS=${XFTUS:-spu_3cf4c9b0f16120088efca79e20d2b2450259271350d86a64bed6bb135785a9ee/|flashatrac/|mstreami3dl2/}
XFEXPECT=${XFEXPECT:-3}

configure() {
    grep -q optnone $LIFT/ppu_recomp_000.cpp || { echo "$LIFT: run tools/patch_lift_optnone.py first"; exit 1; }
    cmake -S $WS/port -B $B -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 \
      -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
      -DPS3RECOMP_DIR=$ENGINE -DRECOMP_DIR=$LIFT "-DPORT_RECOMP_OPT=-O1;-g0" -DPORT_SPU_INPUTS=$EBOOT \
      -DPS3RECOMP_SPU_EXTRA_FUNCS=spu_76bc0d5cecb487b1f45a93f4e011062ca2e4842d495793144d36941bc22446a6=0x1D718 \
      -DPORT_SPU_JOBS_DIR=$SPUJOBS -DPORT_SPU_FLASH_PIC_DIR=$FLASHPIC \
      -DPS3RECOMP_RSX_VULKAN=ON -DPORT_ANDROID_APP=ON       "-DPORT_SPU_XFLOAT_SWITCH_TUS=$XFTUS" -DPORT_SPU_XFLOAT_EXPECT=$XFEXPECT \
      -DSDL2_DIR=$DEPS/sdl2/lib/cmake/SDL2 -Dglslang_DIR=$DEPS/glslang/lib/cmake/glslang \
      > $B-configure.log 2>&1 || { tail -30 $B-configure.log; exit 1; }
    grep -E "SDL2|Vulkan|Lifted|SPURS|plug-ins|xfloat:" $B-configure.log || true
}

build() {
    cd $B
    echo "$(date +%T) start" >> $L
    objs=$(ninja -t targets all | grep -oE "^CMakeFiles/MyGameRecomp.dir/[^:]*/ppu_recomp_[0-9]+\.cpp\.o" | sort -u)
    order=$(for o in $objs; do s=${o#CMakeFiles/MyGameRecomp.dir}; s=${s%.o}; echo "$(stat -L -c %s $s) $o"; done |
            sort -rn | awk '{print $2}')
    # (Not "ninja -n": the CMake glob re-check makes every dry run report work.) Ninja and clang leave no
    # partial object behind, so one that exists is done.
    pending() { for o in $order; do [ -s $o ] || echo $o; done; }
    while :; do
        left=$(pending); [ -z "$left" ] && break
        avail=$(awk '/MemAvailable/ {print int($2/1048576)}' /proc/meminfo)
        k=$(( (avail - 1) * 10 / 36 )); [ $k -lt 1 ] && k=1; [ $k -gt 6 ] && k=6
        batch=$(echo "$left" | head -$k | tr '\n' ' ')
        echo "$(date +%T) avail=${avail}G batch of $k: $(echo $batch | sed 's#CMakeFiles/MyGameRecomp.dir[^ ]*/##g')" >> $L
        flock -s $LOCK ninja -j$k $batch >> $L 2>&1 || { echo "BATCH FAILED" >> $L; grep -E "error:|FAILED|Killed" $L | tail -5; exit 1; }
    done
    echo "$(date +%T) lift done; the rest" >> $L
    rc=0; flock -s $LOCK ninja -j6 >> $L 2>&1 || rc=$?
    echo "$(date +%T) rc=$rc" >> $L
    grep -E "error:|FAILED" $L | head -20 || true
    ls -la $B/libmain.so
    return $rc
}

case ${1:-all} in
    configure) configure ;;
    build) build ;;
    all) [ -f $B/build.ninja ] || configure; build ;;
    *) echo "usage: rn_build_android.sh [configure|build|all]"; exit 1 ;;
esac
