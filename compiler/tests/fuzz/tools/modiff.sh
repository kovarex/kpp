#!/bin/bash
# modiff.sh DIR [N]: DIR's steps through one server of KBIN without --verify-incremental (up to step N), then
# the last step built from scratch; prints the modules whose IR differs (server's > lines, scratch's < lines).
D=${1:?}; N=${2:-99}; K=${KBIN:?}
VERIFY=0 KBIN=$K timeout 600 python3 /tmp/icx/fuzz/replay.py $D $N > /dev/null 2>&1
last=$(ls $D/step*.kpp | sed 's/.*step\([0-9]*\).kpp/\1/' | sort -n | awk -v n=$N '$1 <= n' | tail -1)
rm -rf $D/mk $D/mf && mkdir -p $D/mk $D/mf
cp $D/replay/main.out.*.ll $D/mk/ 2>/dev/null
cp -p $D/replay/* $D/mf/ 2>/dev/null; rm -f $D/mf/main.out.*.ll $D/mf/main.out.*.o $D/mf/main.out.*.hash
cp $D/step$last.kpp $D/mf/main.kpp
(cd $D/mf && TMPDIR=$D/mf KPP_CLANG=/usr/bin/clang-19 $K --quiet --exe $D/mf/main.out $D/mf/main.kpp > $D/mf/build.log 2>&1)
echo "step $last: server $(ls $D/mk | wc -l) modules, scratch $(ls $D/mf/main.out.*.ll 2>/dev/null | wc -l)"
for f in $D/mk/*.ll; do b=$(basename $f); [ -f $D/mf/$b ] || { echo "== $b: only the server's"; continue; }
  if ! diff -q <(sed "s#$D/mf#X#g" $D/mf/$b) <(sed "s#$D/replay#X#g" $f) > /dev/null; then echo "== $b differs"; diff <(sed "s#$D/mf#X#g" $D/mf/$b) <(sed "s#$D/replay#X#g" $f) | head -${LINES:-30}; fi; done
for f in $D/mf/main.out.*.ll; do b=$(basename $f); [ -f $D/mk/$b ] || echo "== $b: only scratch's"; done
