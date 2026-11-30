#!/bin/bash
# Push the decrypted PS3 disc layout, the v1.02 patch folder and the firmware to the phone, in four
# parallel adb streams (one stream over Tailscale is latency-bound at ~3 MB/s).
#   push_ps3.sh <adb serial>      logs in F:/basara_work/ps3/push/
# Re-running resumes: adb push --sync skips files already there with the same size and time.
set -u
D=${1:?adb serial}
A=/f/android-sdk/platform-tools/adb.exe
SRC=F:/basara_work/ps3/disc/BLJM61248
NP=$SRC/PS3_GAME/USRDIR/nativePS3
R=/sdcard/PS3
RG=$R/games/BLJM61248
RNP=$RG/PS3_GAME/USRDIR/nativePS3
LOG=F:/basara_work/ps3/push
mkdir -p $LOG
export MSYS_NO_PATHCONV=1
adb() { $A -s $D "$@"; }

adb shell "mkdir -p $RNP/movie $R/hdd0_game" || exit 1

# The movies, split in two by size (largest first, each to the lighter list).
python -I - "$NP/movie" "$LOG" <<'EOF'
import os, sys
d, out = sys.argv[1], sys.argv[2]
files = sorted((os.path.getsize(os.path.join(d, f)), f) for f in os.listdir(d))
lists, sizes = [[], []], [0, 0]
for size, f in reversed(files):
    i = sizes.index(min(sizes))
    lists[i].append(os.path.join(d, f).replace("\\", "/"))
    sizes[i] += size
for i in range(2):
    # newline="\n": text mode on Windows would write CRLF, and bash keeps the CR in the names.
    open(os.path.join(out, f"movie{i}.lst"), "w", newline="\n").write("\n".join(lists[i]) + "\n")
    print(f"movie list {i}: {len(lists[i])} files, {sizes[i] / 2**30:.2f} GiB")
EOF

w_movie() { # $1 = list index
  local files; mapfile -t files < <(tr -d '\r' < "$LOG/movie$1.lst")
  adb push --sync "${files[@]}" $RNP/movie/ > "$LOG/w$1.log" 2>&1
  echo "exit $?" >> "$LOG/w$1.log"
}
w_rom() {
  adb push --sync "$NP/rom" $RNP/ > "$LOG/w2.log" 2>&1
  echo "exit $?" >> "$LOG/w2.log"
}
w_rest() {
  {
    adb push --sync "$NP/sound" "$NP/sa" "$NP/system" "$NP/BasaraShader" $RNP/
    adb push --sync "$SRC/PS3_DISC.SFB" $RG/
    adb push --sync "$SRC/PS3_GAME/PARAM.SFO" "$SRC/PS3_GAME/ICON0.PNG" "$SRC/PS3_GAME/PIC1.PNG" \
      "$SRC/PS3_GAME/PS3LOGO.DAT" "$SRC/PS3_GAME/SND0.AT3" "$SRC/PS3_GAME/LICDIR" "$SRC/PS3_GAME/TROPDIR" $RG/PS3_GAME/
    adb push --sync "$SRC/PS3_GAME/USRDIR/EBOOT.BIN" "$SRC/PS3_GAME/USRDIR/ps3_contents" $RG/PS3_GAME/USRDIR/
    adb push --sync F:/basara_work/ps3/rpcs3/dev_hdd0/game/BLJM61248 $R/hdd0_game/
    adb push --sync F:/basara_work/ps3/firmware/PS3UPDAT.PUP $R/
    echo "exit $?"
  } > "$LOG/w3.log" 2>&1
}

date +"start %H:%M:%S"
w_movie 0 & w_movie 1 & w_rom & w_rest &
wait
date +"end %H:%M:%S"
tail -n 2 $LOG/w*.log
