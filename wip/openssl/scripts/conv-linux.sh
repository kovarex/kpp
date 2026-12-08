#!/bin/bash
# One platform's conversion of the library, as tools/ports/convert.py runs it: conv-linux.sh OUTNAME
cd /home/user/work/conv
K=${KPP:-/home/user/kpp/compiler/build/kpp}; P=/home/user/kpp/tools/ports
out=${1:-out-linux}
rm -rf $out
srcs=$(grep -v '^#' cfg/sources.txt | sed 's|^|base/libraries/openssl/|')
$K --no-std --quiet --c-sources --convert-marks --overrides cfg --convert-platform linux --convert-predefines $P/linux-predefines.txt --convert $out --convert-base base --ext .c,.h,.hpp $srcs > $out.txt 2>&1
echo "exit $?"; tail -1 $out.txt; grep -c "error:" $out.txt
