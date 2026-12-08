#!/bin/bash
# One heavy job: build the PR branch's kpp (pr/) and run the cases named (cppinput.py --only CASES, into
# cppin-case/), then iter.sh NAME (the working branch's build, OpenSSL's Linux conversion and kpp check):
# job-case-iter.sh NAME CASES
set -u
W=/home/kovarex/threads/openssl/work
$W/scripts/build-kpp.sh /home/kovarex/threads/openssl/pr || exit 1
/home/kovarex/threads/openssl/pr/compiler/build/kpp --version | head -1
python3 -I $W/scripts/cppinput.py /home/kovarex/threads/openssl/pr/compiler/build/kpp /home/kovarex/threads/openssl/pr/compiler/tests $W/cppin-case --jobs 8 --only "$2" | cut -c1-600
$W/scripts/iter.sh "$1"
