#!/bin/bash
# stressreplay.sh DIR ROUNDS [KARGS]: a multi-file finding replayed (replaym.py, verify on) 4 at once, ROUNDS times, from
# copies (/tmp/icx/fz/sr/NAME.J); prints each failing replay's first verify or error line
D=$1; R=$2; A=${3:-}; N=$(basename $D); K=${KBIN:-/home/user/wt-fz59/compiler/build/kpp-sb2}
f=0
for i in $(seq 1 $R); do
  for j in 1 2 3 4; do
    ( C=/tmp/icx/fz/sr/$N.$j; rm -rf $C; mkdir -p $C; cp -r $D/step* $C/
      r=$(KBIN=$K KARGS="$A" python3 /tmp/icx/fuzz/replaym.py $C 2>&1 | grep -m1 'verify-incremental\|ended without')
      [ -n "$r" ] && echo "round $i.$j: $r" | cut -c1-220 ) &
  done
  wait
done
