#!/bin/bash
# reall.sh KBIN KARGS DIR...: each finding directory replayed with KBIN (verify on; replay.py for step*.kpp, replaym.py for
# step*/), one line per case: its first verify failure, a build that ended without one, NO SERVER, or PASS
K=$1; A=$2; shift 2
for d in "$@"; do
  if ls $d/step1.kpp >/dev/null 2>&1; then s=replay.py; else s=replaym.py; fi
  r=$(KBIN=$K KARGS="$A" python3 /tmp/icx/fuzz/$s $d 2>&1 | grep -m1 "verify-incremental\|ended without\|NO SERVER" | cut -c1-170)
  echo "$(basename $d): ${r:-PASS}"
done
