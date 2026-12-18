#!/bin/bash
# retriagem.sh OUT KBIN [KARGS] [TAG]: each FINDING of a multi-file fuzz log (fuzzm.py) replayed with KBIN (verify on)
# from a copy in /tmp/icx/fz/TAG/NAME (default tag d71), one line per case
OUT=$1; K=$2; A=$3; T=${4:-d71}
for w in $(grep "^FINDING" $OUT/s*.log | awk '{print $2}'); do
  d=/tmp/icx/fz/$T/$w; rm -rf $d; mkdir -p $d
  for s in $OUT/w/$w/step*/; do mkdir -p $d/$(basename $s); cp $s/*.kpp $d/$(basename $s)/; done
  r=$(KBIN=$K KARGS="$A" python3 /tmp/icx/fuzz/replaym.py $d 2>&1 | grep -m1 "verify-incremental\|ended without" | cut -c1-200)
  echo "$w: ${r:-PASS}"
done
