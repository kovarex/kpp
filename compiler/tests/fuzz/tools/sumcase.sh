#!/bin/bash
# usage: sumcase.sh KBIN DIR...  -> one line per case: steps' exit codes and whether verify reported a difference
K=$1; shift
for d in "$@"; do
  rm -rf $d/replay $d/replay-tmp
  out=$(KBIN=$K VERIFY=1 RUN=1 LINES=20 timeout 600 python3 /tmp/icx/fuzz/replay.py $d 2>&1)
  codes=$(echo "$out" | grep -oE "^== step[0-9]+\.kpp: exit [0-9]+" | awk '{print $4}' | tr '\n' ' ')
  bad=$(echo "$out" | grep -c "verify-incremental")
  runs=$(echo "$out" | grep -E "^    run:" | sed 's/^ *run: //' | tr '\n' '|' | cut -c1-120)
  echo "$(basename $d): exits [$codes] verify-diffs=$bad runs=$runs"
done
