#!/system/bin/sh
# In-run A/B on the Poco X6 (review R19/R24). A mksh port of tools/research/eng_abrun.sh plus the battle route of
# tools/x6_battle.sh. It needs a build of research/x6-build (slots CTL, xfloat CTL, PS3_AUDIO_STATS, thread names).
#
#   setsid nohup sh /data/local/tmp/b4s/ps3/x6_abrun.sh TAG SEG_S "MODE:MASK:XF[:SLOTMASK] ..." [WARMUP_S] > .../x6_ab_TAG.out 2>&1 &
#   MODE: slots (0 = the task pool, N = N run slots)    MASK: hex CPU mask for every game thread (ff = all,
#   7f = cpu0-6: one A78 left for the renderer)    XF: 0/1 approximate audio floats
#   SLOTMASK: optional hex mask re-applied to the slot workers after MASK (e.g. f0 = the A78s, 70 = cpu4-6);
#   new workers pin themselves when PS3RECOMP_SPU_TASK_CPUS (a list, e.g. 4-6) is in this script's environment.
#   e.g. "0:ff:0 6:ff:0 6:ff:0 0:ff:0 4:ff:0:f0 6:ff:0 6:ff:0 4:ff:0:f0 6:ff:1 6:ff:0 6:ff:0 6:ff:1 0:7f:0 6:7f:0 6:7f:0 0:7f:0"
#
# Snapshots are a few cat/grep calls (counts first, then the dumps). Per segment directory: info (mode, mask,
# xf, uptime and flips at both ends, resync counts, Cpus_allowed_list), task0/1 (all threads' stat lines),
# sched0/1, ctxt0/1, cpu0/1 (/proc/stat), vmstat0/1, slots0/1, xf0/1, tasks0/1 and INVALID when the
# segment had a FIFO resync or < 50 % of the previous segment's flips. Run-wide: pid, freq.txt (every 5 s),
# cgroup.txt, meminfo0/1.txt, audio_stats.txt, run.log. Analyse on the PC: tools/x6_abreport.py OUT_DIR.
# Aborts: free space < 250 MB on /data, cpu4-7 not allowed for the game or a slot worker, two segments in a row
# without flips, the phone asleep, locked or in use (the gate's checks, every 10 s: review R36),
# MemAvailable < X6_MEM_MIN_KB (512000) or battery temp > X6_BAT_MAX (450 = 45.0 C), checked every
# second on the route, every 10 s in the warm-up and around every segment (review R28.2). freq.txt also logs the
# battery and two CPU thermal zones (types in thermal_zones.txt). taskset -a runs whenever the mask or the slot
# mask changes, so no segment inherits the previous one's worker pinning (R28.7); the slot workers are re-pinned
# after the 4-s settle and a segment is INVALID if any slot worker is outside the slot mask at its end (R32: new
# workers pin themselves to PS3RECOMP_SPU_TASK_CPUS, not to the segment's mask). The < 50 % flips rule compares
# with the previous valid segment of the same mode and mask (R28.6). Host side: tools/x6_abhost.sh.
P=${X6_P:-/data/local/tmp/b4s/ps3}; R=$P/run; TAG=${1:-ab}; SEG=${2:-30}; SEGS=$3; WARM=${4:-300}; GAP=${GAP:-10}
OUT=$R/ab_$TAG; mkdir -p $OUT; PADF=$R/pad.txt; : > $PADF
CTL=$R/slots.ctl; XCTL=$R/xfloat.ctl; AST=$R/audio_stats.txt
echo 0 > $CTL; echo 0 > $XCTL; : > $AST
export PS3_VFS_ROOT=${X6_DISC:-/sdcard/PS3/games/BLJM61248} PS3_DEV_FLASH=$P/dev_flash PS3_HDD0_ROOT=$R/hdd0 PS3_HDD1_ROOT=$R/hdd1
export PS3_TITLE=BLJM61248 PAD_ALWAYS_CHANGE=1 PAD_FILE=$PADF PS3_RSX_NULL_NODRAW=1 PS3_VERBOSE=0 PS3RECOMP_SPU_TASK_POOL=1
export GCM_PARK_GRACE_MS=${GCM_PARK_GRACE_MS:-5000}
export PS3RECOMP_SPU_TASK_SLOTS_CTL=$CTL PS3RECOMP_SPU_XFLOAT_CTL=$XCTL PS3_AUDIO_STATS=$AST
lowspace() { set -- $(df -k ${X6_DATA:-/data} | tail -n 1); [ "$4" -lt 250000 ]; }
bigok() { case "$1" in *4*|*5*|*6*|*7*) return 0;; esac; return 1; }   # a CPU list that allows an A78
BATF=/sys/class/power_supply/battery/temp; Z1=${X6_TZ1:-27}; Z2=${X6_TZ2:-67}
masklist() {   # hex CPU mask -> the kernel's Cpus_allowed_list form, e.g. 70 -> 4-6, f0 -> 4-7, 7f -> 0-6
  m=$((16#$1)); out=""; i=0
  while [ $i -lt 8 ]; do
    if [ $(( (m >> i) & 1 )) = 1 ]; then
      j=$i; while [ $((j + 1)) -lt 8 ] && [ $(( (m >> (j + 1)) & 1 )) = 1 ]; do j=$((j + 1)); done
      if [ $j -gt $i ]; then r="$i-$j"; else r="$i"; fi; out="${out:+$out,}$r"; i=$((j + 1))
    else i=$((i + 1)); fi
  done
  echo $out
}
repin() { [ -n "$1" ] || return 0; for t in /proc/$G/task/*; do case "$(cat $t/comm 2>/dev/null)" in spuslot*) taskset -p $1 ${t##*/} > /dev/null 2>&1;; esac; done; }
strays() {   # slot workers whose Cpus_allowed_list is not $1 (review R32): prints tid:list for each
  for t in /proc/$G/task/*; do case "$(cat $t/comm 2>/dev/null)" in spuslot*)
    a=$(grep Cpus_allowed_list $t/status 2>/dev/null | cut -f2); [ -z "$a" ] || [ "$a" = "$1" ] || echo "${t##*/}:$a";; esac; done
}
# The phone-state check of x6_abhost.sh's gate, run here on the phone every 10 s (review R36), so the game stops
# even when adb drops or the PC sleeps. Read-only (dumpsys, cmd package resolve-activity). X6_STATE_CMD and
# X6_HOME_PKG replace the two commands in the dry run.
statecmd() {
  if [ -n "$X6_STATE_CMD" ]; then sh -c "$X6_STATE_CMD"; return; fi
  dumpsys power | grep -m 1 "mWakefulness="
  dumpsys window | grep -E "mCurrentFocus=|mDreamingLockscreen=|isKeyguardShowing=|mShowingLockscreen=|mKeyguardShowing="
  dumpsys activity activities | grep -E "mKeyguardShowing=|mAodShowing=|topResumedActivity|mResumedActivity|ResumedActivity:"
}
homepkg() {
  if [ -n "$X6_HOME_PKG" ]; then echo $X6_HOME_PKG; return; fi
  cmd package resolve-activity --brief -a android.intent.action.MAIN -c android.intent.category.HOME | tail -n 1 | grep -E "^[A-Za-z0-9_.]+/" | cut -d/ -f1
}
phonebad() {   # prints the reason and returns 0 when the phone is asleep, locked or in use, or unreadable
  g=$(statecmd 2>/dev/null)
  wake=$(echo "$g" | grep -o -m 1 "mWakefulness=[A-Za-z]*" | cut -d= -f2)
  kg=$(echo "$g" | grep -o -E "(mDreamingLockscreen|isKeyguardShowing|mShowingLockscreen|mKeyguardShowing)=(true|false)" | sort -u)
  aod=$(echo "$g" | grep -o -E "mAodShowing=(true|false)" | sort -u)
  focusraw=$(echo "$g" | grep -m 1 -o "mCurrentFocus=.*")
  focus=$(echo "$focusraw" | grep -o -E "[A-Za-z0-9_.]+/[A-Za-z0-9_.\$]+" | head -n 1)
  top=$(echo "$g" | grep -E "topResumedActivity|mResumedActivity|ResumedActivity:" | head -n 1 | grep -o -E "[A-Za-z0-9_.]+/[A-Za-z0-9_.\$]+" | head -n 1)
  [ -n "$wake" ] || { echo "phone state: cannot read the wakefulness"; return 0; }
  [ "$wake" = Awake ] || { echo "phone state: not awake ($wake)"; return 0; }
  [ -n "$kg" ] || { echo "phone state: cannot read a keyguard field"; return 0; }
  echo "$kg $aod" | grep -q "=true" && { echo "phone state: keyguard, dream or AOD showing"; return 0; }
  [ -n "$focus" ] || { echo "phone state: the focused window is not an app window (${focusraw:-unreadable})"; return 0; }
  [ "${focus%%/*}" = "$HOMEPKG" ] || { echo "phone state: $focus has the focus, not the home launcher $HOMEPKG"; return 0; }
  [ "${top%%/*}" = "$HOMEPKG" ] || { echo "phone state: ${top:-unreadable} is in front, not the home launcher $HOMEPKG"; return 0; }
  return 1
}
unsafe() {   # prints the reason and returns 0 when the phone must not go on (review R28.2)
  ma=$(grep MemAvailable /proc/meminfo | tr -s ' ' | cut -d' ' -f2); bt=$(cat $BATF 2>/dev/null); bt=${bt:-0}
  [ "${ma:-0}" -lt ${X6_MEM_MIN_KB:-512000} ] && { echo "MemAvailable ${ma} kB < ${X6_MEM_MIN_KB:-512000}"; return 0; }
  [ "$bt" -gt ${X6_BAT_MAX:-450} ] && { echo "battery temp $bt > ${X6_BAT_MAX:-450} (0.1 C)"; return 0; }
  return 1
}
self_cpus=$(grep Cpus_allowed_list /proc/self/status | cut -f2)
bigok "$self_cpus" || { echo "abort: this shell may not use cpu4-7 (Cpus_allowed_list $self_cpus): wrong cgroup"; exit 1; }
lowspace && { echo "abort: less than 250 MB free on /data"; exit 1; }
why=$(unsafe) && { echo "abort before launch: $why"; exit 1; }
HOMEPKG=$(homepkg); [ -n "$HOMEPKG" ] || { echo "abort before launch: cannot resolve the home launcher"; exit 1; }
why=$(phonebad) && { echo "abort before launch: $why"; exit 1; }
cd $R
if [ -n "$X6_DRYRUN_PID" ]; then G=$X6_DRYRUN_PID; else ${X6_BIN:-$P/MyGameRecomp} $P/EBOOT.elf > $R/run.log 2>&1 & G=$!; fi
T0=$(date +%s); echo "pid=$G t0=$T0 seg=$SEG warmup=$WARM segs=$SEGS"
echo $G > $OUT/pid
{ cat /proc/$G/cgroup; echo "cpuset: $(cat /proc/$G/cpuset 2>/dev/null)"; grep Cpus_allowed_list /proc/$G/status; } > $OUT/cgroup.txt 2>&1
cat /proc/meminfo > $OUT/meminfo0.txt
for z in $Z1 $Z2; do echo "zone$z $(cat /sys/class/thermal/thermal_zone$z/type 2>/dev/null)"; done > $OUT/thermal_zones.txt
up() { cut -d' ' -f1 /proc/uptime; }
seen() { grep -q -F "$1" $R/run.log; }
freqlog() {
  while kill -0 $G 2>/dev/null; do
    echo "$(up) c0=$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq) c4=$(cat /sys/devices/system/cpu/cpu4/cpufreq/scaling_cur_freq)/$(cat /sys/devices/system/cpu/cpu4/cpufreq/scaling_max_freq) c7=$(cat /sys/devices/system/cpu/cpu7/cpufreq/scaling_cur_freq)/$(cat /sys/devices/system/cpu/cpu7/cpufreq/scaling_max_freq) bat=$(cat $BATF 2>/dev/null) tz$Z1=$(cat /sys/class/thermal/thermal_zone$Z1/temp 2>/dev/null) tz$Z2=$(cat /sys/class/thermal/thermal_zone$Z2/temp 2>/dev/null)" >> $OUT/freq.txt
    sleep 5
  done
}
freqlog &
# snap DIR N: counts first, then the raw dumps
snap() {
  u=$(up); c=$(grep -c SetPrepareFlip $R/run.log); rs=$(grep -c "FIFO resync" $R/run.log)
  k=$(grep -o "task pool: tasks=[0-9]*" $R/run.log | tail -n 1 | cut -d= -f2)
  echo "u$2=$u c$2=$c r$2=$rs" >> $1/info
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
PH=0; set_phase 0; last=0; TB=0; INB=0; lastps=0
while :; do
  now=$(( $(date +%s) - T0 ))
  kill -0 $G 2>/dev/null || { echo "t=$now game exited"; break; }
  [ $now -gt ${TMAX:-2400} ] && { echo "t=$now timeout in phase $PH"; break; }
  lowspace && { echo "t=$now free space < 250 MB: abort"; break; }
  why=$(unsafe) && { echo "t=$now abort: $why"; break; }
  if [ $((now - lastps)) -ge 10 ]; then lastps=$now; why=$(phonebad) && { echo "t=$now abort: $why"; break; }; fi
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
  echo "battle at t=$TB; warm-up ${WARM}s (check freq.txt: the cpu4-7 cap must be steady before the segments)"
  w=0; ok=1
  while [ $w -lt $WARM ]; do
    st=$((WARM - w)); [ $st -gt 10 ] && st=10; sleep $st; w=$((w + st))
    why=$(unsafe) && { echo "abort in the warm-up: $why"; ok=0; break; }
    why=$(phonebad) && { echo "abort in the warm-up: $why"; ok=0; break; }
  done
  [ $ok = 1 ] || SEGS=""
  i=0; curmask=""; curslot="-"; zero=0
  for spec in $SEGS; do
    i=$((i + 1))
    mode=${spec%%:*}; rest=${spec#*:}; mask=${rest%%:*}; rest2=${rest#*:}; xf=${rest2%%:*}; slotmask=${rest2#*:}
    [ "$rest2" = "$rest" ] && xf=0; [ "$slotmask" = "$rest2" ] && slotmask=${SLOT_MASK:-}
    D=$OUT/$(printf "seg%02d_m%s_c%s_x%s" $i $mode $mask $xf); mkdir -p $D
    lowspace && { echo "free space < 250 MB: abort before segment $i"; break; }
    why=$(unsafe) && { echo "abort before segment $i: $why"; break; }
    why=$(phonebad) && { echo "abort before segment $i: $why"; break; }
    echo $mode > $CTL; echo $xf > $XCTL
    if [ "$mask" != "$curmask" ] || [ "$slotmask" != "$curslot" ]; then
      taskset -a -p $mask $G > /dev/null 2>&1 || echo "taskset failed: $mask"; curmask=$mask; curslot=$slotmask
    fi
    if [ -n "$slotmask" ]; then   # taskset -a above also re-masked the slot workers: put them back
      for t in /proc/$G/task/*; do case "$(cat $t/comm 2>/dev/null)" in spuslot*) taskset -p $slotmask ${t##*/} > /dev/null 2>&1;; esac; done
    fi
    allowed=$(grep Cpus_allowed_list /proc/$G/status | cut -f2); wallowed=""
    for t in /proc/$G/task/*; do case "$(cat $t/comm 2>/dev/null)" in spuslot*) wallowed=$(grep Cpus_allowed_list $t/status | cut -f2); break;; esac; done
    echo "seg=$i mode=$mode mask=$mask xf=$xf slotmask=$slotmask allowed=$allowed wallowed=$wallowed" > $D/info
    if [ "$mask" != "0f" ] && ! bigok "$allowed"; then echo "abort: cpu4-7 not allowed for the game (Cpus_allowed_list $allowed)"; break; fi
    if [ "$mask" != "0f" ] && [ -n "$wallowed" ] && ! bigok "$wallowed"; then echo "abort: cpu4-7 not allowed for a slot worker (Cpus_allowed_list $wallowed)"; break; fi
    sleep 4
    kill -0 $G 2>/dev/null || { echo "game gone before segment $i"; break; }
    # Slot workers retire after 2 s idle, and new ones pin themselves to PS3RECOMP_SPU_TASK_CPUS, not to this
    # segment's slot mask (review R32): re-pin after the settle, and check again before the closing snapshot.
    exp=""; stray=""
    if [ -n "$slotmask" ]; then exp=$(masklist $slotmask); repin $slotmask; fi
    snap $D 0
    w=0; psbad=""   # the segment in 10-s steps with the phone-state check between them (review R36)
    while [ $w -lt $SEG ]; do
      st=$((SEG - w)); [ $st -gt 10 ] && st=10; sleep $st; w=$((w + st))
      psbad=$(phonebad) && break
      psbad=""
    done
    [ -n "$exp" ] && stray=$(strays "$exp" | tr '\n' ' ')
    snap $D 1
    c0=$(grep -o "c0=[0-9]*" $D/info | cut -d= -f2); c1=$(grep -o "c1=[0-9]*" $D/info | cut -d= -f2)
    r0=$(grep -o "r0=[0-9]*" $D/info | cut -d= -f2); r1=$(grep -o "r1=[0-9]*" $D/info | cut -d= -f2)
    fl=$((c1 - c0))
    if [ -n "$psbad" ]; then echo "$psbad" > $D/INVALID
    elif [ -n "$stray" ]; then echo "slot worker(s) outside $exp: $stray" > $D/INVALID
    elif [ $((r1 - r0)) -gt 0 ]; then echo "FIFO resync x$((r1 - r0))" > $D/INVALID
    elif [ $fl -eq 0 ]; then echo "no flips" > $D/INVALID
    else
      pf=$(cat $OUT/.flips_${mode}_$mask 2>/dev/null); pf=${pf:-0}   # previous valid segment, same mode and mask
      [ $pf -gt 0 ] && [ $((fl * 2)) -lt $pf ] && echo "flips $fl < 50 % of the previous $pf (mode $mode, mask $mask)" > $D/INVALID
    fi
    [ -f $D/INVALID ] && echo "segment $i INVALID: $(cat $D/INVALID)"
    [ $fl -eq 0 ] && zero=$((zero + 1)) || zero=0
    [ $zero -ge 2 ] && { echo "two segments without flips: the game is wedged, abort"; break; }
    [ -f $D/INVALID ] || echo $fl > $OUT/.flips_${mode}_$mask
    [ -n "$psbad" ] && { echo "abort in segment $i: $psbad"; break; }
    why=$(unsafe) && { echo "abort after segment $i: $why"; break; }
    echo "segment $i done: $(tr '\n' ' ' < $D/info)"
  done
fi
cp $AST $OUT/audio_stats.txt 2>/dev/null
[ -z "$X6_DRYRUN_PID" ] && { kill -TERM $G 2>/dev/null; sleep 5; kill -9 $G 2>/dev/null; }
cp $R/run.log $OUT/run.log 2>/dev/null
cat /proc/meminfo > $OUT/meminfo1.txt
echo done
