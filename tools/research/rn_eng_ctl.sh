#!/bin/bash
# Exact-audio control on <build-host> (review R33): is the merged tree, the host or the stage why exact-mode audio fell
# behind in x6smoke (61-83 % of blocks with data on idle cores)? Two boots, exact floats only, the same route from
# the same fresh copy of the save (hdd1-filled), under flock -x -o each:
#   pre    = the shared pre-merge base (~/b4s/build-linux) relinked with slots v2 + audio-stats ("ctl" variant in
#            ~/ag/engine, eng_variant.sh; no SPU TU is rebuilt, so the audio programs are the base's exact build)
#   merged = the research/x6-build x86 binary of x6smoke (~/ag/engx6/build-linux)
# Segments: A/A pool, then pool vs 6 slots ABBA x2. Results: ~/ag/engine/ctl_{pre,merged}/runs/ctl_*/ (table.txt).
# Needs /mnt/c/Users/user/eng_tools/audio_stats.patch (research/audio-stats against the pre-merge cellAudio.c).
E=$HOME/ag/engine; B=$HOME/b4s; W=$HOME/ag/engx6; T=/mnt/c/Users/user/eng_tools; L=/home/${BUILD_USER:-builduser}/b4s/measure.lock
echo "start $(date)"; free -m | head -2
md5sum $B/build-linux/MyGameRecomp $W/build-linux/MyGameRecomp; stat -c '%y %n' $B/build-linux/MyGameRecomp
rm -rf $E/vsrc_ctl && cp -a $E/src $E/vsrc_ctl || exit 1
cp $T/research/spu_task_slots.h.inc $E/vsrc_ctl/runtime/spu/spu_task_slots.h
python3 $T/research/apply_spu_slots.py $E/vsrc_ctl || exit 1
( cd $E/vsrc_ctl && sed 's/\r$//' $T/audio_stats.patch > /tmp/as_ctl.patch && sed -i 's/\r$//' libs/audio/cellAudio.c \
  && patch -p2 --no-backup-if-mismatch < /tmp/as_ctl.patch ) || { echo "audio-stats patch failed"; exit 1; }
grep -c audio_stats_flush $E/vsrc_ctl/libs/audio/cellAudio.c
export ENG_HOME=$E ENG_B4S=$B ENG_ORIG=$B/ps3recomp ENG_BUILD=$B/build-linux; unset EXTRA_TUS EXTRA_DEFS
flock -s $L bash $T/research/eng_variant.sh ctl $E/vsrc_ctl 2>&1 | grep -E "^changed|^link|rror" | tail -8
[ -x $E/var/ctl/MyGameRecomp ] || { echo "ctl build failed"; exit 1; }
md5sum $E/var/ctl/MyGameRecomp
SEGS="0:all:0 0:all:0 6:all:0 0:all:0 0:all:0 6:all:0 6:all:0 0:all:0 0:all:0 6:all:0"
for arm in pre:$E/var/ctl/MyGameRecomp merged:$W/build-linux/MyGameRecomp; do
  n=${arm%%:*}; bin=${arm#*:}; D=$E/ctl_$n
  mkdir -p $D/run/hdd0/game $D/runs
  [ -e $D/run/hdd0/game/BLJM61248 ] || ln -s $B/data/hdd0game/BLJM61248 $D/run/hdd0/game/BLJM61248
  rm -rf $D/run/hdd1 $D/runs/ctl_$n; cp -a $B/data/hdd1-filled $D/run/hdd1
  export ENG_HOME=$D ENG_OUT=$D/runs ENG_DISC=$B/data/BLJM61248 ENG_FLASH=$B/data/dev_flash ENG_EBOOT=$B/eboot/EBOOT.elf
  export GCM_PARK_GRACE_MS=5000
  echo "$n: waiting for the measure lock $(date)"
  flock -x -o $L bash $T/research/eng_launch.sh eng_abrun.sh ctl_$n $bin 25 "$SEGS"
  python3 $T/research/eng_report.py --table $D/runs/ctl_$n/seg*/ > $D/runs/ctl_$n/table.txt 2>&1
  echo "$n: done $(date); resync=$(grep -c 'FIFO resync' $D/run/run.log)"; grep -E "stage|battle" $D/runs/ctl_$n/info.txt
done
echo "end $(date)"
