#!/bin/bash
# One iteration: cppinput of a PR branch's build (pr/), then the working branch's build (kpp/), OpenSSL's Linux
# conversion, merge and kpp check with it: iter.sh NAME [CPPINPUT_OUT] (CPPINPUT_OUT empty: no cppinput run)
set -u
W=/home/kovarex/threads/openssl/work
name=$1; cpp=${2:-}
if [ -n "$cpp" ]; then
  python3 -I $W/scripts/cppinput.py /home/kovarex/threads/openssl/pr/compiler/build/kpp /home/kovarex/threads/openssl/pr/compiler/tests $W/cppin-iter --jobs 24 > $cpp 2>&1
  tail -1 $cpp
fi
$W/scripts/build-kpp.sh /home/kovarex/threads/openssl/kpp || exit 1
/home/kovarex/threads/openssl/kpp/compiler/build/kpp --version | head -1
$W/scripts/conv-check.sh $name
python3 -I $W/scripts/real-errors.py $W/conv/$name-check.txt > $W/conv/$name-real.txt
echo "real errors: $(wc -l < $W/conv/$name-real.txt)"
python3 -I $W/scripts/groups.py $W/conv/$name-real.txt 30
