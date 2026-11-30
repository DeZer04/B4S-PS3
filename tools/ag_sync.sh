#!/bin/bash
# From this PC (Git Bash): push an agent's source copy to its <build-host> workspace, and the shared tools.
#   ag_sync.sh NAME        -> F:/basara_work/ps3/ag/NAME/{ps3recomp,port}  =>  <build-host> ~/ag/NAME/{ps3recomp,port}
#   ag_sync.sh --tools     -> F:/basara_work/ps3/tools/*.{sh,txt,py}      =>  <build-host> C:\Users\user\tools
# tar keeps mtimes, so ninja rebuilds only what changed. The remote shell is cmd.exe: no &&, pipes or quotes
# in the remote command, hence one call per step.
set -e
rn() { ssh -o BatchMode=yes ${BUILD_HOST:-build-host} "$@" 2>&1 | tr -d '\0'; }
if [ "$1" = "--tools" ]; then
  rn "wsl.exe -d Ubuntu -- mkdir -p /mnt/c/Users/user/tools"
  cd /f/basara_work/ps3/tools
  tar cf - *.sh *.txt *.py | rn "wsl.exe -d Ubuntu -- tar xf - -C /mnt/c/Users/user/tools"
  exit 0
fi
N=$1; [ -n "$N" ] || { echo "usage: ag_sync.sh NAME | --tools"; exit 1; }
rn "wsl.exe -d Ubuntu -- mkdir -p /home/${BUILD_USER:-builduser}/ag/$N"
cd /f/basara_work/ps3/ag/$N
tar cf - --exclude=.git --exclude=__pycache__ ps3recomp port | rn "wsl.exe -d Ubuntu -- tar xf - -C /home/${BUILD_USER:-builduser}/ag/$N"
