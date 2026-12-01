#!/bin/bash
# Run an eng_* driver from a private copy of the tools, so editing the repo's scripts while a 15-minute
# measurement runs cannot change the script bash is still reading.
#   eng_launch.sh eng_abrun.sh ARGS...    (or eng_battle.sh ARGS...)
SRC=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d /tmp/eng_tools.XXXXXX)
mkdir -p $T/research
cp $SRC/pad_to_battle_st018.txt $T/
cp $SRC/research/*.sh $SRC/research/*.py $T/research/
S=$1; shift
exec bash $T/research/$S "$@"
