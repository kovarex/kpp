#!/bin/bash
# One heavy job: the working branch's build (kpp/), the converter repros with it (repros.sh), then iter.sh NAME and
# convert.py's passes (job-iter-passes.sh NAME): job-repros-iter.sh NAME
set -u
W=/home/kovarex/threads/openssl/work
$W/scripts/build-kpp.sh /home/kovarex/threads/openssl/kpp || exit 1
$W/scripts/repros.sh /home/kovarex/threads/openssl/kpp/compiler/build/kpp > $W/repros-$1.txt 2>&1
echo "repros: $(grep -c '^== ' $W/repros-$1.txt) run"
$W/scripts/job-iter-passes.sh "$1"
