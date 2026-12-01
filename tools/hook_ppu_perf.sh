#!/bin/bash
# B4S_HOOK for wsl_battle_profile.sh: flat per-thread profile of the busiest threads, without call graphs (perf -g
# on the whole process more than doubled the frame time). Usage: hook_ppu_perf.sh PID OUT TAG (run as root).
# Writes $OUT/ppuperf_$TAG.txt: the 4 busiest threads over 3 s, then perf (cpu-clock, 1999 Hz, 12 s) per thread.
PID=$1; OUT=$2; TAG=$3
snap() { for t in /proc/$PID/task/*; do echo "${t##*/} $(sed 's/^.*) //' $t/stat 2>/dev/null | awk '{print $12+$13}')"; done | sort; }
snap > /tmp/p0_$TAG; sleep 3; snap > /tmp/p1_$TAG
TIDS=$(join /tmp/p0_$TAG /tmp/p1_$TAG | awk '{print $3-$2, $1}' | sort -rn | head -4 | awk '{print $2}')
P=$(ls /usr/lib/linux-tools/*/perf | head -1)
$P record -e cpu-clock -F 1999 -t $(echo $TIDS | tr ' ' ',') -o /tmp/ppuperf_$TAG.data -- sleep 12 > /dev/null 2>&1
{ echo "main PID=$PID; busiest tids: $TIDS"
  for t in $TIDS; do
    echo "=== tid $t$([ $t = $PID ] && echo ' (main thread)')"
    $P report -i /tmp/ppuperf_$TAG.data --no-children --tid $t --sort sym --stdio 2>/dev/null | grep "%" | grep -v "^#" | head -40 | cut -c1-150
  done; } > $OUT/ppuperf_$TAG.txt
