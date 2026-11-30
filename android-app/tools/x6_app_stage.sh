#!/system/bin/sh
# B4S PS3 app: copy what the adb test binary uses (tools/x6_run_port.sh) to the app's folder, which the app can
# read (it can't read /data/local/tmp). Run from adb shell:
#   adb push android-app/tools/x6_app_stage.sh /data/local/tmp/b4s/ps3/
#   adb shell sh /data/local/tmp/b4s/ps3/x6_app_stage.sh
# The disc stays where it is (/sdcard/PS3/games/BLJM61248, shared with the adb test). hdd0 (update, DLC, saves)
# and the filled hdd1 cache are copied once; existing files in /sdcard/PS3/b4s are kept (cp -n).
P=/data/local/tmp/b4s/ps3
D=/sdcard/PS3/b4s
mkdir -p $D/logs $D/hdd0 $D/hdd1 $D/dev_flash
[ -f $D/EBOOT.elf ] || cp $P/EBOOT.elf $D/EBOOT.elf
cp -rn $P/dev_flash/. $D/dev_flash/
cp -rn $P/run/hdd0/. $D/hdd0/
cp -rn $P/run/hdd1/. $D/hdd1/
ls -la $D $D/dev_flash/sys/external 2>&1 | head -20
du -sh $D/hdd0 $D/hdd1 2>/dev/null
[ -f /sdcard/PS3/games/BLJM61248/PS3_GAME/PARAM.SFO ] && echo "disc: ok" || echo "disc: missing /sdcard/PS3/games/BLJM61248"
