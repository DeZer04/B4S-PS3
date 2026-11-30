#!/bin/bash
# Boot the PS3 game in ARMSX3 on the X6, landscape, screen kept on while charging; returns once the
# intro movie starts. Undo with: x6_boot.sh <serial> --restore
D=${1:?serial}
A=/f/android-sdk/platform-tools/adb.exe
export MSYS_NO_PATHCONV=1
L=/sdcard/Android/data/com.armsx3.play/files/cache/ARMSX3.log
if [ "${2:-}" = --restore ]; then
  $A -s $D shell 'am force-stop com.armsx3.play; settings put system user_rotation 0; settings put system accelerometer_rotation 1; svc power stayon false'
  echo restored; exit 0
fi
$A -s $D shell 'am force-stop com.armsx3.play; settings put system accelerometer_rotation 0; settings put system user_rotation 1; svc power stayon ac'
n0=$($A -s $D shell "grep -a -c 'op_01.pam' $L 2>/dev/null" | tr -d '\r')
$A -s $D shell 'monkey -p com.armsx3.play -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1'
sleep 6
b=$($A -s $D shell 'uiautomator dump /sdcard/PS3/ui.xml >/dev/null 2>&1; cat /sdcard/PS3/ui.xml; rm -f /sdcard/PS3/ui.xml' \
  | sed 's/></>\n</g' | grep 'content-desc="Sengoku Basara 4 S"' | head -1 | grep -o 'bounds="[^"]*"')
xy=$(echo "$b" | grep -o '[0-9]\+' | awk 'NR==1{a=$1} NR==2{b=$1} NR==3{c=$1} NR==4{d=$1} END {print int((a+c)/2), int((b+d)/2)}')
[ -z "$b" ] && { echo "game tile not found"; exit 1; }
echo "tap game at $xy"
$A -s $D shell "input tap $xy"
for i in $(seq 120); do
  n=$($A -s $D shell "grep -a -c 'op_01.pam' $L" | tr -d '\r')
  [ "${n:-0}" -gt "${n0:-0}" ] && { echo "intro movie after ~$((i * 5)) s"; break; }
  sleep 5
done
$A -s $D shell "grep -a -E 'Vulkan driver bound|driver identity' $L | tail -2 | cut -c1-140"
