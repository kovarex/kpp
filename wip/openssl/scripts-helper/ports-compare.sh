#!/bin/bash
# kpp-zlib's and kpp-minizip's conversions (tools/ports/convert.py, --target linux) by two compilers, compared byte for
# byte: ports-compare.sh BASE_KPP NEW_KPP OUT
set -u
base=$1; new=$2; out=$3
P=${PORTS:-/home/kovarex/threads/openssl/work/ports}
C=/home/kovarex/threads/openssl/kpp/tools/ports/convert.py
rm -rf $out; mkdir -p $out
status=0
for port in zlib minizip; do
  for which in base new; do
    k=$base; [ $which = new ] && k=$new
    python3 -I $C $P/kpp-$port --kpp $k --target linux --out $out/$port-$which --work $out/work-$port-$which > $out/$port-$which.txt 2>&1
    echo "$port $which: exit $? $(tail -1 $out/$port-$which.txt)"
  done
  if diff -r $out/$port-base $out/$port-new > $out/$port.diff; then echo "$port: the same"; else echo "$port: DIFFERS ($(wc -l < $out/$port.diff) lines)"; status=1; fi
done
exit $status
