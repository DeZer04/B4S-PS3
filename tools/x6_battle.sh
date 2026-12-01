#!/system/bin/sh
# Boots the PS3 port on the phone, drives it into the st018 battle with closed-loop input, and measures the battle.
# Run detached from adb: setsid nohup sh /data/local/tmp/b4s/ps3/x6_battle.sh TAG > .../x6_battle_TAG.out 2>&1 &
# Input: a PAD_FILE driver. Each phase sends its presses in order, one only after the previous was consumed (the
# runtime empties the file on admission) and >= GAP s after it, then repeats its last key until the phase's
# milestone file opens -- screen timings differ from the PC, file loads do not. Phases follow the PC run:
#   op_01.pam -> START; -> O O until cs-bg_00.pam; -> START O O until evp038_20.pam; -> START until system_019;
#   -> O O DOWN O O O START until system_020; -> START until m018.arc; -> O until st018.arc; -> O until ar_cmn.arc.
# Battle starts at the first battle voice (sound/voice/v[34]_h_0). Measured window: from the 4th to the 16th 5-s
# flips sample after B (B+20 .. ~B+90: the snapshots inside it add time), fps over its measured length.
P=/data/local/tmp/b4s/ps3; R=$P/run; TAG=${1:-x6}; GAP=${GAP:-10}; OUT=$R/battle_$TAG
mkdir -p $OUT; PADF=$R/pad.txt; : > $PADF
export PS3_VFS_ROOT=/sdcard/PS3/games/BLJM61248 PS3_DEV_FLASH=$P/dev_flash PS3_HDD0_ROOT=$R/hdd0 PS3_HDD1_ROOT=$R/hdd1
export PS3_TITLE=BLJM61248 PAD_ALWAYS_CHANGE=1 PAD_FILE=$PADF PS3_RSX_NULL_NODRAW=1 PS3_VERBOSE=0 PS3RECOMP_SPU_TASK_POOL=1
# GCM_PARK_GRACE_MS: the FIFO walker's jump-park grace. At the default 50 ms the slower phone resynced to PUT
# mid-battle and dropped the flip and labels in between (the RSX FIFO wedge of the first two runs).
export GCM_PARK_GRACE_MS=${GCM_PARK_GRACE_MS:-5000}
cd $R
$P/MyGameRecomp $P/EBOOT.elf > $R/run.log 2>&1 &
G=$!; T0=$(date +%s); echo "pid=$G t0=$T0"
seen() { grep -q -F "$1" $R/run.log; }
thermal() { echo "$1 t=$(( $(date +%s) - T0 )) cpu0=$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq) cpu4=$(cat /sys/devices/system/cpu/cpu4/cpufreq/scaling_cur_freq)/$(cat /sys/devices/system/cpu/cpu4/cpufreq/scaling_max_freq) cpu7=$(cat /sys/devices/system/cpu/cpu7/cpufreq/scaling_cur_freq)/$(cat /sys/devices/system/cpu/cpu7/cpufreq/scaling_max_freq) z_cpu1_4=$(cat /sys/class/thermal/thermal_zone27/temp) z_cpu1_7=$(cat /sys/class/thermal/thermal_zone30/temp) z_cpuss0=$(cat /sys/class/thermal/thermal_zone21/temp) cpu_therm=$(cat /sys/class/thermal/thermal_zone67/temp)" >> $OUT/thermal.txt; }
# utime stime: fields 14/15 of stat, i.e. 12/13 after "pid (comm) " (a thread name may contain spaces). One cat and
# an in-shell loop: the old per-thread sed/cut took 6-8 s on the phone, inside the window (review R19).
cpusnap() { { echo "PROC $(sed 's/^.*) //' /proc/$G/stat | cut -d' ' -f12,13)"
  cat /proc/$G/task/*/stat 2>/dev/null | while read -r line; do tid=${line%% *}; set -- ${line##*) }; echo "$tid ${12} ${13}"; done; } > $1; }
# phase: milestone file, then the presses (hex masks) to send while waiting for it
set_phase() {
  case $1 in
    0) MS="op_01.pam";            SEQ="" ;;
    1) MS="cs-bg_00.pam";         SEQ="0x0008 0x2000 0x2000" ;;
    2) MS="evp038_20.pam";        SEQ="0x0008 0x2000 0x2000" ;;
    3) MS="system_019_ID_HQ.arc"; SEQ="0x0008" ;;
    4) MS="system_020_ID_HQ.arc"; SEQ="0x2000 0x2000 0x0040 0x2000 0x2000 0x2000 0x0008" ;;
    5) MS="m018.arc";             SEQ="0x0008" ;;
    # Without the patch/DLC (the phone) the route picks another stage (st020, not st018): wait for the battle
    # data itself, whatever the stage.
    6) MS="rom/em/ar_cmn.arc";    SEQ="0x2000" ;;
    7) MS="rom/em/ar_cmn.arc";    SEQ="0x2000" ;;
    8) MS="sound/voice/v4_h_0";   SEQ="" ;;
  esac
  LASTKEY=""; echo "t=$(( $(date +%s) - T0 )) phase $1 (wait for $MS)"
}
PH=0; set_phase 0; last=0; TB=0; thermal boot
while :; do
  now=$(( $(date +%s) - T0 ))
  kill -0 $G 2>/dev/null || { echo "t=$now game exited"; break; }
  [ $now -gt ${TMAX:-2400} ] && { echo "t=$now timeout in phase $PH"; break; }
  set -- $(df -k /data | tail -1); [ "$4" -lt 250000 ] && { echo "t=$now free space $4 KB < 250 MB: abort"; break; }
  if seen "$MS" || { [ $PH = 8 ] && seen "sound/voice/v3_h_0"; }; then
    echo "t=$now milestone $MS"
    [ $PH = 8 ] && { TB=$now; break; }
    PH=$((PH + 1)); set_phase $PH; last=$now; [ $PH = 1 ] && last=$((now - GAP + 6))
    continue
  fi
  if [ $PH -ge 1 ] && [ $PH -le 7 ] && [ ! -s $PADF ] && [ $((now - last)) -ge $GAP ]; then
    set -- $SEQ
    if [ $# -gt 0 ]; then KEY=$1; shift; SEQ="$*"; LASTKEY=$KEY; else KEY=$LASTKEY; fi
    [ -n "$KEY" ] && { echo $KEY > $PADF; last=$now; echo "t=$now press $KEY (phase $PH)"; }
  fi
  [ $((now % 60)) = 0 ] && thermal run
  sleep 1
done
if [ $TB != 0 ]; then
  thermal battle_start
  # Flips every 5 s from the battle start: the fps survives a stall inside the window (an RSX FIFO wedge
  # ended both earlier phone runs a minute into the battle). CPU snapshots at B+20 and B+80.
  for i in $(seq 1 16); do
    sleep 5; echo "$(( $(date +%s) - T0 )) $(grep -c SetPrepareFlip $R/run.log)" >> $OUT/flips.txt
    case $i in
      4) c0=$(grep -c SetPrepareFlip $R/run.log); u0=$(cut -d' ' -f1 /proc/uptime); cpusnap $OUT/cpu0.txt; thermal window_start; date +%s > $OUT/w0 ;;
      10) thermal window_mid; grep -c SetPrepareFlip $R/run.log > $OUT/cmid ;;
    esac
  done
  c1=$(grep -c SetPrepareFlip $R/run.log); u1=$(cut -d' ' -f1 /proc/uptime); cpusnap $OUT/cpu1.txt; thermal window_end; date +%s > $OUT/w1
  top -H -b -n 1 -m 25 -p $G > $OUT/top.txt 2>&1   # after the window: it costs seconds on the phone
  # fps from the flips between the two counts and the uptime (10 ms) between them. The window is not 60 s:
  # cpusnap and thermal take 6-8 s on the phone (REVIEW R1; the 2026-11-30 runs reported 16.2/16.9 for 13.9/14.9).
  cs=$(( ${u1%.*}${u1#*.} - ${u0%.*}${u0#*.} ))
  echo "battle=$TB flips=$((c1 - c0)) window=$(printf %d.%02d $((cs / 100)) $((cs % 100)))s fps=$(( (c1 - c0) * 10000 / cs ))e-2 (from u0=$u0 u1=$u1)" | tee $OUT/result.txt
fi
kill -INT $G 2>/dev/null; sleep 5; kill -9 $G 2>/dev/null
cp $R/run.log $OUT/run.log
echo done
