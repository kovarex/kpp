#!/bin/bash
# allcases.sh KBIN DIRS...: each reduction (step*.kpp) replayed through one server with --verify-incremental, its last step built
# from scratch; one line each: the server's last run, the scratch run, build 2's log lines
K=$1; shift
for d in "$@"; do cd $d || continue; for c in */; do c=${c%/}; [ -f $c/step2.kpp ] || continue; rm -rf $c/replay-tmp $c/scratch
  out=$(KBIN=$K VERIFY=1 RUN=1 LINES=3 timeout 300 python3 /tmp/icx/fuzz/replay.py $d/$c 2>&1 | grep -E "run:" | tail -1 | sed 's/ *run: //')
  last=$(ls $c/step*.kpp | sort -V | tail -1); mkdir -p $c/scratch; cp $last $c/scratch/main.kpp
  TMPDIR=$c/replay-tmp KPP_CLANG=/usr/bin/clang-19 $K --quiet --exe $c/scratch/main.out $c/scratch/main.kpp >/dev/null 2>&1
  scr=$($c/scratch/main.out 2>&1 | head -c 200 | tr '\n' '|')
  log=$(grep -hE "build [0-9]+: (incremental: [0-9]+ file|codegen: [0-9]+ module|codegen: rebuildLLVM declined|not incremental)|verify|crashed" $c/replay-tmp/kpp-server-0/*.log 2>/dev/null | grep -v "build 1:" | sed -e 's/^.*\] build \([0-9]*\): /\1:/' -e 's/--verify-incremental: the same as from scratch/V-same/' -e 's/incremental: \([0-9]*\) file(s) changed[^,]*/inc/' | tr '\n' ' ' | cut -c1-260)
  ok=OK; [ "$out" == "${scr%|} exit 0" ] || ok=MISMATCH; echo "$ok $(basename $d)/$c: server[$out] scratch[$scr] :: $log"; done; done
