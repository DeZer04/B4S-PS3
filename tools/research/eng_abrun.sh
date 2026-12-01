#!/bin/bash
# In-run A/B: boot once into battle, then measure alternating segments with the SPU task scheduler switched
# at runtime (PS3RECOMP_SPU_TASK_SLOTS_CTL) and, optionally, the process confined to fewer vCPUs.
#   eng_abrun.sh TAG BINARY SEG_SECONDS "MODE:CPUS[:XF] MODE:CPUS[:XF] ..." [VAR=value ...]
#   MODE: what goes into the control file (0 = the task pool, N = N run slots)
#   CPUS: "all" or a taskset list such as 0,2,4,6 (applied to every thread with taskset -a -p), or
#         MAIN/OTHER such as 0/2,4: the main PPU thread alone on MAIN, every other thread on OTHER
#   XF:   optional, 0/1 into the SPU xfloat control file (research/spu-xfloat builds)
# Each segment: switch, settle 4 s, snapshot, SEG_SECONDS, snapshot. Output /mnt/f/basara_work/eng_runs/TAG/segNN_*/
# with the same files eng_report.py reads, plus tasks.txt (the pool's task counter at both ends).
# PERF_SEG=<n> (env of this script) samples segment n with perf (user-space cpu-clock, all threads).
# Other hosts: ENG_HOME (default ~/eng), ENG_OUT, ENG_DISC, ENG_FLASH, ENG_EBOOT. WARMUP: seconds after the battle
# start before the first segment (default 56 + 4 s settle = B+60). Per segment also: slots0/1.txt and xf0/1.txt
# (the scheduler's and the shadow counters at both ends), window.txt (uptime); audio_stats.txt (PS3_AUDIO_STATS).
TAG=$1; BIN=$2; SEG=$3; SEGS=$4; shift 4
E=${ENG_HOME:-$HOME/eng}; R=$E/run; PADF=$R/pad.txt; CTL=$R/slots.ctl; XCTL=$R/xfloat.ctl; OUT=${ENG_OUT:-/mnt/f/basara_work/eng_runs}/$TAG
TOOLS=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p $OUT
MENU=$(cat $TOOLS/pad_to_battle_st018.txt | tr ',' '\n' | awk -F: '$1<=300' | paste -sd,)
: > $PADF; echo 0 > $CTL; echo 0 > $XCTL; AST=$R/audio_stats.txt; : > $AST
export PS3_VFS_ROOT=${ENG_DISC:-/mnt/f/basara_work/ps3/disc/BLJM61248} PS3_DEV_FLASH=${ENG_FLASH:-/mnt/f/basara_work/ps3/rpcs3/dev_flash}
export PS3_HDD0_ROOT=$R/hdd0 PS3_HDD1_ROOT=$R/hdd1 PS3_TITLE=BLJM61248
# GCM_PARK_GRACE_MS: the FIFO walker resyncs to put after this long on a self-JUMP park. The 50 ms default
# wedges a starved host (review R21: the rn_ab1 2-thread stall); 5000 as on the X6.
export GCM_PARK_GRACE_MS=${GCM_PARK_GRACE_MS:-5000}
export PAD_ALWAYS_CHANGE=1 PAD_SCRIPT="$MENU" PAD_FILE=$PADF PS3_RSX_NULL_NODRAW=1 PS3_VERBOSE=0 PS3RECOMP_SPU_TASK_POOL=1
export PS3RECOMP_SPU_TASK_SLOTS_CTL=$CTL PS3RECOMP_SPU_XFLOAT_CTL=$XCTL PS3_AUDIO_STATS=$AST
for kv in "$@"; do export "$kv"; done
cd $R; ulimit -c 0
timeout -k 10 -s TERM 1800 $BIN ${ENG_EBOOT:-$HOME/b4s/eboot/EBOOT.elf} > $R/run.log 2>&1 &
sleep 2; PID=$(pgrep -f "^$BIN " | head -1)
echo "pid=$PID bin=$BIN seg=$SEG segs=$SEGS env=$*" | tee $OUT/info.txt
md5sum $BIN | cut -c1-32 >> $OUT/info.txt
# /proc/*/stat is parsed after the last ')': thread names with spaces ("ppu main") shift every field of a plain awk
# split (review R34). STATFMT 2 marks snapshots taken this way.
snap() { { echo "UPTIME $(cut -d' ' -f1 /proc/uptime)"; echo "STATFMT 2"; echo "PROC $(sed 's/^.*) //' /proc/$PID/stat | awk '{print $12, $13, $8, $10}')";
  for t in /proc/$PID/task/*; do
    s=$(sed 's/^.*) //' $t/stat 2>/dev/null | awk '{print $12, $13, $8, $10, $37}'); [ -n "$s" ] || continue
    c=$(awk '/^voluntary_ctxt_switches/{v=$2} /^nonvoluntary_ctxt_switches/{n=$2} END{print v, n}' $t/status 2>/dev/null)
    q=$(awk '{print $1, $2}' $t/schedstat 2>/dev/null)
    echo "${t##*/} $s $c $q $(cat $t/comm 2>/dev/null | tr ' ' _)"; done; } > $1; }
tasks_now() { grep -o "task pool: tasks=[0-9]*" $R/run.log | tail -1 | cut -d= -f2; }
T0=$(date +%s); TS=0; TL=0; TB=0; last=0; n=0
while :; do
  now=$(( $(date +%s) - T0 ))
  kill -0 $PID 2>/dev/null || { echo "t=$now process gone" | tee -a $OUT/info.txt; break; }
  [ $now -gt 880 ] && { echo "timeout: stage=$TS load=$TL battle=$TB" | tee -a $OUT/info.txt; break; }
  [ $TS = 0 ] && grep -q -E "/st/st0[0-9][0-9]/st0[0-9][0-9]\.arc" $R/run.log && { TS=$now; echo "t=$now stage $(grep -o -E 'st0[0-9][0-9]\.arc' $R/run.log | head -1)" | tee -a $OUT/info.txt; }
  [ $TL = 0 ] && [ $TS != 0 ] && grep -q "ar_cmn.arc" $R/run.log && { TL=$now; echo "t=$now battle data"; }
  [ $TL != 0 ] && grep -q -E "sound/voice/v[34]_h_0" $R/run.log && { TB=$now; echo "t=$now battle started" | tee -a $OUT/info.txt; break; }
  if [ $TL = 0 ] && [ $now -ge 360 ] && [ ! -s $PADF ] && [ $((now-last)) -ge 8 ]; then
    if [ $TS = 0 ]; then m=$([ $((n%2)) = 0 ] && echo 0x2000 || echo 0x0008); else m=0x2000; fi
    echo $m > $PADF; last=$now; n=$((n+1))
  fi
  sleep 1
done
if [ $TB != 0 ]; then
  sleep ${WARMUP:-56}   # REVIEW R12: segments start at >= B+60 (4 s settle follows)
  i=0; curcpus=all
  for spec in $SEGS; do
    i=$((i+1)); IFS=: read -r mode cpus xf <<< "$spec"; xf=${xf:-0}
    D=$OUT/$(printf "seg%02d_m%s_c%s_x%s" $i $mode $(echo $cpus | tr ',/' '-_') $xf); mkdir -p $D
    echo $mode > $CTL; echo $xf > $XCTL
    if [ "$cpus" != "$curcpus" ]; then
      if [ "$cpus" = all ]; then taskset -a -p -c 0-$(( $(nproc) - 1 )) $PID > /dev/null
      elif [ "${cpus#*/}" != "$cpus" ]; then   # MAINSET/OTHERSET, e.g. 0/2,4: the main PPU thread alone on 0
        taskset -a -p -c ${cpus#*/} $PID > /dev/null; taskset -p -c ${cpus%%/*} $PID > /dev/null
      else taskset -a -p -c $cpus $PID > /dev/null; fi
      curcpus=$cpus
    fi
    sleep 4
    kill -0 $PID 2>/dev/null || { echo "process gone before seg $i" | tee -a $OUT/info.txt; break; }
    r0=$(grep -c "FIFO resync" $R/run.log); c0=$(grep -c "SetPrepareFlip" $R/run.log); u0=$(cut -d" " -f1 /proc/uptime); k0=$(tasks_now); snap $D/cpu0.txt; cp $CTL.stats $D/slots0.txt 2>/dev/null; cp $XCTL.stats $D/xf0.txt 2>/dev/null
    if [ "${PERF_SEG:-0}" = "$i" ]; then   # PERF_SEG=<n>: sample segment n (user space, all threads)
      perf record -e cpu-clock -F 999 -p $PID -o $R/perf_seg.data -- sleep $SEG > /dev/null 2>&1
    else sleep $SEG; fi
    r1=$(grep -c "FIFO resync" $R/run.log); c1=$(grep -c "SetPrepareFlip" $R/run.log); u1=$(cut -d" " -f1 /proc/uptime); k1=$(tasks_now); snap $D/cpu1.txt; cp $CTL.stats $D/slots1.txt 2>/dev/null; cp $XCTL.stats $D/xf1.txt 2>/dev/null; echo "$u0 $u1" > $D/window.txt; cp $AST $D/../audio_stats.txt 2>/dev/null
    grep "pid=" $OUT/info.txt > $D/info.txt
    echo "$k0 $k1" > $D/tasks.txt
    # review R21: a FIFO resync (the jump-park wedge) or no flips makes the segment invalid
    if [ $((r1 - r0)) -gt 0 ] || [ $((c1 - c0)) -eq 0 ]; then echo "resyncs=$((r1 - r0)) flips=$((c1 - c0))" > $D/INVALID; fi
    echo "TAG=$TAG seg=$i mode=$mode cpus=$cpus xf=$xf flips=$((c1-c0)) window=$(awk -v a=$u0 -v b=$u1 'BEGIN{printf "%.2f", b-a}')s fps=$(awk -v a=$c0 -v b=$c1 -v x=$u0 -v y=$u1 'BEGIN{printf "%.2f", (b-a)/(y-x)}') tasks/frame=$(awk -v a=$k0 -v b=$k1 -v f=$((c1-c0)) 'BEGIN{ if (f>0) printf "%.1f", (b-a)/f}')" | tee $D/result.txt | tee -a $OUT/segments.txt
  done
fi
kill -TERM $PID 2>/dev/null; sleep 4; kill -9 $PID 2>/dev/null   # background jobs ignore SIGINT
grep -E "SPU task slots|task pool:|ERROR|FATAL|signal|stall" $R/run.log | tail -40 > $OUT/log_tail.txt
gzip -c $R/run.log > $OUT/run.log.gz
if [ -f $R/perf_seg.data ]; then
  perf report -i $R/perf_seg.data --no-children --sort comm,sym --stdio 2>/dev/null | grep "%" | grep -v "^#" | head -200 > $OUT/perf_comm_sym.txt
  perf report -i $R/perf_seg.data --no-children --sort tid,sym --stdio 2>/dev/null | grep "%" | grep -v "^#" | head -400 > $OUT/perf_tid_sym.txt
  perf report -i $R/perf_seg.data --no-children --sort tid --stdio 2>/dev/null | grep "%" | grep -v "^#" | head -60 > $OUT/perf_tid.txt
  rm -f $R/perf_seg.data
fi
for D in $OUT/seg*/; do [ -f $D/cpu1.txt ] && python3 $TOOLS/research/eng_report.py $D > $D/report.txt 2>&1; done
cat $OUT/segments.txt
