#!/bin/bash
# Build an A/B variant of the local base binary without touching ~/b4s: recompile only the runtime TUs whose
# source differs, put them into a copy of the runtime archive (or swap the object in the link line), relink.
#   eng_variant.sh NAME PATCH     PATCH: a unified diff against the runtime tree (paths a/<rel> b/<rel>, -p1)
# EXTRA_TUS=<regex> EXTRA_DEFS="-D..." also rebuild the build's other TUs whose source path matches (e.g. the
# lifted SPU programs in generated_spu/, spujobs/, flashpic/) against the variant's headers, with EXTRA_DEFS.
# Result: $ENG_HOME/var/NAME/MyGameRecomp (ENG_HOME default ~/eng; ENG_B4S, ENG_ORIG, ENG_BUILD: the base tree). Only .c/.cpp files and headers that no lifted chunk includes may change
# (a header change recompiles the runtime TUs that include it; the lift itself is reused as built).
set -e
N=$1; P=$2; E=${ENG_HOME:-$HOME/eng}; B=${ENG_B4S:-$HOME/b4s}; ORIG=${ENG_ORIG:-$B/ps3recomp}; BD=${ENG_BUILD:-$B/build-linux}
V=$E/var/$N; rm -rf $V; mkdir -p $V/obj
if [ -d "$P" ]; then cp -a "$P" $V/src          # PATCH may also be a ready variant source tree
else cp -a $E/src $V/src; ( cd $V/src && patch -p1 --no-backup-if-mismatch < "$P" ); fi
CMDS=$E/build_cmds.txt
changed=$(cd $V/src && diff -rq $ORIG . | awk '/^Files/{print $2}' | sed "s#^$ORIG/##")
echo "changed: $changed"
tus=""
for f in $changed; do
  case "$f" in
    *.c|*.cpp) tus="$tus $f";;
    *.h) b=$(basename $f)
         for t in $(cd $V/src && grep -rl --include=*.c --include=*.cpp "include.*[\"/]$b\"" runtime libs); do tus="$tus $t"; done;;
  esac
done
tus=$(echo $tus | tr ' ' '\n' | sort -u)
cp $BD/ps3recomp_sdk/libps3recomp_runtime.a $V/libps3recomp_runtime.a
LINK=$(tail -1 $CMDS)
if [ -n "$EXTRA_TUS" ]; then
  grep -- " -c " $CMDS | grep -E -- "-c [^ ]*($EXTRA_TUS)" | while read -r line; do
    src=$(echo "$line" | grep -o -- "-c [^ ]*" | cut -c4-)
    obj=$(echo "$line" | grep -o -- "-o [^ ]*" | cut -c4-)
    out=$V/obj/x_$(echo $obj | tr '/' '_')
    cmd=$(echo "$line" | sed -e "s# -o [^ ]*# -o $out#" -e "s#-I$ORIG/#-I$V/src/#g" -e "s# -MD -MT [^ ]* -MF [^ ]*##" -e "s# -c # $EXTRA_DEFS -c #")
    echo "cc+ $src"; ( cd $BD && eval "$cmd" ) || exit 1
    echo "$obj $out" >> $V/extra_objs.txt
  done
  [ -f $V/extra_objs.txt ] && while read -r obj out; do LINK=$(echo "$LINK" | sed "s# $obj # $out #"); done < $V/extra_objs.txt
fi
for t in $tus; do
  line=$(grep -F -- "-c $ORIG/$t" $CMDS | head -1)
  [ -n "$line" ] || { echo "skip $t (not in this build)"; continue; }
  obj=$(echo "$line" | grep -o -- "-o [^ ]*" | cut -c4-)
  out=$V/obj/$(basename $obj)
  cmd=$(echo "$line" | sed -e "s# -o [^ ]*# -o $out#" -e "s#-c $ORIG/$t#-c $V/src/$t#" -e "s#-I$ORIG/#-I$V/src/#g" -e "s# -MD -MT [^ ]* -MF [^ ]*##")
  echo "cc $t"; ( cd $BD && eval "$cmd" )
  if ar t $V/libps3recomp_runtime.a | grep -qx "$(basename $obj)"; then ar r $V/libps3recomp_runtime.a $out
  else LINK=$(echo "$LINK" | sed "s# $obj # $out #"); fi
done
LINK=$(echo "$LINK" | sed -e "s#ps3recomp_sdk/libps3recomp_runtime.a#$V/libps3recomp_runtime.a#g" -e "s# -o MyGameRecomp # -o $V/MyGameRecomp #")
echo "link"; ( cd $BD && eval "${LINK#: && }" ) 2>&1 | tail -3
ls -la $V/MyGameRecomp && md5sum $V/MyGameRecomp
