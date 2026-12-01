#!/bin/bash
# Dry run of tools/x6_abrun.sh under mksh (apt install mksh) with a fake game: checks the pid file, the cpuset
# abort (a 0x3 mask), an in-segment FIFO resync (INVALID), no flips (INVALID) and the wedge abort. Linux only.
# Dry run of tools/x6_abrun.sh under mksh on Linux: a fake game (a loop writing a log) instead of the port.
command -v mksh >/dev/null || { echo "no mksh"; exit 1; }
T=/tmp/x6dry; rm -rf $T; mkdir -p $T/run
L=$T/run/run.log; : > $L
( for m in op_01.pam cs-bg_00.pam evp038_20.pam system_019_ID_HQ.arc system_020_ID_HQ.arc m018.arc rom/em/ar_cmn.arc sound/voice/v4_h_0; do echo "open $m" >> $L; done
  n=0; start=$(date +%s)
  while true; do
    el=$(( $(date +%s) - start ))
    if [ $el -lt 14 ] || [ $el -ge 40 ]; then :; fi
    # flips for the first ~14 s, then a resync and a short pause, then flips again, then a wedge after 30 s
    if [ $el -eq 17 ] && [ ! -f $T/rs ]; then echo "[cellGcmSys] FIFO resync (jump-park) 0x1 -> put 0x2" >> $L; touch $T/rs; fi
    if [ $el -lt 30 ]; then echo "[cellGcmSys] SetPrepareFlip(bufferId=0)" >> $L; n=$((n+1)); [ $((n % 50)) = 0 ] && echo "[spu_workload] task pool: tasks=$((n*39)) slots: x" >> $L; fi
    : > $T/run/pad.txt; sleep 0.016
  done ) &
FAKE=$!
sleep 1
X6_DATA=/tmp X6_P=$T X6_DRYRUN_PID=$FAKE GAP=1 timeout 150 mksh /mnt/f/basara_work/B4S-PS3/tools/x6_abrun.sh dry 4 "0:ff:0 6:ff:1:f 6:ff:0 0:ff:0 6:ff:0 0:ff:0 6:ff:0" 2 > $T/x6_ab_dry.out 2>&1
echo "abrun exit=$?"; kill $FAKE; grep -E "segment|INVALID|abort|wedged|pid=" $T/x6_ab_dry.out | head -20
ls $T/run/ab_dry; cat $T/run/ab_dry/pid
python3 /mnt/f/basara_work/B4S-PS3/tools/x6_abreport.py $T/run/ab_dry
