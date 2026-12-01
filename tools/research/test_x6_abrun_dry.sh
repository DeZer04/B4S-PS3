#!/bin/bash
# Dry run of tools/x6_abrun.sh under mksh (apt install mksh) with a fake game: checks the pid file, the cpuset
# abort (a 0x3 mask), an in-segment FIFO resync (INVALID), no flips (INVALID) and the wedge abort, and feeds the
# report fake slots stats and audio lines (t/f, queue wait columns, the audio invariant), and the MemAvailable and
# battery-temperature aborts, and the phone-state check (locked before launch and during a run). Linux only.
# Dry run of tools/x6_abrun.sh under mksh on Linux: a fake game (a loop writing a log) instead of the port.
command -v mksh >/dev/null || { echo "no mksh"; exit 1; }
T=/tmp/x6dry; rm -rf $T; mkdir -p $T/run
# the phone-state check (review R36) reads a fake state file here instead of dumpsys
printf '  mWakefulness=Awake
    mKeyguardShowing=false
    mAodShowing=false
  mCurrentFocus=Window{5e6f u0 com.miui.home/com.miui.home.launcher.Launcher}
  topResumedActivity=ActivityRecord{3c4d u0 com.miui.home/.launcher.Launcher t2}
' > $T/state_ok
sed 's/mKeyguardShowing=false/mKeyguardShowing=true/' $T/state_ok > $T/state_locked
cp $T/state_ok $T/state; export X6_STATE_CMD="cat $T/state" X6_HOME_PKG=com.miui.home
L=$T/run/run.log; : > $L
( for m in op_01.pam cs-bg_00.pam evp038_20.pam system_019_ID_HQ.arc system_020_ID_HQ.arc m018.arc rom/em/ar_cmn.arc sound/voice/v4_h_0; do echo "open $m" >> $L; done
  n=0; start=$(date +%s)
  while true; do
    el=$(( $(date +%s) - start ))
    if [ $el -lt 14 ] || [ $el -ge 40 ]; then :; fi
    # flips for the first ~14 s, then a resync and a short pause, then flips again, then a wedge after 30 s
    # one resync 6 s after segment 2 (xf=1) starts: inside its window (4 s settle, then the 4-s segment)
    if [ ! -f $T/xs ] && [ "$(cat $T/run/xfloat.ctl 2>/dev/null)" = 1 ]; then date +%s > $T/xs; fi
    if [ -f $T/xs ] && [ ! -f $T/rs ] && [ $(( $(date +%s) - $(cat $T/xs) )) -ge 6 ]; then echo "[cellGcmSys] FIFO resync (jump-park) 0x1 -> put 0x2" >> $L; touch $T/rs; fi
    if [ $el -lt 30 ]; then echo "[cellGcmSys] SetPrepareFlip(bufferId=0)" >> $L; n=$((n+1)); [ $((n % 50)) = 0 ] && echo "[spu_workload] task pool: tasks=$((n*39)) slots: x" >> $L
      # the research/x6-build side files: slots CTL stats (39 tasks/frame) and the per-second audio statistics
      echo "tasks=$((n*39)) direct=0 queued=$((n*39)) overflow=0 blocks=0 spinhits=0 threads=6 created=6 slots=6 qwait_us_total=$((n*39*900)) qwait_us_max=3000 task_us_avg=600 stall_us=4000 qwait_hist=$((n*20)),$((n*15)),$((n*4)),0,$((n/100)),0,0,0" > $T/run/slots.ctl.stats.tmp; mv $T/run/slots.ctl.stats.tmp $T/run/slots.ctl.stats
      [ $((n % 60)) = 0 ] && echo "t=$(cut -d' ' -f1 /proc/uptime) blocks=$((180 + n % 8)) nz_blocks=70 samples=382976 nonfinite=0 clipped=0 rms=0.010000 peak=0.200000 dc=0.000000 zero_run_max=$((n % 7))" >> $T/run/audio_stats.txt
    fi
    : > $T/run/pad.txt; sleep 0.016
  done ) &
FAKE=$!
sleep 1
X6_DATA=/tmp X6_P=$T X6_DRYRUN_PID=$FAKE GAP=1 timeout 150 mksh /mnt/f/basara_work/B4S-PS3/tools/x6_abrun.sh dry 4 "0:ff:0 6:ff:1:f 6:ff:0 0:ff:0 6:ff:0 0:ff:0 6:ff:0" 2 > $T/x6_ab_dry.out 2>&1
echo "abrun exit=$?"; kill $FAKE; grep -E "segment|INVALID|abort|wedged|pid=" $T/x6_ab_dry.out | head -20
ls $T/run/ab_dry; cat $T/run/ab_dry/pid
python3 /mnt/f/basara_work/B4S-PS3/tools/x6_abreport.py $T/run/ab_dry
# The safety aborts (review R28.2): MemAvailable below the floor, and a "battery" over the limit (a fake file).
X6_DATA=/tmp X6_P=$T X6_DRYRUN_PID=$$ X6_MEM_MIN_KB=999999999 mksh /mnt/f/basara_work/B4S-PS3/tools/x6_abrun.sh mem 4 "0:ff:0" 2 2>&1 | grep -E "abort" || echo "FAIL: no MemAvailable abort"
echo 470 > $T/battemp
sed "s#BATF=/sys/class/power_supply/battery/temp#BATF=$T/battemp#" /mnt/f/basara_work/B4S-PS3/tools/x6_abrun.sh > $T/x6_abrun_bat.sh
X6_DATA=/tmp X6_P=$T X6_DRYRUN_PID=$$ mksh $T/x6_abrun_bat.sh bat 4 "0:ff:0" 2 2>&1 | grep -E "abort" || echo "FAIL: no battery abort"
# R32: strays()/repin() against a python process with a thread named "spuslot0" (prctl), unpinned at first.
python3 -c '
import ctypes, threading, time
def w():
    ctypes.CDLL(None).prctl(15, b"spuslot0", 0, 0, 0); time.sleep(20)
threading.Thread(target=w).start(); time.sleep(20)' & PY=$!
sleep 1
sed -n '/^masklist() {/,/^}/p; /^repin() {/p; /^strays() {/,/^}/p' /mnt/f/basara_work/B4S-PS3/tools/x6_abrun.sh > $T/fn.sh
mksh -c ". $T/fn.sh; G=$PY; e=\$(masklist 70); s=\$(strays \$e); echo \"before repin: \${s:-none} (expect one stray)\"; repin 70; s=\$(strays \$e); echo \"after repin: \${s:-none} (expect none)\""
kill $PY 2>/dev/null
# R36: the phone locks during a run -> the run stops by itself (no host involved)
cp $T/state_ok $T/state; ( sleep 8; cp $T/state_locked $T/state ) &
X6_DATA=/tmp X6_P=$T X6_DRYRUN_PID=$$ GAP=1 timeout 120 mksh /mnt/f/basara_work/B4S-PS3/tools/x6_abrun.sh lock 12 "0:ff:0 6:ff:0 0:ff:0 6:ff:0" 2 2>&1 | grep -E "phone state|abort" || echo "FAIL: no phone-state stop"
cp $T/state_locked $T/state
X6_DATA=/tmp X6_P=$T X6_DRYRUN_PID=$$ mksh /mnt/f/basara_work/B4S-PS3/tools/x6_abrun.sh lock0 4 "0:ff:0" 2 2>&1 | grep -E "abort" || echo "FAIL: no phone-state abort before launch"
