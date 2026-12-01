#!/bin/bash
# Offline test of x6_abhost.sh's read-only phone-state gate (review R31) with a fake adb: no device is touched.
# Each case feeds canned dumpsys output and checks that the gate passes only for "awake, unlocked, home in front"
# and fails closed when a field cannot be read.
T=$(mktemp -d); H=$(cd "$(dirname "$0")/.." && pwd)
cat > $T/adb <<'EOF'
#!/bin/bash
case "$*" in
  *get-state*) echo device ;;
  *dumpsys\ power*)
    case "$FAKE" in asleep) echo "  mWakefulness=Asleep";; noparse) echo "  mWakeState=1";; *) echo "  mWakefulness=Awake";; esac
    case "$FAKE" in locked) echo "    mKeyguardShowing=true";; noparse) ;; *) echo "    mKeyguardShowing=false"; echo "    mAodShowing=false";; esac
    case "$FAKE" in app) echo "  topResumedActivity=ActivityRecord{1a2b u0 com.android.chrome/com.google.android.apps.chrome.Main t9}";;
      *) echo "  topResumedActivity=ActivityRecord{3c4d u0 com.miui.home/.launcher.Launcher t2}";; esac
    echo "HOME com.miui.home/.launcher.Launcher" ;;
  *) echo "" ;;
esac
EOF
chmod +x $T/adb
fail=0
for c in ok:0 asleep:1 locked:1 app:1 noparse:1; do
  out=$(FAKE=${c%%:*} ADB=$T/adb bash $H/x6_abhost.sh ${SERIAL:-phone-serial} gate); rc=$?
  [ "$rc" = "${c##*:}" ] && r=pass || { r=FAIL; fail=1; }
  echo "$r ${c%%:*} (exit $rc): $out"
done
rm -rf $T; exit $fail
