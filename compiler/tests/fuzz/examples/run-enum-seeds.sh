#!/bin/bash
# enum-focused edit fuzz with the enumerator binary: seeds 301-304
cd /tmp/icx/fuzz
for seed in 301 302 303 304; do
  KBIN=/home/user/wt-qc/compiler/build/kpp-en2 SPEC=/tmp/icx/spec59 OUT=/tmp/icx/fen ENUMMUTS=1 NEWMUTS=1 FOCUS=enum MUTS=6 COUNT=848 JOBS=3 SEED=$seed \
    nice python3 fuzzm.py > /tmp/icx/fen/run-$seed.log 2>&1
done
