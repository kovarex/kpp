#!/bin/bash
# One heavy job: iter.sh NAME (the working branch's build, OpenSSL's Linux conversion and kpp check), then
# convert.py's passes over it (passes.py NAME: the nullptr pass's build, which codegen's errors stop): job-iter-passes.sh NAME
set -u
W=/home/kovarex/threads/openssl/work
start=$(date +%s)
$W/scripts/iter.sh "$1" || exit 1
echo "iter: $(( $(date +%s) - start ))s"
start=$(date +%s)
python3 -I $W/scripts/passes.py "$1"
code=$?
echo "passes: exit $code, $(( $(date +%s) - start ))s"
f=$W/passes-$1/null-linux.txt
[ -f $f ] && echo "build errors: $(grep -c ': error:' $f)"
exit $code
