#!/bin/bash
# scratchrun.sh KBIN DIR N [args]: DIR/stepN's files built from scratch (no server) and run; prints its output.
K=$1; D=$2; N=$3; shift 3
W=$(mktemp -d /tmp/icx/rt/sr.XXXX); mkdir -p $W/src; cp $D/step$N/*.kpp $W/src/
KPP_CLANG=/usr/bin/clang-19 TMPDIR=$W $K "$@" --quiet --exe $W/main.out $W/src > $W/build.txt 2>&1 || { echo "build failed:"; head -5 $W/build.txt; }
[ -x $W/main.out ] && { (cd $W && timeout 20 ./main.out 2>&1 | tr '\n' '|'; echo " exit ${PIPESTATUS[0]}"); }
rm -rf $W
