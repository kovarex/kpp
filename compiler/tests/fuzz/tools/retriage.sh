#!/bin/bash
# retriage.sh OUT KBIN [KARGS]: each FINDING of OUT's fuzz log replayed with KBIN (verify on), one line per case
OUT=$1; K=$2; A=$3
for w in $(grep "^FINDING" $OUT/s*.log | awk '{print $2}'); do
  d=/tmp/icx/fz/d67/$w; rm -rf $d; mkdir -p $d; cp $OUT/w/$w/step*.kpp $d/ 2>/dev/null || { echo "$w: no steps"; continue; }
  r=$(KBIN=$K KARGS="$A" python3 /tmp/icx/fuzz/replay.py $d 2>&1 | grep -m1 "verify-incremental\|ended without" | cut -c1-160)
  echo "$w: ${r:-PASS}"
done
