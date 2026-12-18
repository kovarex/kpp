#!/bin/bash
# check.sh NAME: scratch outputs per step, then the server with verification
N=$(python3 /tmp/icx/en5/mk.py $1); D=/tmp/icx/en5/$1
for s in $(seq 1 $N); do rm -rf $D/scratch && mkdir -p $D/scratch/src && cp $D/step$s/*.kpp $D/scratch/src/ && echo "== scratch step $s: $( (cd $D/scratch && KPP_CLANG=/usr/bin/clang-19 timeout 300 ${KBIN} --quiet --exe main.out src 2>&1 | head -3; [ -x main.out ] && ./main.out) | tr '\n' '|')"; done
NO_VERSIONS=1 timeout 900 /tmp/icx/tools/stepper.sh $D $N "" "$(seq -s, 1 $N)" 0 2>&1 | grep '^\[' 
