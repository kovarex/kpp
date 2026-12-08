#!/bin/bash
# The OpenSSL recipe's Linux conversion of some sources (all headers + the .c files given): conv-some.sh OUT FILE.c...
cd /home/kovarex/threads/openssl/work/conv
K=${KPP:-/home/kovarex/threads/openssl/kpp/compiler/build/kpp}; P=/home/kovarex/threads/openssl/kpp/tools/ports
out=$1; shift
rm -rf $out
srcs="$(grep -v '^#' cfg/sources.txt | grep '\.h$' | sed "s|^|${BASE:-base}/libraries/openssl/|") $(for f in "$@"; do echo ${BASE:-base}/libraries/openssl/$f; done)"
$K --no-std --quiet --c-sources --convert-marks --overrides ${CFG:-cfg} --convert-platform linux --convert-predefines $P/linux-predefines.txt --convert $out --convert-base ${BASE:-base} --ext .c,.h,.hpp $srcs > $out.txt 2>&1
echo "exit $?"; grep -c "error:" $out.txt
