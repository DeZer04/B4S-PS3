#!/bin/bash
# Android build of research/x6-build on <build-host> (review R24 readiness list), in ~/ag/engx6.
#   rn_x6_build.sh setup | configure | build JOBS | strip | x86-configure | x86-build JOBS | provenance SRC_TAR
# strip also checks with llvm-nm that the three switched objects reference g_spu_xfloat_approx and writes
# MyGameRecomp.x6.manifest.txt (md5, the configure's xfloat lines, the nm check). provenance diffs the
# reconstructed ps3recomp/ and port/ against a git archive of the commit (engine/ port/), review R27.
# The engine source is the old tree's ps3recomp (byte-identical to the merged tree the MERGE agent built) with
# the research changes applied by the anchor-based scripts, so the lift chunks' compile commands and headers
# match MERGE's and ccache (base_dir=/home/<builduser>) can serve them: same depth (~/ag/<name>/...), same names
# (lift-android, flashpic-android, lift-x86). Inputs on the Windows side of <build-host>: /mnt/c/Users/user/
# eng_oldps3recomp.tar (the old tree's ps3recomp), eng_x6build.tar (git archive of research/x6-build:
# engine port tools). Builds take `flock -s` on the measure lock.
set -e
W=$HOME/ag/engx6; B=$HOME/b4s; C=/mnt/c/Users/user; NDK=$HOME/android-ndk-r28c
LOCK=/home/${BUILD_USER:-builduser}/b4s/measure.lock
EXTRA=spu_76bc0d5cecb487b1f45a93f4e011062ca2e4842d495793144d36941bc22446a6=0x1D718
XFTUS='spu_3cf4c9b0f16120088efca79e20d2b2450259271350d86a64bed6bb135785a9ee/|flashatrac/|mstreami3dl2/'
case "$1" in
setup)
  mkdir -p $W && cd $W
  rm -rf ps3recomp port src && mkdir src && tar xf $C/eng_x6build.tar -C src
  tar xf $C/eng_oldps3recomp.tar                      # -> ps3recomp (the merged tree, original bytes)
  R=$W/src/engine; T=$W/src/tools/research
  cp $R/runtime/spu/spu_task_slots.h ps3recomp/runtime/spu/
  cp $R/runtime/spu/tests/test_spu_task_slots.c $R/runtime/spu/tests/test_spu_xfloat_approx.c ps3recomp/runtime/spu/tests/
  python3 $T/apply_spu_slots.py ps3recomp
  python3 $T/apply_spu_xfloat.py ps3recomp
  # audio-stats and thread names: whole files (none of them is included by a lift chunk)
  cp $R/libs/audio/cellAudio.c ps3recomp/libs/audio/cellAudio.c
  cp $R/include/ps3emu/thread_name.h ps3recomp/include/ps3emu/thread_name.h
  cp $R/runtime/spu/spu_task_pool.h ps3recomp/runtime/spu/spu_task_pool.h
  cp -a $W/src/port port
  [ -d lift-android ] || { cp -a $B/lift lift-android; python3 $W/src/tools/patch_lift_native.py --lift lift-android func_00FBF4A8=ppu_native_memmove; }
  [ -d lift-x86 ] || { cp -a $B/lift-x86 lift-x86; python3 $W/src/tools/patch_lift_native.py --lift lift-x86 func_00FBF4A8=ppu_native_memmove; }
  [ -d flashpic-android ] || cp -a $B/flashpic flashpic-android
  [ -d flashpic ] || cp -a $B/flashpic flashpic
  for l in sdl2null eboot spujobs; do ln -sfn $B/$l $W/$l; done   # the x86 layout of the MERGE workspace
  md5sum lift-android/ppu_recomp_012.cpp lift-android/ppu_recomp_000.cpp
  ;;
configure)
  cd $W
  cmake -S $W/port -B $W/build-android -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 \
    -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
    -DPS3RECOMP_DIR=$W/ps3recomp -DRECOMP_DIR=$W/lift-android -DSDL2_DIR=$B/sdl2null \
    -DPORT_SPU_INPUTS=$B/eboot/EBOOT.elf -DPS3RECOMP_SPU_EXTRA_FUNCS=$EXTRA -DPORT_SPU_JOBS_DIR=$B/spujobs \
    -DPORT_SPU_FLASH_PIC_DIR=$W/flashpic-android "-DPORT_RECOMP_OPT=-O1;-g0" -DPORT_ANDROID_CPU=cortex-a78 \
    "-DPORT_SPU_XFLOAT_SWITCH_TUS=$XFTUS" -DPORT_SPU_XFLOAT_EXPECT=3 > $W/cfg-android.log 2>&1
  tail -3 $W/cfg-android.log; grep -- "-- xfloat" $W/cfg-android.log | tee $W/xfloat-android.txt
  ;;
build)
  free -m | head -2
  flock -s $LOCK ninja -C $W/build-android -j ${2:-3} > $W/build-android.log 2>&1; echo "ninja exit=$?"
  tail -3 $W/build-android.log; ccache -s | head -6
  ;;
strip)
  NM=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-nm; O=$W/build-android/CMakeFiles/MyGameRecomp.dir
  objs="$(ls $O/generated_spu/spu_3cf4c9b0*/spu_recomp.c.o) $(ls $O$W/flashpic-android/flashatrac/spu_recomp.c.o) $(ls $O$W/flashpic-android/mstreami3dl2/spu_recomp.c.o)"
  M=$W/MyGameRecomp.x6.manifest.txt; : > $M.tmp; bad=0
  for o in $objs; do n=$($NM $o | grep -c " U g_spu_xfloat_approx$"); echo "nm g_spu_xfloat_approx=$n ${o#$O/}" >> $M.tmp; [ "$n" = 1 ] || bad=1; done
  o2=$(ls $O/generated_spu/*/spu_recomp.c.o | grep -v spu_3cf4c9b0 | head -1)
  echo "nm g_spu_xfloat_approx=$($NM $o2 | grep -c g_spu_xfloat_approx) (control, must be 0) ${o2#$O/}" >> $M.tmp
  [ $(grep -c "^nm g_spu_xfloat_approx=1 " $M.tmp) = 3 ] || bad=1
  [ $bad = 0 ] || { cat $M.tmp; echo "strip: the xfloat switch is missing from a switched object"; exit 1; }
  $NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip -o $W/MyGameRecomp.x6.stripped $W/build-android/MyGameRecomp
  { md5sum $W/MyGameRecomp.x6.stripped $W/build-android/MyGameRecomp; cat $W/xfloat-android.txt; cat $M.tmp; } > $M; rm -f $M.tmp
  ls -la $W/MyGameRecomp.x6.stripped; cat $M
  ;;
provenance)
  # $2: git archive of the build commit with engine/ and port/ (e.g. eng_x6src.tar)
  rm -rf $W/prov && mkdir -p $W/prov && tar xf ${2:-$C/eng_x6src.tar} -C $W/prov
  sha256sum ${2:-$C/eng_x6src.tar} $C/eng_oldps3recomp.tar $C/eng_x6build.tar
  diff -r -q $W/prov/engine $W/ps3recomp > $W/prov-engine.diff; e=$?
  diff -r -q $W/prov/port $W/port > $W/prov-port.diff; p=$?
  echo "engine diff exit=$e lines=$(wc -l < $W/prov-engine.diff); port diff exit=$p lines=$(wc -l < $W/prov-port.diff)"
  head -20 $W/prov-engine.diff $W/prov-port.diff
  ;;
x86-configure)
  cmake -S $W/port -B $W/build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
    -DPS3RECOMP_DIR=$W/ps3recomp -DRECOMP_DIR=$W/lift-x86 -DSDL2_DIR=$W/sdl2null -DPORT_SPU_INPUTS=$W/eboot/EBOOT.elf \
    -DPS3RECOMP_SPU_EXTRA_FUNCS=$EXTRA -DPORT_SPU_JOBS_DIR=$W/spujobs -DPORT_SPU_FLASH_PIC_DIR=$W/flashpic \
    -DPS3RECOMP_FIBER_BACKEND=ucontext -DPORT_RECOMP_OPT=-O1 "-DPORT_SPU_XFLOAT_SWITCH_TUS=$XFTUS" -DPORT_SPU_XFLOAT_EXPECT=3 > $W/cfg-linux.log 2>&1
  tail -3 $W/cfg-linux.log; grep -- "-- xfloat" $W/cfg-linux.log | tee $W/xfloat-linux.txt
  ;;
x86-build)
  free -m | head -2
  flock -s $LOCK ninja -C $W/build-linux -j ${2:-3} > $W/build-linux.log 2>&1; echo "ninja exit=$?"
  tail -3 $W/build-linux.log; ccache -s | head -6
  ;;
esac
