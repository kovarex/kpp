#!/bin/bash
# The Linux conversion, its merge and kpp's check: conv-check.sh NAME (writes work/conv/NAME, NAME-final, NAME-check.txt)
set -u
K=${KPP:-/home/kovarex/threads/openssl/kpp/compiler/build/kpp}
name=${1:-out-linux}
cd /home/kovarex/threads/openssl/work/conv
/home/kovarex/threads/openssl/work/scripts/conv-linux.sh $name
rm -rf $name-final
$K --convert-merge $name $name $name-final > $name-merge.txt 2>&1 || { echo "merge failed"; tail -5 $name-merge.txt; exit 1; }
mkdir -p /home/kovarex/threads/openssl/work/check && cd /home/kovarex/threads/openssl/work/check
$K --target linux --ext .kpp --errors 0 --check --library-root openssl /home/kovarex/threads/openssl/work/conv/$name-final/libraries/openssl > /home/kovarex/threads/openssl/work/conv/$name-check.txt 2>&1
echo "check exit $?"
grep -c ': error:' /home/kovarex/threads/openssl/work/conv/$name-check.txt
