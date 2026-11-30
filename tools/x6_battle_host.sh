#!/bin/bash
# Host side of the X6 battle measurement (Git Bash): wait for the phone to cool, start x6_battle.sh detached on the
# phone, follow its progress, pull the results to F:/basara_work/ps3/recomp/runs/x6_battle_TAG and report.
# Usage: x6_battle_host.sh SERIAL TAG [COOL_MAX_MIN]
A=/f/android-sdk/platform-tools/adb.exe; S=$1; TAG=$2; CMAX=${3:-40}
P=/data/local/tmp/b4s/ps3; OUT=/f/basara_work/ps3/recomp/runs/x6_battle_$TAG
sh_() { MSYS_NO_PATHCONV=1 $A -s $S shell "$1" 2>/dev/null | tr -d '\r'; }
for i in $(seq 1 $((CMAX * 2))); do
  set -- $(sh_ 'echo $(cat /sys/devices/system/cpu/cpu4/cpufreq/scaling_max_freq) $(cat /sys/class/thermal/thermal_zone27/temp) $(cat /sys/class/thermal/thermal_zone67/temp)')
  [ $((i % 4)) = 1 ] && echo "$(date +%H:%M) cooling: cpu4 max=$1 cpu1_4=$2 cpu_therm=$3"
  [ -n "$1" ] && [ "$1" -ge 2300000 ] && [ "$2" -lt 45000 ] && { echo "$(date +%H:%M) cool: cpu4 max=$1 cpu1_4=$2"; break; }
  sleep 30
done
echo "$(date +%H:%M) foreground: $(sh_ 'dumpsys window | grep -m1 mCurrentFocus' | sed 's/.*u0 //')  free: $(sh_ 'df -h /data | tail -1' | awk '{print $4}')"
# PHONE_ENV="VAR=value ...": extra environment for the game (e.g. SPU_FLOAT_RZ=1); x6_battle.sh keeps it.
sh_ "cd $P/run && ${PHONE_ENV:+env $PHONE_ENV} setsid nohup sh $P/x6_battle.sh $TAG > $P/run/x6_battle_$TAG.out 2>&1 < /dev/null &"
sleep 5; echo "$(date +%H:%M) started: $(sh_ "head -1 $P/run/x6_battle_$TAG.out")"
seen=0
for i in $(seq 1 120); do
  sleep 30
  o=$(sh_ "cat $P/run/x6_battle_$TAG.out")
  n=$(echo "$o" | grep -c -E "phase|milestone|exited|timeout|abort|battle=|done")
  [ $n -gt $seen ] && { echo "$o" | grep -E "phase|milestone|exited|timeout|abort|battle=|done" | tail -n $((n - seen)) | sed "s/^/$(date +%H:%M) /"; seen=$n; }
  echo "$o" | grep -q "^done" && break
done
mkdir -p $OUT
MSYS_NO_PATHCONV=1 $A -s $S pull $P/run/battle_$TAG/. "$(cygpath -w $OUT)" > /dev/null 2>&1
MSYS_NO_PATHCONV=1 $A -s $S pull $P/run/x6_battle_$TAG.out "$(cygpath -w $OUT)" > /dev/null 2>&1
ls $OUT
[ -f $OUT/result.txt ] && python -I /f/basara_work/ps3/tools/x6_battle_report.py $OUT
cat $OUT/thermal.txt 2>/dev/null | tail -6
