#!/bin/bash
# Locked in-run A/B on <build-host>: waits for flock -x on the shared measure lock, then eng_abrun.sh.
#   rn_eng_measure.sh TAG SEG_SECONDS "SEGMENTS"
B=$HOME/b4s; E=$HOME/ag/engine
export ENG_HOME=$E ENG_OUT=$E/runs ENG_DISC=$B/data/BLJM61248 ENG_FLASH=$B/data/dev_flash ENG_EBOOT=$B/eboot/EBOOT.elf
echo "waiting for the measure lock $(date)"
# -o: the lock fd is not inherited by the game, so a game that outlives the driver cannot keep the lock
flock -x -o /home/${BUILD_USER:-builduser}/b4s/measure.lock bash -c "echo got the lock \$(date); bash /mnt/c/Users/user/eng_tools/research/eng_launch.sh eng_abrun.sh $1 $E/var/sx/MyGameRecomp $2 '$3'"
echo "done $(date)"
