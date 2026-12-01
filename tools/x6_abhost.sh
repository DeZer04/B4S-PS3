#!/bin/bash
# Host side of the X6 measurement session (Git Bash on the PC), review R28. Never touches another device:
# every adb call carries -s SERIAL, and the script stops unless that device is attached and in state "device".
#
#   x6_abhost.sh SERIAL check                         phone state: apps closed, MemAvailable, swap, free space,
#                                                     battery, cpu4 clock, cgroup of the shell (prints, no change)
#   x6_abhost.sh SERIAL push                          binary + x6_abrun.sh + the two arm64 unit tests, md5 checked
#   x6_abhost.sh SERIAL tests                         step 0: t_slots and t_xf on the phone (seconds, no root)
#   x6_abhost.sh SERIAL run TAG SEG_S "SEGS" [WARM_S] wait for cool, run x6_abrun.sh, follow, pull, report
#   x6_abhost.sh SERIAL clean                         remove the binary, the tests, the scripts and the run dir
#
# run: PHONE_ENV="X6_BIN=... PS3RECOMP_SPU_TASK_CPUS=4-7 SLOT_MASK=f0" is passed to x6_abrun.sh. Before starting
# it waits (at most COOL_MAX_MIN, default 30) until cpu4 scaling_max_freq >= 2.3 GHz, the CPU zone < 45 C and the
# battery < 40 C, and refuses to start if the phone does not cool, if MemAvailable < 2 GB, or if the B4S / ARMSX3
# apps run. It saves dumpsys thermalservice and battery before and after, and logcat (main, system) since the
# start; results land in F:/basara_work/eng_runs/x6_ab_TAG. Safety aborts during the run are x6_abrun.sh's
# (MemAvailable < 500 MB, battery > 45 C).
A=${ADB:-/f/android-sdk/platform-tools/adb.exe}; S=$1; CMD=$2; shift 2
P=/data/local/tmp/b4s/ps3; R=$P/run; HOST_BIN=${HOST_BIN:-F:/basara_work/eng_x6/MyGameRecomp.x6.stripped}
HOST_TESTS=${HOST_TESTS:-F:/basara_work/eng_x6}; TOOLS=$(cd "$(dirname "$0")" && pwd)
BIN_MD5=${BIN_MD5:-c18ce96d51f15be271aa9b97d0ccb5bc}
[ -n "$S" ] || { echo "usage: x6_abhost.sh SERIAL check|push|tests|run|clean ..."; exit 2; }
sh_() { MSYS_NO_PATHCONV=1 $A -s $S shell "$1" 2>/dev/null | tr -d '\r'; }
st=$(MSYS_NO_PATHCONV=1 $A -s $S get-state 2>/dev/null | tr -d '\r')
[ "$st" = device ] || { echo "device $S not attached (state '$st'): stop"; exit 1; }

apps() {   # the B4S / ARMSX3 apps by process name, and a port binary left over from an earlier run; empty when none
  sh_ 'for p in io.github.dezer04.b4sps3 com.armsx3.play; do x=$(pidof $p); [ -n "$x" ] && echo "$p:$x"; done; ps -A -o NAME | grep -i -E "b4s|basara|armsx" | grep -v grep; x=$(pgrep -f "MyGameRecom[p]"); [ -n "$x" ] && echo "MyGameRecomp:$x"'
}
state() {
  sh_ 'echo "memavail_kb=$(grep MemAvailable /proc/meminfo | tr -s " " | cut -d" " -f2) swap_used_kb=$(( $(grep SwapTotal /proc/meminfo | tr -s " " | cut -d" " -f2) - $(grep SwapFree /proc/meminfo | tr -s " " | cut -d" " -f2) )) data_free_kb=$(df -k /data | tail -n 1 | tr -s " " | cut -d" " -f4) bat=$(cat /sys/class/power_supply/battery/temp) bat_status=$(cat /sys/class/power_supply/battery/status) cap=$(cat /sys/class/power_supply/battery/capacity) cpu4max=$(cat /sys/devices/system/cpu/cpu4/cpufreq/scaling_max_freq) tz27=$(cat /sys/class/thermal/thermal_zone27/temp) tz67=$(cat /sys/class/thermal/thermal_zone67/temp)"'
}
val() { echo "$1" | tr ' ' '\n' | grep "^$2=" | cut -d= -f2; }

case "$CMD" in
check)
  echo "apps running: $(apps | tr '\n' ' ')"
  echo "state: $(state)"
  echo "shell cgroup: $(sh_ 'cat /proc/self/cgroup | tr "\n" " "; grep Cpus_allowed_list /proc/self/status')"
  echo "foreground: $(sh_ 'dumpsys window | grep -m1 mCurrentFocus' | sed 's/.*u0 //')"
  ;;
push)
  MSYS_NO_PATHCONV=1 $A -s $S push "$HOST_BIN" $P/MyGameRecomp.x6 > /dev/null || exit 1
  MSYS_NO_PATHCONV=1 $A -s $S push "$TOOLS/x6_abrun.sh" $P/x6_abrun.sh > /dev/null || exit 1
  MSYS_NO_PATHCONV=1 $A -s $S push "$HOST_TESTS/t_slots" "$HOST_TESTS/t_xf" $P/ > /dev/null || exit 1
  sh_ "chmod 755 $P/MyGameRecomp.x6 $P/t_slots $P/t_xf; md5sum $P/MyGameRecomp.x6 $P/t_slots $P/t_xf"
  [ "$(sh_ "md5sum $P/MyGameRecomp.x6" | cut -d' ' -f1)" = "$BIN_MD5" ] && echo "binary md5 ok" || { echo "binary md5 MISMATCH"; exit 1; }
  ;;
tests)
  for t in t_slots t_xf; do echo "== $t"; sh_ "cd $P && timeout 600 ./$t; echo exit=\$?"; done
  ;;
run)
  TAG=$1; SEG=$2; SEGS=$3; WARM=${4:-300}; OUT=/f/basara_work/eng_runs/x6_ab_$TAG; mkdir -p $OUT
  a=$(apps); [ -z "$a" ] || { echo "abort: app running: $a"; exit 1; }
  for i in $(seq 1 $(( ${COOL_MAX_MIN:-30} * 2 ))); do
    s=$(state); m=$(val "$s" cpu4max); z=$(val "$s" tz27); b=$(val "$s" bat)
    [ $((i % 4)) = 1 ] && echo "$(date +%H:%M) cooling: $s"
    if [ -n "$m" ] && [ "$m" -ge 2300000 ] && [ "${z:-99999}" -lt 45000 ] && [ "${b:-999}" -lt 400 ]; then cool=1; break; fi
    cool=0; sleep 30
  done
  echo "$(date +%H:%M) start state: $s" | tee $OUT/host_state0.txt
  [ "$cool" = 1 ] || { echo "abort: the phone did not cool within ${COOL_MAX_MIN:-30} min"; exit 1; }
  [ "$(val "$s" memavail_kb)" -ge 2000000 ] || { echo "abort: MemAvailable $(val "$s" memavail_kb) kB < 2 GB"; exit 1; }
  sh_ "dumpsys thermalservice" > $OUT/thermal_before.txt; sh_ "dumpsys battery" > $OUT/battery_before.txt
  T0=$(sh_ "date +'%m-%d %H:%M:%S.000'")
  sh_ "cd $R && ${PHONE_ENV:+env $PHONE_ENV} setsid nohup sh $P/x6_abrun.sh $TAG $SEG '$SEGS' $WARM > $R/x6_ab_$TAG.out 2>&1 < /dev/null &"
  sleep 5; echo "$(date +%H:%M) started: $(sh_ "head -n 1 $R/x6_ab_$TAG.out")"
  seen=0; lim=$(( ${RUN_MAX_MIN:-90} * 2 ))
  for i in $(seq 1 $lim); do
    sleep 30
    o=$(sh_ "cat $R/x6_ab_$TAG.out")
    n=$(echo "$o" | grep -c -E "phase|milestone|exited|timeout|abort|battle at|segment|game gone|done")
    [ $n -gt $seen ] && { echo "$o" | grep -E "phase|milestone|exited|timeout|abort|battle at|segment|game gone|done" | tail -n $((n - seen)) | sed "s/^/$(date +%H:%M) /"; seen=$n; }
    echo "$o" | grep -q "^done" && break
  done
  echo "$o" | grep -q "^done" || echo "$(date +%H:%M) no 'done' after ${RUN_MAX_MIN:-90} min: pulling what is there"
  sh_ "dumpsys thermalservice" > $OUT/thermal_after.txt; sh_ "dumpsys battery" > $OUT/battery_after.txt
  sh_ "logcat -d -b main,system -T '$T0'" > $OUT/logcat.txt
  state > $OUT/host_state1.txt
  MSYS_NO_PATHCONV=1 $A -s $S pull $R/ab_$TAG/. "$(cygpath -w $OUT)" > /dev/null 2>&1
  MSYS_NO_PATHCONV=1 $A -s $S pull $R/x6_ab_$TAG.out "$(cygpath -w $OUT)" > /dev/null 2>&1
  grep -c -i -E "lowmemorykiller|lmkd.*kill|thermal.*(shutdown|throttl)" $OUT/logcat.txt | sed 's/^/logcat lmk\/thermal lines: /'
  python -I "$TOOLS/x6_abreport.py" "$(cygpath -w $OUT)" | tee $OUT/report.txt
  ;;
clean)
  sh_ "rm -f $P/MyGameRecomp.x6 $P/t_slots $P/t_xf $P/x6_abrun.sh; rm -rf $R/ab_* $R/x6_ab_*.out $R/slots.ctl* $R/xfloat.ctl* $R/audio_stats.txt $R/pad.txt $R/run.log"
  sh_ "ls $P $R; df -h /data | tail -n 1"
  ;;
*) echo "unknown command $CMD"; exit 2 ;;
esac
