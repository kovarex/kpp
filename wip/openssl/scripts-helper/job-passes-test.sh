#!/bin/bash
# One heavy job: convert.py's passes over work/conv/NAME-final (passes.py NAME, into work/passes-NAME/src), then the
# trial port (work/port-try, its src linked to that src) built and its tests run: job-passes-test.sh NAME
set -u
W=/home/kovarex/threads/openssl/work
K=/home/kovarex/threads/openssl/kpp/compiler/build/kpp
cd $W
python3 -I $W/scripts/passes.py "$1" $K || exit 1
rm -f $W/port-try/src && ln -s $W/passes-$1/src $W/port-try/src
cd $W/port-try && $K --test > $W/passes-$1/test.txt 2>&1
code=$?
echo "kpp --test exit $code"
tail -30 $W/passes-$1/test.txt
exit $code
