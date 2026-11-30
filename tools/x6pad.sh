#!/bin/bash
# Press ARMSX3's on-screen pad buttons on the Poco X6 (2712x1220 landscape) and optionally capture.
#   x6pad.sh <serial> <button> [hold ms] [then wait s] [shot.png]
# Buttons: cross circle square triangle start select up down left right l1 r1 pause
D=${1:?serial}; B=${2:?button}; MS=${3:-90}; WAIT=${4:-0}; SHOT=${5:-}
A=/f/android-sdk/platform-tools/adb.exe
export MSYS_NO_PATHCONV=1
case $B in
  triangle) X=2330 Y=544 ;;  square) X=2170 Y=680 ;;  circle) X=2494 Y=670 ;;  cross) X=2330 Y=796 ;;
  up) X=268 Y=515 ;;  down) X=268 Y=800 ;;  left) X=138 Y=670 ;;  right) X=400 Y=670 ;;
  start) X=1490 Y=1120 ;;  select) X=1220 Y=1120 ;;  l1) X=216 Y=280 ;;  r1) X=2496 Y=280 ;;
  pause) X=2250 Y=66 ;;
  none) X= ;;
  *) echo "unknown button $B"; exit 1 ;;
esac
[ -n "$X" ] && $A -s $D shell input swipe $X $Y $X $Y $MS
[ "$WAIT" != 0 ] && sleep $WAIT
if [ -n "$SHOT" ]; then
  $A -s $D exec-out screencap -p > "$SHOT.full.png"
  python -I -c "import sys; from PIL import Image; im=Image.open(sys.argv[1]); im.thumbnail((1200,1200)); im.save(sys.argv[2])" "$SHOT.full.png" "$SHOT"
  rm -f "$SHOT.full.png"
  echo "shot $SHOT"
fi
