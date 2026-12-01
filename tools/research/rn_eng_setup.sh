#!/bin/bash
# ENGINE agent workspace on <build-host> (WSL user <builduser>): ~/ag/engine, next to the shared ~/b4s and
# without changing it. Tools are expected in /mnt/c/Users/user/eng_tools (scp'd from tools/research +
# tools/pad_to_battle_st018.txt). Prepares $E/vsrc = the base runtime + research/spu-slots + spu-xfloat.
set -e
E=$HOME/ag/engine; B=$HOME/b4s; T=/mnt/c/Users/user/eng_tools
mkdir -p $E/run/hdd0/game $E/var $E/runs
[ -e $E/run/hdd0/game/BLJM61248 ] || ln -s $B/data/hdd0game/BLJM61248 $E/run/hdd0/game/BLJM61248
[ -d $E/run/hdd1 ] || cp -a $B/data/hdd1-filled $E/run/hdd1
[ -d $E/src ] || cp -a $B/src/ps3recomp $E/src
( cd $B/build-linux && ninja -t commands MyGameRecomp > $E/build_cmds.txt )
rm -rf $E/vsrc; cp -a $E/src $E/vsrc
cp $T/research/spu_task_slots.h.inc $E/vsrc/runtime/spu/spu_task_slots.h
python3 $T/research/apply_spu_slots.py $E/vsrc
python3 $T/research/apply_spu_xfloat.py $E/vsrc
md5sum $B/build-linux/MyGameRecomp; free -m | head -2
echo "ready: $E"
