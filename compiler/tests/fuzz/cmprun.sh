#!/bin/bash
# cmprun.sh DIR: the steps through one server without verify (RUN=1), then the last step built from scratch in-process; prints both runs
D=$1; K=${KBIN:?}
VERIFY=0 RUN=1 LINES=3 python3 /tmp/icx/fuzz/replay.py $D 2>&1 | grep -E "^== |run:|error" | tail -4
last=$(ls $D/step*.kpp | sort -V | tail -1)
mkdir -p $D/scratch; cp $last $D/scratch/main.kpp
TMPDIR=$D/replay-tmp KPP_CLANG=/usr/bin/clang-19 $K --quiet --exe $D/scratch/main.out $D/scratch/main.kpp 2>&1 | head -3
echo "    scratch run: $($D/scratch/main.out 2>&1 | head -c 400 | tr '\n' '|') exit $?"
