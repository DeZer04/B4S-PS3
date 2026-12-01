#!/bin/bash
# B4S_HOOK for wsl_battle_profile.sh: DWARF call graphs (lifted code has no frame pointers) of the 3 busiest
# threads, 4 s each, recorded only -- report them after the run with
#   perf report -i $OUT/dwarf_$TAG_<tid>.data --no-children --stdio -G
# so the report does not eat into the measurement window. Usage: hook_dwarf_record.sh PID OUT TAG (root).
PID=$1; OUT=$2; TAG=$3
snap() { for t in /proc/$PID/task/*; do echo "${t##*/} $(sed 's/^.*) //' $t/stat 2>/dev/null | awk '{print $12+$13}')"; done | sort; }
snap > /tmp/d0_$TAG; sleep 3; snap > /tmp/d1_$TAG
TIDS=$(join /tmp/d0_$TAG /tmp/d1_$TAG | awk '{print $3-$2, $1}' | sort -rn | head -3 | awk '{print $2}')
P=$(ls /usr/lib/linux-tools/*/perf | head -1)
echo "main PID=$PID; recorded tids: $TIDS" > $OUT/dwarf_$TAG.tids
for t in $TIDS; do
  $P record -e cpu-clock -F 499 --call-graph dwarf,16384 -t $t -o $OUT/dwarf_${TAG}_$t.data -- sleep 4 > /dev/null 2>&1
done
