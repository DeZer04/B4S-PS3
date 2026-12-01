#!/bin/bash
# One-time setup of the ENGINE agent's local A/B workspace in WSL (this PC), next to the shared ~/b4s and
# without changing it: ~/eng/bin/base (a copy of the current ~/b4s build), ~/eng/run (own hdd0/hdd1;
# hdd0/game/BLJM61248 links the read-only patch+DLC copy), ~/eng/src (a copy of the runtime sources the
# build was made from, to patch for variants).
set -e
B=$HOME/b4s; E=$HOME/eng
mkdir -p $E/bin $E/var $E/run/hdd0/game
[ -f $E/bin/base ] || cp $B/build-linux/MyGameRecomp $E/bin/base
[ -e $E/run/hdd0/game/BLJM61248 ] || ln -s /mnt/f/basara_work/ps3/rpcs3/dev_hdd0/game/BLJM61248 $E/run/hdd0/game/BLJM61248
[ -d $E/run/hdd0/home ] || cp -a $B/run/hdd0/home $E/run/hdd0/home
[ -d $E/run/hdd0/game/BLES00000 ] || cp -a $B/run/hdd0/game/BLES00000 $E/run/hdd0/game/
[ -d $E/run/hdd1 ] || cp -a $B/run/hdd1 $E/run/hdd1
[ -d $E/run/gamedata ] || cp -a $B/run/gamedata $E/run/gamedata
[ -d $E/src ] || cp -a $B/ps3recomp $E/src
# The commands the build used: one TU compile line per object, the archive and the final link.
( cd $B/build-linux && ninja -t commands MyGameRecomp > $E/build_cmds.txt )
md5sum $E/bin/base
echo "ready: $E"
