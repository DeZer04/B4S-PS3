#!/bin/bash
# Build the research unit tests for arm64 and run them under qemu-aarch64 user mode on <build-host> (review R22/R24:
# "the two unit tests have run on arm64"). NDK r28c clang, static bionic; a glibc aarch64 cross build too when
# a sysroot is installed. Sources: ~/ag/engx6/ps3recomp (rn_x6_build.sh setup).
W=$HOME/ag/engx6; S=$W/ps3recomp; O=$HOME/ag/engine/arm64tests; mkdir -p $O
CC=$HOME/android-ndk-r28c/toolchains/llvm/prebuilt/linux-x86_64/bin/clang
FL="--target=aarch64-linux-android30 -static -O2 -mcpu=cortex-a78 -pthread"
I="-I$S/runtime/spu -I$S/include -I$S/runtime"
$CC $FL -D_GNU_SOURCE $S/runtime/spu/tests/test_spu_task_slots.c -o $O/t_slots 2>&1 | grep -E "error" | head -3
$CC $FL $I $S/runtime/spu/tests/test_spu_xfloat_approx.c -o $O/t_xf -lm 2>&1 | grep -E "error" | head -3
$CC $FL $I -DSPU_XFLOAT_SHADOW $S/runtime/spu/tests/test_spu_xfloat_approx.c -o $O/t_xs -lm 2>&1 | grep -E "error" | head -3
file $O/t_slots | cut -c1-120
for t in t_slots t_xf t_xs; do echo "== $t (qemu-aarch64)"; timeout 900 qemu-aarch64 $O/$t; echo "exit=$?"; done
if [ -d /usr/aarch64-linux-gnu ]; then
  echo "== glibc cross build"; clang --target=aarch64-linux-gnu -O2 -pthread -D_GNU_SOURCE $S/runtime/spu/tests/test_spu_task_slots.c -o $O/g_slots \
    && timeout 900 qemu-aarch64 -L /usr/aarch64-linux-gnu $O/g_slots; echo "exit=$?"
fi
