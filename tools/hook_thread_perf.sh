#!/bin/bash
# B4S_HOOK for wsl_battle_profile.sh: flat perf profiles (no -g, so little overhead) of the three busiest threads.
# Picks them by CPU over 3 s, then perf records each for 15 s in turn, into $OUT/tperf_$TAG.txt.
# Usage (root): hook_thread_perf.sh PID OUT TAG
PID=$1; OUT=$2; TAG=$3
P=$(ls /usr/lib/linux-tools/*/perf | head -1)
snap() { for t in /proc/$PID/task/*; do echo "${t##*/} $(sed 's/^.*) //' $t/stat 2>/dev/null | awk '{print $12+$13}')"; done | sort; }
snap > /tmp/tp0_$TAG; sleep 3; snap > /tmp/tp1_$TAG
TOP=$(join /tmp/tp0_$TAG /tmp/tp1_$TAG | awk '{print $3-$2, $1}' | sort -rn | head -3 | awk '{print $2}')
: > $OUT/tperf_$TAG.txt
for t in $TOP; do
  echo "=== tid $t" >> $OUT/tperf_$TAG.txt
  $P record -e cpu-clock -F 999 -t $t -o /tmp/tp_$TAG.data -- sleep 15 > /dev/null 2>&1
  $P report -i /tmp/tp_$TAG.data --no-children --sort dso,sym --stdio 2>/dev/null | grep "%" | grep -v "^#" | head -40 >> $OUT/tperf_$TAG.txt
done
