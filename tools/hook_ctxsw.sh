#!/bin/bash
# B4S_HOOK for wsl_battle_profile.sh: voluntary context switches per frame (each one is a wait that slept), a
# load-independent count of wake-ups -- CPU ms/frame swings with whatever else runs on the host, this does not.
# 20 s at B+15. Writes $OUT/ctxsw_$TAG.txt: totals per frame, then the 12 threads with most switches.
# Usage: hook_ctxsw.sh PID OUT TAG (root). The run log is $B4S_RUN/run.log (flips = SetPrepareFlip lines).
PID=$1; OUT=$2; TAG=$3; LOG=${B4S_RUN:-/home/${BUILD_USER:-builduser}/b4s/run}/run.log
snap() { for t in /proc/$PID/task/*; do
           echo "${t##*/} $(awk '/^voluntary_ctxt_switches/{v=$2} /^nonvoluntary_ctxt_switches/{n=$2} END{print v, n}' $t/status 2>/dev/null)"
         done | sort; }
f0=$(grep -c SetPrepareFlip $LOG); snap > /tmp/c0_$TAG
sleep 20
f1=$(grep -c SetPrepareFlip $LOG); snap > /tmp/c1_$TAG
F=$((f1 - f0)); [ $F -gt 0 ] || F=1
{ echo "TAG=$TAG frames=$F in 20 s"
  join /tmp/c0_$TAG /tmp/c1_$TAG | awk -v F=$F '{v+=$4-$2; n+=$5-$3} END{printf "voluntary %.1f/frame  nonvoluntary %.1f/frame (threads alive at both ends)\n", v/F, n/F}'
  join /tmp/c0_$TAG /tmp/c1_$TAG | awk -v F=$F '{printf "%8.2f vol/frame %8.2f invol/frame  tid %s\n", ($4-$2)/F, ($5-$3)/F, $1}' | sort -rn | head -12
} > $OUT/ctxsw_$TAG.txt
