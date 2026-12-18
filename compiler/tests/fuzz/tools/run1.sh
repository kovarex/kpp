#!/bin/bash
# run1.sh SNIPPET KBIN: a server snippet's steps through one compile server with --target windows --debug-info, verified at each.
s=$1; name=$(basename $s .kpp); d=/tmp/icx/ws/$(echo $name | md5sum | cut -c1-8); rm -rf $d; mkdir -p $d
n=$(python3 /tmp/icx/tools/snipsteps.py $s $d | cut -d' ' -f1)
steps=$(seq -s, 1 $n)
all=$(KBIN=$2 bash /tmp/icx/tools/stepper.sh $d $n "--target windows --debug-info" "$steps" 0 2>&1); echo "$all" | grep -q "no compile server" && echo "NOSERVER $name"; out=$(echo "$all" | grep -E 'verify-incremental: what|verify-incremental: (exit|stdout|stderr)')
if [ -n "$out" ]; then echo "DIFF $name: $(echo "$out" | head -2 | tr '\n' ' ' | cut -c1-300)"; else echo "ok $name"; rm -rf $d; fi
