#!/system/bin/sh
# Boots the ps3recomp port of BLJM61248 on the phone (Android arm64, null RSX). Run from adb shell.
# Usage: sh /data/local/tmp/b4s/ps3/x6_run_port.sh [seconds] [extra VAR=value ...]
# Layout: /data/local/tmp/b4s/ps3/{MyGameRecomp,EBOOT.elf,dev_flash/,run/}; disc at /sdcard/PS3/games/BLJM61248.
P=/data/local/tmp/b4s/ps3
SECS=${1:-120}; shift
export PS3_VFS_ROOT=/sdcard/PS3/games/BLJM61248
export PS3_DEV_FLASH=$P/dev_flash
export PS3_HDD0_ROOT=$P/run/hdd0
export PS3_HDD1_ROOT=$P/run/hdd1
export PS3_TITLE=BLJM61248
for kv in "$@"; do export "$kv"; done
cd $P/run
START=$(date +%s)
timeout -s INT $SECS $P/MyGameRecomp $P/EBOOT.elf > $P/run/run.log 2>&1
echo "exit=$? wall=$(( $(date +%s) - START ))s" >> $P/run/run.log
tail -n 5 $P/run/run.log
