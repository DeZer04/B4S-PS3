#!/bin/bash
# Boots the port with PAD_SCRIPT input, attaches gdb as root, and at the first hit of SYMBOL prints the backtrace
# and runs any extra gdb commands (gdb_guest.py loaded: gdump, gsave, mainwait).
# Usage (root): wsl_gdb_break.sh SYMBOL MAX_WAIT_S ["gdb cmd" ...]
# The game is found by its command line: research/thread-names renames the initial thread to "ppu main",
# which changes /proc/<pid>/comm, so pgrep -x MyGameRecomp no longer matches (review R29).
U=$USER; SYM=$1; MAXW=${2:-300}; shift; shift
su $U -c "bash /mnt/f/basara_work/ps3/tools/wsl_run_port.sh $((MAXW+30)) 'PAD_SCRIPT=40:0x0008,50:0x0008,60:0x0008,70:0x0008,80:0x0008,90:0x0008,100:0x0008,110:0x0008,120:0x0008,125:0x2000,135:0x2000,145:0x2000,155:0x2000,165:0x2000,175:0x2000,185:0x2000,195:0x2000,205:0x2000,215:0x2000,225:0x2000,235:0x2000,245:0x2000,255:0x2000,265:0x2000,275:0x2000,285:0x2000'" > /dev/null 2>&1 &
for i in $(seq 1 30); do PID=$(pgrep -f '^[^ ]*/MyGameRecomp( |$)' | head -1); [ -n "$PID" ] && break; sleep 1; done
echo "pid=$PID"
extra=()
for c in "$@"; do extra+=(-ex "$c"); done
timeout $MAXW gdb -p $PID -batch -x /mnt/f/basara_work/ps3/tools/gdb_guest.py -ex "set pagination off"   -ex "handle SIGSEGV nostop noprint pass" -ex "handle SIGBUS nostop noprint pass"   -ex "handle SIGUSR1 nostop noprint pass" -ex "handle SIGUSR2 nostop noprint pass"   -ex "handle SIG34 nostop noprint pass" -ex "handle SIG35 nostop noprint pass" -ex "handle SIGPIPE nostop noprint pass"   -ex "break $SYM" -ex "continue" -ex "bt 30" "${extra[@]}" -ex "kill" 2>&1 | grep -v -E "^\[(New |Thread )|exited\]$|^Reading|^Downloading|libthread|Using host" | sed 's/ (.*) at / at /; s/0x[0-9a-f]* in //' | cut -c1-160
pkill -f '^[^ ]*/MyGameRecomp( |$)'
