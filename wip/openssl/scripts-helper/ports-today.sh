#!/bin/bash
# kpp-zlib's and kpp-minizip's conversions by one compiler (tools/ports/convert.py, --target linux: every platform's
# conversion, the passes and checks built for Linux), each compared byte for byte with the port's committed src/:
# ports-today.sh KPP CONVERT_PY OUT
set -u
kpp=$1; convert=$2; out=$3
P=${PORTS:-/home/kovarex/threads/openssl/work/ports}
rm -rf $out; mkdir -p $out
status=0
for port in zlib minizip; do
  python3 -I $convert $P/kpp-$port --kpp $kpp --target linux --out $out/$port --work $out/work-$port > $out/$port.txt 2>&1
  code=$?
  echo "$port: exit $code: $(tail -1 $out/$port.txt)"
  [ $code = 0 ] || { status=1; grep -e "error" $out/$port.txt | head -20; continue; }
  if diff -r $P/kpp-$port/src $out/$port > $out/$port-vs-src.diff; then echo "$port: the same bytes as the committed src/"; else echo "$port: differs from the committed src/ ($(wc -l < $out/$port-vs-src.diff) diff lines)"; fi
done
exit $status
