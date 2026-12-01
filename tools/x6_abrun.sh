#!/system/bin/sh
# In-run A/B on the Poco X6 (review R19; NOT RUN YET: the phone is off limits until the user allows it).
# A mksh port of tools/research/eng_abrun.sh plus the battle route of tools/x6_battle.sh. It needs a build with
# research/spu-slots, research/spu-xfloat and research/audio-stats (the CTL files and PS3_AUDIO_STATS).
#
#   setsid nohup sh /data/local/tmp/b4s/ps3/x6_abrun.sh TAG SEG_S "MODE:MASK:XF ..." [WARMUP_S] > .../x6_ab_TAG.out 2>&1 &
#   MODE: slots (0 = the task pool, N = N run slots)    MASK: hex CPU mask for every game thread (ff = all,
#   7f = cpu0-6 (one A78 left for the renderer), f0 = the A78s)    XF: 0/1 approximate audio floats
#   e.g. "0:ff:0 6:ff:0 6:ff:0 0:ff:0 4:ff:0 6:ff:0 6:ff:0 4:ff:0 6:ff:1 6:ff:0 6:ff:0 6:ff:1 0:7f:0 6:7f:0 6:7f:0 0:7f:0"
#   Slots pinned to the A78s: set PS3RECOMP_SPU_TASK_CPUS=4-7 in the environment of this script.
#
# Every snapshot is a few `cat`s of /proc (no per-thread sed/cut loop: that took 6-8 s inside the window,
# review R19); the counts (flips, uptime) are taken first, then the dumps. Per segment directory:
#   info (mode, mask, xf, flips, uptime at both ends), task0/1 (all threads' stat lines), sched0/1
#   (schedstat), ctxt0/1 (voluntary/nonvoluntary switches), cpu0/1 (/proc/stat per CPU), vmstat0/1,
#   slots0/1 and xf0/1 (the scheduler's and the shadow counters), tasks0/1 (the pool's task counter).
# Run-wide: freq.txt (uptime, cur/max of cpu0/4/7 every 5 s, in a background loop), audio_stats.txt,
# cgroup.txt, meminfo0.txt, run.log. Analyse on the PC with tools/x6_abreport.py OUT_DIR.
P=${X6_P:-/data/local/tmp/b4s/ps3}; R=$P/run; TAG=${1:-ab}; SEG=${2:-25}; SEGS=$3; WARM=${4:-120}; GAP=${GAP:-10}
OUT=$R/ab_$TAG; mkdir -p $OUT; PADF=$R/pad.txt; : > $PADF
CTL=$R/slots.ctl; XCTL=$R/xfloat.ctl; AST=$R/audio_stats.txt
echo 0 > $CTL; echo 0 > $XCTL; : > $AST
export PS3_VFS_ROOT=${X6_DISC:-/sdcard/PS3/games/BLJM61248} PS3_DEV_FLASH=$P/dev_flash PS3_HDD0_ROOT=$R/hdd0 PS3_HDD1_ROOT=$R/hdd1
export PS3_TITLE=BLJM61248 PAD_ALWAYS_CHANGE=1 PAD_FILE=$PADF PS3_RSX_NULL_NODRAW=1 PS3_VERBOSE=0 PS3RECOMP_SPU_TASK_POOL=1
export GCM_PARK_GRACE_MS=${GCM_PARK_GRACE_MS:-5000}
export PS3RECOMP_SPU_TASK_SLOTS_CTL=$CTL PS3RECOMP_SPU_XFLOAT_CTL=$XCTL PS3_AUDIO_STATS=$AST
cd $R
if [ -n "$X6_DRYRUN_PID" ]; then G=$X6_DRYRUN_PID; else ${X6_BIN:-$P/MyGameRecomp} $P/EBOOT.elf > $R/run.log 2>&1 & G=$!; fi
T0=$(date +%s); echo "pid=$G t0=$T0 seg=$SEG warmup=$WARM segs=$SEGS"
cat /proc/$G/cgroup > $OUT/cgroup.txt 2>&1; cat /proc/$G/cpuset >> $OUT/cgroup.txt 2>&1; cat /proc/meminfo > $OUT/meminfo0.txt
up() { cut -d' ' -f1 /proc/uptime; }
seen() { grep -q -F "$1" $R/run.log; }
freqlog() {
  while kill -0 $G 2>/dev/null; do
    echo "$(up) c0=$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq) c4=$(cat /sys/devices/system/cpu/cpu4/cpufreq/scaling_cur_freq)/$(cat /sys/devices/system/cpu/cpu4/cpufreq/scaling_max_freq) c7=$(cat /sys/devices/system/cpu/cpu7/cpufreq/scaling_cur_freq)/$(cat /sys/devices/system/cpu/cpu7/cpufreq/scaling_max_freq)" >> $OUT/freq.txt
    sleep 5
  done
}
freqlog &
# snap DIR N: counts first, then the raw dumps
snap() {
  u=$(up); c=$(grep -c SetPrepareFlip $R/run.log); k=$(grep -o "task pool: tasks=[0-9]*" $R/run.log | tail -n 1 | cut -d= -f2)
  echo "u$2=$u c$2=$c" >> $1/info
  echo "$k" > $1/tasks$2
  cat /proc/$G/task/*/stat > $1/task$2 2>/dev/null
  grep -H "" /proc/$G/task/*/schedstat > $1/sched$2 2>/dev/null
  grep ctxt_switches /proc/$G/task/*/status > $1/ctxt$2 2>/dev/null
  grep "^cpu" /proc/stat > $1/cpu$2
  cat /proc/vmstat > $1/vmstat$2
  cp $CTL.stats $1/slots$2 2>/dev/null; cp $XCTL.stats $1/xf$2 2>/dev/null
}
# ---- the battle route of x6_battle.sh (phone data set: no patch/DLC -> st020) ----
set_phase() {
  case $1 in
    0) MS="op_01.pam";            SEQ="" ;;
    1) MS="cs-bg_00.pam";         SEQ="0x0008 0x2000 0x2000" ;;
    2) MS="evp038_20.pam";        SEQ="0x0008 0x2000 0x2000" ;;
    3) MS="system_019_ID_HQ.arc"; SEQ="0x0008" ;;
    4) MS="system_020_ID_HQ.arc"; SEQ="0x2000 0x2000 0x0040 0x2000 0x2000 0x2000 0x0008" ;;
    5) MS="m018.arc";             SEQ="0x0008" ;;
    6) MS="rom/em/ar_cmn.arc";    SEQ="0x2000" ;;
    7) MS="rom/em/ar_cmn.arc";    SEQ="0x2000" ;;
    8) MS="sound/voice/v4_h_0";   SEQ="" ;;
  esac
  LASTKEY=""; echo "t=$(( $(date +%s) - T0 )) phase $1 (wait for $MS)"
}
PH=0; set_phase 0; last=0; TB=0; INB=0
while :; do
  now=$(( $(date +%s) - T0 ))
  kill -0 $G 2>/dev/null || { echo "t=$now game exited"; break; }
  [ $now -gt ${TMAX:-2400} ] && { echo "t=$now timeout in phase $PH"; break; }
  if seen "$MS" || { [ $PH = 8 ] && seen "sound/voice/v3_h_0"; }; then
    echo "t=$now milestone $MS"
    [ $PH = 8 ] && { TB=$now; INB=1; break; }
    PH=$((PH + 1)); set_phase $PH; last=$now; [ $PH = 1 ] && last=$((now - GAP + 6))
    continue
  fi
  if [ $PH -ge 1 ] && [ $PH -le 7 ] && [ ! -s $PADF ] && [ $((now - last)) -ge $GAP ]; then
    set -- $SEQ
    if [ $# -gt 0 ]; then KEY=$1; shift; SEQ="$*"; LASTKEY=$KEY; else KEY=$LASTKEY; fi
    [ -n "$KEY" ] && { echo $KEY > $PADF; last=$now; echo "t=$now press $KEY (phase $PH)"; }
  fi
  sleep 1
done
if [ $INB = 1 ]; then
  echo "battle at t=$TB; warm-up ${WARM}s (watch freq.txt for a steady cap)"
  sleep $WARM
  i=0; curmask=""
  for spec in $SEGS; do
    i=$((i + 1))
    mode=${spec%%:*}; rest=${spec#*:}; mask=${rest%%:*}; xf=${rest#*:}; [ "$xf" = "$rest" ] && xf=0
    D=$OUT/$(printf "seg%02d_m%s_c%s_x%s" $i $mode $mask $xf); mkdir -p $D
    echo $mode > $CTL; echo $xf > $XCTL
    [ "$mask" != "$curmask" ] && { taskset -a -p $mask $G > /dev/null 2>&1 || echo "taskset failed: $mask"; curmask=$mask; }
    echo "seg=$i mode=$mode mask=$mask xf=$xf" > $D/info
    sleep 4
    kill -0 $G 2>/dev/null || { echo "game gone before segment $i"; break; }
    snap $D 0
    sleep $SEG
    snap $D 1
    echo "segment $i done: $(cat $D/info | tr '\n' ' ')"
  done
fi
cp $AST $OUT/audio_stats.txt 2>/dev/null
[ -z "$X6_DRYRUN_PID" ] && { kill -INT $G 2>/dev/null; sleep 5; kill -9 $G 2>/dev/null; }
cp $R/run.log $OUT/run.log 2>/dev/null
cat /proc/meminfo > $OUT/meminfo1.txt
echo done
