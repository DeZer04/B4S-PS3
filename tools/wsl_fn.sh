#!/bin/bash
# Lifted-function lookup in WSL. calls FN...: callees/branches of each function; body FN [lines]: print its body.
L=$HOME/b4s/lift; IDX=$HOME/b4s/funcidx.txt
mode=$1; shift
loc() { grep -m1 " func_$1\$" $IDX | cut -d' ' -f1; }
if [ "$mode" = body ]; then
  fl=$(loc $1); f=${fl%%:*}; ln=${fl##*:}
  echo "== func_$1 ($fl)"; sed -n "${ln},$((ln+${2:-80}))p" $L/$f
  exit
fi
for fn in "$@"; do
  fl=$(loc $fn); f=${fl%%:*}; ln=${fl##*:}
  end=$(awk -v s=$ln 'NR>s && /^void func_/{print NR; exit}' $L/$f)
  echo "== func_$fn ($fl, $((end-ln)) lines)"
  sed -n "${ln},${end}p" $L/$f | grep -o -E "func_[0-9A-F]{8}\(ctx\)|ps3_indirect_call|lv2_syscall|ps3_hle_call|loc_[0-9A-F]{8}:" | uniq | tr '\n' ' '
  echo
done
