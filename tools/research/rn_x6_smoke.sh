#!/bin/bash
# The merged-tree x86 smoke A/B on <build-host> (review R24 readiness list + R21 2-thread rerun), with the
# research/x6-build x86 binary from rn_x6_build.sh. One boot (st021, patch+DLC), segments from B+60:
# A/A pool, slots ABBA, approximate-audio ABBA, three pool/slots pairs on 2 threads with GCM_PARK_GRACE_MS=5000,
# A/A pool at the end. Takes the measure lock exclusively, without letting the game inherit it (flock -o).
B=$HOME/b4s; W=$HOME/ag/engx6; E=$W/eng
mkdir -p $E/run/hdd0/game $E/runs
[ -e $E/run/hdd0/game/BLJM61248 ] || ln -s $B/data/hdd0game/BLJM61248 $E/run/hdd0/game/BLJM61248
[ -d $E/run/hdd1 ] || cp -a $B/data/hdd1-filled $E/run/hdd1
export ENG_HOME=$E ENG_OUT=$E/runs ENG_DISC=$B/data/BLJM61248 ENG_FLASH=$B/data/dev_flash ENG_EBOOT=$B/eboot/EBOOT.elf
export GCM_PARK_GRACE_MS=5000
SEGS="0:all:0 0:all:0 6:all:0 0:all:0 0:all:0 6:all:0 6:all:1 6:all:0 6:all:0 6:all:1 0:0,2:0 6:0,2:0 6:0,2:0 0:0,2:0 0:0,2:0 6:0,2:0 0:all:0 0:all:0"
echo "waiting for the measure lock $(date)"
flock -x -o /home/${BUILD_USER:-builduser}/b4s/measure.lock bash /mnt/c/Users/user/eng_tools/research/eng_launch.sh eng_abrun.sh ${1:-x6smoke} $W/build-linux/MyGameRecomp 25 "$SEGS"
echo "done $(date)"
python3 /mnt/c/Users/user/eng_tools/research/eng_report.py --table $E/runs/${1:-x6smoke}/seg*/
python3 /mnt/c/Users/user/eng_tools/research/eng_report.py --fit $E/runs/${1:-x6smoke}
grep -c "FIFO resync" $E/run/run.log
