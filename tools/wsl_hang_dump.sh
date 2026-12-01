#!/bin/bash
# Boots the port, waits, then dumps per-thread CPU and every thread's host backtrace (guest funcs are func_<EA>).
# Run as root (ptrace_scope=1): wsl -d Ubuntu-24.04 -u root -- bash .../wsl_hang_dump.sh [wait_s]
# The game is found by its command line: research/thread-names renames the initial thread to "ppu main",
# which changes /proc/<pid>/comm, so pgrep -x MyGameRecomp no longer matches (review R29).
U=$USER; H=/home/$U; D=$H/b4s; R=$D/run
WAIT=${1:-90}; shift; ENVS="$*"
su $U -c "bash /mnt/f/basara_work/ps3/tools/wsl_run_port.sh $((WAIT+60)) $ENVS" > /dev/null 2>&1 &
sleep $WAIT
PID=$(pgrep -f '^[^ ]*/MyGameRecomp( |$)' | head -1)
echo "pid=$PID"
top -H -b -n 1 -p $PID | head -30 > $R/threads.txt
gdb -p $PID -batch -ex "set pagination off" -ex "info threads" -ex "thread apply all bt 25" > $R/bt.txt 2>&1
kill -INT $PID
sleep 2
cat $R/threads.txt
echo "bt lines: $(wc -l < $R/bt.txt)"
cp $R/threads.txt $R/bt.txt /mnt/f/basara_work/ps3/recomp/runs/
