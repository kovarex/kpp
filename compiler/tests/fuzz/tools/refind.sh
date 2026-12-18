#!/bin/bash
# refind.sh SEED SNIPPET(category/name) KARGS KBIN [ENV...]: the fuzz case's steps (VIRTUALMUTS=1 OVERRIDEMUTS=1) replayed through
# one server with --verify-incremental at every step; prints the server log's verify lines and declines.
seed=$1; snip=$2; args=$3; kbin=$4
d=/tmp/icx/rf/$seed-$(echo $snip | tr '/' '.' | cut -c1-40); rm -rf $d; mkdir -p $d
KBIN=$kbin SPEC=/tmp/icx/specvi VIRTUALMUTS=1 OVERRIDEMUTS=1 python3 /tmp/icx/tools/mksteps.py $seed /tmp/icx/specvi/$snip.kpp 6 $d > $d.steps.txt
n=$(tail -1 $d.steps.txt | cut -d' ' -f1)
NO_VERSIONS=1 KBIN=$kbin bash /tmp/icx/tools/stepper.sh $d $n "$args" "$(seq -s, 1 $n)" 0 2>&1 | grep -E "verify-incremental|not incremental|declined|codegen in full" | cut -c1-260
echo "dir $d ($n steps)"
