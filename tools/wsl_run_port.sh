#!/bin/bash
# Boots the ps3recomp port of BLJM61248 inside WSL (Linux x86_64, null RSX).
# Usage (from Windows): wsl -d Ubuntu-24.04 -- bash /mnt/f/basara_work/ps3/tools/wsl_run_port.sh [seconds] [extra env...]
D=$HOME/b4s
R=${B4S_RUN:-$D/run}            # B4S_RUN / B4S_BUILD: per-agent dirs (see wsl_battle_profile.sh)
BUILD=${B4S_BUILD:-$D/build-linux}
SECS=${1:-120}; shift
# B4S_DISC / B4S_FLASH: the disc and dev_flash on another host (<build-host> keeps copies under ~/b4s/data).
export PS3_VFS_ROOT=${B4S_DISC:-/mnt/f/basara_work/ps3/disc/BLJM61248}
export PS3_DEV_FLASH=${B4S_FLASH:-/mnt/f/basara_work/ps3/rpcs3/dev_flash}
export PS3_HDD0_ROOT=$R/hdd0
# GCM_PARK_GRACE_MS: the FIFO walker resyncs to put after this long on a self-JUMP park. The 50 ms default
# wedges a starved host (review R21: the rn_ab1 2-thread stall); 5000 as on the X6.
export GCM_PARK_GRACE_MS=${GCM_PARK_GRACE_MS:-5000}
export PS3_HDD1_ROOT=$R/hdd1
export PS3_TITLE="BLJM61248"
for kv in "$@"; do export "$kv"; done
cd $R
ulimit -c 0   # no core dumps: WSL copies them to %TEMP%/wsl-crashes on C:
timeout -k 10 -s TERM $SECS $BUILD/MyGameRecomp $D/eboot/EBOOT.elf > $R/run.log 2>&1
echo "exit=$?" >> $R/run.log
tail -n 40 $R/run.log
