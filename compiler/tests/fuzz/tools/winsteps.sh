#!/bin/bash
# winsteps.sh KBIN TAG [kpp args...]: every step snippet of the spec replayed through a compile server for the given args
# (e.g. --target windows), 4 at a time; prints the snippets with a --verify-incremental failure. Logs in /tmp/icx/ws/TAG/.
K=$1; T=$2; shift 2
export TMPDIR=/tmp/icx/rt KPP_CLANG=/usr/bin/clang-19
O=/tmp/icx/ws/$T; rm -rf $O; mkdir -p $O
cd ${SPECDIR:-/home/user/wt-fz59/compiler/tests/spec}
grep -l "^//--- step" */*.kpp | sort > $O/list.txt
cat $O/list.txt | xargs -P 4 -I{} bash -c 'n=$(echo {} | tr / _); python3 /tmp/icx/tools/stepwin.py {} '"$K"' /tmp/icx/ws/'"$T"'/w-$n '"$*"' > /tmp/icx/ws/'"$T"'/$n.txt 2>&1; rm -rf /tmp/icx/ws/'"$T"'/w-$n'
grep -l "verify-incremental\|NOT-INCREMENTAL" $O/*.txt | sed 's/.*\///' ; echo "$(wc -l < $O/list.txt) snippets"
