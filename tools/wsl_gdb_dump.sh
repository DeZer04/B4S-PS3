#!/bin/bash
# Boots the port, waits, then runs gdb commands (gdb_guest.py loaded) against it. Run as root.
# Usage: wsl_gdb_dump.sh WAIT_S [VAR=value ...] -- "gdbcmd1" "gdbcmd2" ...
U=$USER; R=/home/$U/b4s/run
WAIT=$1; shift
envs=""
while [ $# -gt 0 ] && [ "$1" != "--" ]; do envs="$envs $1"; shift; done
[ "$1" = "--" ] && shift
su $U -c "bash /mnt/f/basara_work/ps3/tools/wsl_run_port.sh $((WAIT+60)) $envs" > /dev/null 2>&1 &
sleep $WAIT
PID=$(pgrep -x MyGameRecomp | head -1)
args=()
for c in "$@"; do args+=(-ex "$c"); done
gdb -p $PID -batch -x /mnt/f/basara_work/ps3/tools/gdb_guest.py "${args[@]}" 2>&1 | grep -v -E "^\[New|^\[Thread|warning|Reading|Downloading|libthread|Using host|^0x0000.* in |^\[Inferior"
kill -INT $PID; sleep 2
