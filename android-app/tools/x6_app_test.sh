#!/usr/bin/env bash
# B4S PS3 app on the phone (written 2026-11-30 without the phone: not run yet). Modelled on B4S-Android
# tools/phone/app_test.sh. The adb test binary's files in /data/local/tmp/b4s/ps3 are only read.
#
#   tools/x6_app_test.sh setup             install the APK, copy EBOOT.elf/dev_flash/hdd0/hdd1 to /sdcard/PS3/b4s
#                                          (x6_app_stage.sh), grant file access
#   tools/x6_app_test.sh start             start the game (launcher autostart)
#   tools/x6_app_test.sh log [lines]       the game's log (/sdcard/PS3/b4s/logs/game.log) and logcat
#   tools/x6_app_test.sh pause [seconds]   Home, wait, back to the game (surface loss + a new ANativeWindow)
#   tools/x6_app_test.sh shot [name]       a screenshot (the game as the player sees it) to build/shots
#   tools/x6_app_test.sh env 'K=V' ...     write /sdcard/PS3/b4s/env.txt (no argument: remove it)
#   tools/x6_app_test.sh stop              force-stop the app
# SERIAL (default <phone-serial>, the Poco X6 on USB), APK (default the newest build/apk/*.apk).
set -euo pipefail
export MSYS_NO_PATHCONV=1
ADB=${ADB:-F:/android-sdk/platform-tools/adb.exe}
SERIAL=${SERIAL:?set SERIAL to the adb serial of the phone}
A="$ADB -s $SERIAL"
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PKG=io.github.dezer04.b4sps3
D=/sdcard/PS3/b4s
APK=${APK:-$(ls -t "$ROOT"/build/apk/*.apk 2>/dev/null | head -1)}

cmd=${1:-}
shift || true
case "$cmd" in
  setup)
    [ -n "$APK" ] || { echo "no APK in build/apk (tools/build_apk.sh)"; exit 1; }
    # HyperOS refuses a streamed install from adb (INSTALL_FAILED_USER_RESTRICTED); a pushed one works.
    $A install --no-streaming -r "$APK"
    $A push "$ROOT/tools/x6_app_stage.sh" /data/local/tmp/b4s/ps3/ | tail -1
    $A shell sh /data/local/tmp/b4s/ps3/x6_app_stage.sh
    # "All files access" without the settings screen.
    $A shell appops set --uid $PKG MANAGE_EXTERNAL_STORAGE allow
    ;;
  start)
    $A shell am start -n $PKG/.LauncherActivity --ez autostart true
    ;;
  log)
    $A shell tail -n "${1:-80}" $D/logs/game.log
    echo "--- logcat (B4S-PS3, SDL, Vulkan, adrenotools, crashes)"
    $A logcat -d -s B4S-PS3:* SDL:* SDL/APP:* AdrenoTools:* vulkan:* AndroidRuntime:* DEBUG:* libc:* | tail -n 60
    ;;
  pause)
    $A shell input keyevent KEYCODE_HOME
    sleep "${1:-10}"
    # The launcher intent brings the existing task (with the game on top) back, as the app icon does.
    $A shell am start -n $PKG/.LauncherActivity
    sleep 5
    $A shell grep -E "new Android surface|swapchain|SURFACE_LOST|window" $D/logs/game.log | tail -n 8
    ;;
  shot)
    mkdir -p "$ROOT/build/shots"
    out="$ROOT/build/shots/${1:-shot_$(date +%H%M%S)}.png"
    $A exec-out screencap -p > "$out"
    echo "$out"
    ;;
  env)
    if [ $# -eq 0 ]; then $A shell rm -f $D/env.txt; echo "env.txt removed"; else
      printf '%s\n' "$@" | $A shell "cat > $D/env.txt"; $A shell cat $D/env.txt; fi
    ;;
  stop)
    $A shell am force-stop $PKG
    ;;
  *)
    sed -n '2,13p' "$0"
    exit 1
    ;;
esac
