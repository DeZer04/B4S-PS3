#!/bin/bash
# B4S_HOOK for wsl_battle_profile.sh: who burns CPU in sched_yield during battle.
# Takes 3 gdb snapshots of every thread (bt 14), 1 s apart, and the per-thread CPU over 5 s, into
# $OUT/yield_$TAG.{bt,cpu}. Usage: hook_yield_stacks.sh PID OUT TAG (run as root).
PID=$1; OUT=$2; TAG=$3
snap() { for t in /proc/$PID/task/*; do echo "${t##*/} $(sed 's/^.*) //' $t/stat 2>/dev/null | awk '{print $12+$13}')"; done | sort; }
snap > /tmp/y0_$TAG; sleep 5; snap > /tmp/y1_$TAG
join /tmp/y0_$TAG /tmp/y1_$TAG | awk '{d=$3-$2; if (d>0) print d*10 " ms/s", $1}' | sort -rn | head -40 > $OUT/yield_$TAG.cpu
: > $OUT/yield_$TAG.bt
for i in 1 2 3; do
  echo "=== snapshot $i" >> $OUT/yield_$TAG.bt
  gdb -p $PID -batch -ex "set pagination off" -ex "thread apply all bt 14" 2>/dev/null \
    | grep -E "^Thread|^#" | sed 's/ (.*) at / at /; s/0x[0-9a-f]* in //' | cut -c1-150 >> $OUT/yield_$TAG.bt
  sleep 1
done
