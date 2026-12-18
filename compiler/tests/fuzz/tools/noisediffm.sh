#!/bin/bash
# noisediffm.sh KBIN CASEDIR...: noisediff.sh for split findings (stepN/ directories): each replayed through one server (no
# verify), its last step built from scratch, and the definitions compared (irdefs.py).
K=$1; shift
for d in "$@"; do
  KBIN=$K VERIFY=0 NO_VERSIONS=1 RUN=1 LINES=2 timeout 600 python3 /tmp/icx/fuzz/replaym.py $d > /tmp/icx/cg/ndm-replay.log 2>&1
  last=$(ls -d $d/step*/ | sort -V | tail -1)
  rm -rf $d/scr && mkdir -p $d/scr/src && cp $last/*.kpp $d/scr/src/
  (cd $d/scr && TMPDIR=/tmp/icx/tmp-spec KPP_CLANG=/usr/bin/clang-19 $K --quiet --exe $d/scr/main.out $d/scr/src > /dev/null 2>&1)
  echo "== $(basename $d) ($(basename $last)): $(grep -c 'exit 0' /tmp/icx/cg/ndm-replay.log) builds ok"
  [ -f $d/replay/main.out ] && [ -f $d/scr/main.out ] && { $d/replay/main.out > $d/out-server.txt 2>&1; $d/scr/main.out > $d/out-scratch.txt 2>&1; cmp -s $d/out-server.txt $d/out-scratch.txt && echo "   same output" || echo "   OUTPUT DIFFERS"; }
  python3 /tmp/icx/tools/irdefs.py $d/replay/main.out $d/scr/main.out | head -8
done
