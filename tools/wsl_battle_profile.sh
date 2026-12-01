#!/bin/bash
# Boots the port into a battle (st018 here, st021 on <build-host>) with closed-loop input, counts flips in battle, optionally profiles.
# Usage (root): wsl_battle_profile.sh TAG [PERF=1] [extra VAR=value ...]
# Input: PAD_SCRIPT (pad_to_battle_st018.txt up to its t=300 entry) for the menus. Then a PAD_FILE driver that
# writes a press only once the previous one was consumed (the file is emptied on admission) and >= 8 s after it:
#   no stage yet (from t=360) -> O / START alternately (the menus before the stage preview);
#   stage loaded  -> O until the battle data loads (ar_cmn.arc);
#   battle loaded -> nothing. B = first battle voice (v3_h_/v4_h_ under sound/voice/).
# Measures flips in [B+20, B+80]; with PERF=1, top -H at B+25 and perf (cpu-clock, 20 s) at B+30.
# B4S_USER / B4S_TOOLS / B4S_OUT: the WSL user, this tools dir and the output dir on another host (<build-host>:
# <builduser>, /mnt/c/Users/user/tools, ~/b4s/runs). B4S_DISC / B4S_FLASH pass through to wsl_run_port.sh.
U=${B4S_USER:-$USER}; H=/home/$U; R=${B4S_RUN:-$H/b4s/run}; PADF=$R/pad.txt
# B4S_RUN / B4S_BUILD: a run dir and build dir of one's own, so several agents can measure on one host at once.
BUILD=${B4S_BUILD:-$H/b4s/build-linux}
TOOLS=${B4S_TOOLS:-/mnt/f/basara_work/ps3/tools}; OUT=${B4S_OUT:-/mnt/f/basara_work/ps3/recomp/runs}
B4S_PASS="B4S_DISC=${B4S_DISC:-} B4S_FLASH=${B4S_FLASH:-} B4S_RUN=$R B4S_BUILD=$BUILD"
TAG=$1; shift
PERF=0; envs=""
for kv in "$@"; do case "$kv" in PERF=1) PERF=1;; *) envs="$envs '$kv'";; esac; done
MENU=$(cat $TOOLS/pad_to_battle_st018.txt | tr ',' '\n' | awk -F: '$1<=300' | paste -sd,)
: > $PADF; chown $U $PADF
su $U -c "$B4S_PASS bash $TOOLS/wsl_run_port.sh 900 PAD_ALWAYS_CHANGE=1 'PAD_SCRIPT=$MENU' PAD_FILE=$PADF PS3_RSX_NULL_NODRAW=1 PS3_VERBOSE=0 $envs" > /dev/null 2>&1 &
# Our process is the one running in our run dir: another agent may run the same binary from its own dir, and the
# first pgrep match then measured (and at the end signalled) that one instead.
T0=$(date +%s); sleep 3; PID=""
for i in $(seq 1 20); do
  for p in $(pgrep -f "^$BUILD/MyGameRecomp"); do [ "$(readlink /proc/$p/cwd)" = "$R" ] && PID=$p; done
  [ -n "$PID" ] && break; sleep 1
done
echo "pid=$PID"; [ -n "$PID" ] || { echo "no game process in $R"; exit 1; }
TS=0; TL=0; TB=0; last=0; n=0; pos=0
# Per-thread CPU ticks (utime+stime, USER_HZ) and names, for CPU ms per frame.
cpusnap() { echo "PROC $(sed 's/^.*) //' /proc/$PID/stat | awk '{print $12+$13}') whole_process(incl._exited_threads)" > $1;
  for t in /proc/$PID/task/*; do echo "${t##*/} $(sed 's/^.*) //' $t/stat 2>/dev/null | awk '{print $12+$13}') $(cat $t/comm 2>/dev/null | tr ' ' _)"; done >> $1; }
cpureport() { awk -v F=$3 -v HZ=$(getconf CLK_TCK) 'NR==FNR{a[$1]=$2; next} {d=$2-a[$1]; if (d>0) print sprintf("%8.2f ms/frame  %s %s", d*1000/HZ/F, $1, $3)}' $1 $2 | sort -rn | head -12; }
mark() { tail -c +$((pos+1)) $R/run.log | grep -q -E "$1"; }
while :; do
  now=$(( $(date +%s) - T0 ))
  [ $now -gt 880 ] && { echo "timeout: stage=$TS load=$TL battle=$TB"; break; }
  # Any battle stage (st0NN; st5NN are title/menu backgrounds): the same input reaches st018 on this PC and st021
  # on <build-host>, the briefing's map choice landing on a different stage at a different speed.
  [ $TS = 0 ] && grep -q -E "/st/st0[0-9][0-9]/st0[0-9][0-9]\.arc" $R/run.log && { TS=$now; echo "t=$now stage preview loaded: $(grep -o -E 'st0[0-9][0-9]\.arc' $R/run.log | head -1)"; }
  [ $TL = 0 ] && [ $TS != 0 ] && grep -q "ar_cmn.arc" $R/run.log && { TL=$now; echo "t=$now battle data loading"; }
  [ $TL != 0 ] && grep -q -E "sound/voice/v[34]_h_0" $R/run.log && { TB=$now; echo "t=$now battle voices: battle started"; break; }
  if [ $TL = 0 ] && [ $now -ge 360 ] && [ ! -s $PADF ] && [ $((now-last)) -ge 8 ]; then
    if [ $TS = 0 ]; then m=$([ $((n%2)) = 0 ] && echo 0x2000 || echo 0x0008); else m=0x2000; fi
    echo $m > $PADF; last=$now; n=$((n+1)); echo "t=$now press $m"
  fi
  sleep 1
done
if [ $TB != 0 ]; then
  # B4S_HOOK=<script>: diagnostics at B+15, run as `bash <script> PID OUT TAG` (it perturbs the window after it).
  [ -n "${B4S_HOOK:-}" ] && { sleep 15; bash "$B4S_HOOK" $PID $OUT $TAG; sleep 5; } || sleep 20
  c0=$(grep -c "SetPrepareFlip" $R/run.log); cpusnap /tmp/cpu0_$TAG
  if [ $PERF = 1 ]; then
    sleep 5; top -H -b -n 1 -p $PID | head -26 > $OUT/prof_$TAG.top; sleep 5
    P=$(ls /usr/lib/linux-tools/*/perf | head -1)
    $P record -e cpu-clock -F 499 -g -p $PID -o $R/perf_$TAG.data -- sleep 20 > /dev/null 2>&1
    sleep 30
  else
    sleep 60
  fi
  c1=$(grep -c "SetPrepareFlip" $R/run.log); cpusnap /tmp/cpu1_$TAG
  cpureport /tmp/cpu0_$TAG /tmp/cpu1_$TAG $((c1-c0)) | tee $OUT/prof_$TAG.cpu
  echo "TAG=$TAG stage=$TS load=$TL battle=$TB flips[B+20..B+80]=$((c1-c0)) fps=$(awk -v a=$c0 -v b=$c1 'BEGIN{printf "%.2f", (b-a)/60}')" | tee $OUT/prof_$TAG.txt
fi
kill -TERM $PID 2>/dev/null; sleep 5; kill -9 $PID 2>/dev/null   # background jobs ignore SIGINT (they kept measure.lock)
cp $R/run.log $OUT/prof_$TAG.log
if [ $PERF = 1 ] && [ -f $R/perf_$TAG.data ]; then
  P=$(ls /usr/lib/linux-tools/*/perf | head -1)
  $P report -i $R/perf_$TAG.data --no-children -g none --comm MyGameRecomp --sort sym --stdio 2>/dev/null | grep "%" | grep -v "^#" | head -60 > $OUT/prof_$TAG.perf
  { echo "--- by dso"; $P report -i $R/perf_$TAG.data --no-children -g none --comm MyGameRecomp --sort dso --stdio 2>/dev/null | grep "%" | grep -v "^#" | head -8
    echo "--- by thread"; $P report -i $R/perf_$TAG.data --no-children -g none --comm MyGameRecomp --sort pid --stdio 2>/dev/null | grep "%" | grep -v "^#" | head -14
    echo "--- kernel"; $P report -i $R/perf_$TAG.data --no-children -g none --comm MyGameRecomp --sort sym --stdio 2>/dev/null | grep "\[k\]" | head -15; } > $OUT/prof_$TAG.tid
fi
