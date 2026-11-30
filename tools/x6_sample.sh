#!/bin/bash
# Sample ARMSX3 on the phone: a screenshot (for the FPS overlay), board temperature, big-core caps
# and ARMSX3's busiest threads, N times every S seconds.
#   x6_sample.sh <adb serial> <label> [N] [S]
D=${1:?serial}; LABEL=${2:?label}; N=${3:-6}; S=${4:-10}
A=/f/android-sdk/platform-tools/adb.exe
OUT=F:/basara_work/ps3/x6/$LABEL
mkdir -p $OUT
export MSYS_NO_PATHCONV=1
PID=$($A -s $D shell pidof com.armsx3.play | tr -d '\r')
for i in $(seq $N); do
  $A -s $D exec-out screencap -p > $OUT/s$i.png
  {
    echo "=== sample $i $(date +%H:%M:%S)"
    $A -s $D shell "for z in /sys/class/thermal/thermal_zone*; do case \$(cat \$z/type) in xo-therm) echo board \$(cat \$z/temp);; esac; done;
      for c in 0 4 7; do echo cpu\$c cap \$(cat /sys/devices/system/cpu/cpu\$c/cpufreq/scaling_max_freq) cur \$(cat /sys/devices/system/cpu/cpu\$c/cpufreq/scaling_cur_freq); done;
      cat /sys/class/kgsl/kgsl-3d0/gpubusy 2>/dev/null | awk '{if (\$2) printf \"gpu busy %.0f%%\\n\", 100*\$1/\$2}';
      top -H -b -n 1 -p $PID | sed -n '5,22p'"
  } >> $OUT/log.txt
  sleep $S
done
echo "done $OUT"
