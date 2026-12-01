#!/bin/bash
# Build the sx variant (slots + xfloat-switchable audio programs) on <build-host> by relinking the shared base
# build ~/b4s/build-linux, under the build lock (flock -s). Small: ~10 TUs and one lld link.
export ENG_HOME=$HOME/ag/engine ENG_B4S=$HOME/b4s ENG_ORIG=$HOME/b4s/ps3recomp ENG_BUILD=$HOME/b4s/build-linux
export EXTRA_TUS='spu_3cf4c9b0f16120088efca79e20d2b2450259271350d86a64bed6bb135785a9ee/|flashpic/'
export EXTRA_DEFS='-DSPU_XFLOAT_APPROX_SWITCH'
free -m | head -2
flock -s /home/${BUILD_USER:-builduser}/b4s/measure.lock bash /mnt/c/Users/user/eng_tools/research/eng_variant.sh sx $ENG_HOME/vsrc 2>&1 \
  | grep -v -E "warning:|note:|^\s+[0-9]+ \||^\s+\||\^|warnings? generated|^In file included" | tail -20
