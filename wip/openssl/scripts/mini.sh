#!/bin/bash
# A small C library's conversion with the OpenSSL recipe's command: mini.sh [OUT]
cd /home/user/work/mini
K=${KPP:-/home/user/kpp/compiler/build/kpp}; P=/home/user/kpp/tools/ports
out=${1:-out}
rm -rf $out
srcs=$(cd base && find libraries -name "*.c" -o -name "*.h" | sed 's|^|base/|')
$K --no-std --quiet --c-sources --convert-marks --overrides cfg --convert-platform linux --convert-predefines $P/linux-predefines.txt --convert $out --convert-base base --ext .c,.h,.hpp $srcs > $out.txt 2>&1
echo "exit $?"; cat $out.txt | head -40
