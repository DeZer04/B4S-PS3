#!/bin/bash
# Per-agent workspace on <build-host> (WSL Ubuntu, user <builduser>): rn_ag_setup.sh NAME
# ~/ag/NAME/{ps3recomp,port} are the agent's own copies (synced from F:/basara_work/ps3/ag/NAME by ag_sync.sh);
# lift-x86, sdl2null, spujobs, flashpic and eboot are symlinks to the shared ~/b4s ones. The layout mirrors ~/b4s, so
# with ccache's base_dir=/home/<builduser> the lift chunks compiled for ~/b4s/build-linux are cache hits here.
# Run dir ~/ag/NAME/run: hdd0 links the shared patch+DLC copy; hdd1 is copied from ~/b4s/data/hdd1-filled when present.
set -e
N=$1; [ -n "$N" ] || { echo "usage: rn_ag_setup.sh NAME"; exit 1; }
B=$HOME/b4s; A=$HOME/ag/$N
mkdir -p $A/run/hdd0/game
for l in lift-x86 sdl2null spujobs flashpic eboot; do ln -sfn $B/$l $A/$l; done
ln -sfn $B/data/hdd0game/BLJM61248 $A/run/hdd0/game/BLJM61248
[ -d $A/ps3recomp ] || cp -a $B/src/ps3recomp $A/ps3recomp
[ -d $A/port ] || cp -a $B/src/recomp/port $A/port
if [ ! -d $A/run/hdd1 ] && [ -d $B/data/hdd1-filled ]; then cp -a $B/data/hdd1-filled $A/run/hdd1; fi
mkdir -p $A/run/hdd1
EXTRA=spu_76bc0d5cecb487b1f45a93f4e011062ca2e4842d495793144d36941bc22446a6=0x1D718
cmake -S $A/port -B $A/build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
  -DPS3RECOMP_DIR=$A/ps3recomp -DRECOMP_DIR=$A/lift-x86 -DSDL2_DIR=$A/sdl2null -DPORT_SPU_INPUTS=$A/eboot/EBOOT.elf \
  -DPS3RECOMP_SPU_EXTRA_FUNCS=$EXTRA -DPORT_SPU_JOBS_DIR=$A/spujobs -DPORT_SPU_FLASH_PIC_DIR=$A/flashpic \
  -DPS3RECOMP_FIBER_BACKEND=ucontext -DPORT_RECOMP_OPT=-O1 > $A/cfg.log 2>&1
echo "configured $A/build-linux (build: cmake --build $A/build-linux -j3)"
