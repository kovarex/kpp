#!/bin/bash
# noisediff.sh KBIN CASEDIR...: each case replayed through one server (no verify), its last step built from scratch, and the
# definitions compared (irdefs.py), whatever module each is in.
K=$1; shift
for d in "$@"; do
  KBIN=$K VERIFY=0 RUN=1 LINES=2 timeout 600 python3 /tmp/icx/fuzz/replay.py $d > /tmp/icx/cg/nd-replay.log 2>&1
  last=$(ls $d/step*.kpp | sort -V | tail -1)
  rm -rf $d/scr && mkdir -p $d/scr && cp $last $d/scr/main.kpp
  (cd $d/scr && TMPDIR=/tmp/icx/tmp-spec KPP_CLANG=/usr/bin/clang-19 $K --quiet --exe $d/scr/main.out main.kpp > /dev/null 2>&1)
  echo "== $(basename $d) ($(basename $last)): $(grep -c 'exit 0' /tmp/icx/cg/nd-replay.log) builds ok"
  python3 /tmp/icx/tools/irdefs.py $d/replay/main.out $d/scr/main.out | head -8
done
