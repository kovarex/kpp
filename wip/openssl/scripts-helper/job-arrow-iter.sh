#!/bin/bash
# One heavy job: build the PR branch's kpp (pr/), run its spec snippets about `->` and the expressions area, then
# job-iter-passes.sh NAME (the working branch's build, OpenSSL's Linux conversion, kpp check and convert.py's passes):
# job-arrow-iter.sh NAME
set -u
W=/home/kovarex/threads/openssl/work
P=/home/kovarex/threads/openssl/pr
$W/scripts/build-kpp.sh $P || exit 1
$P/compiler/build/kpp --version | head -1
cd $P
python3 compiler/tests/spec/run_spec.py --filter arrow --jobs 16 > $W/spec-arrow.txt 2>&1; echo "spec arrow: exit $?"; tail -4 $W/spec-arrow.txt
python3 compiler/tests/spec/run_spec.py --filter expressions/ --jobs 16 > $W/spec-expressions.txt 2>&1; echo "spec expressions: exit $?"; tail -4 $W/spec-expressions.txt
$W/scripts/job-iter-passes.sh "$1"
