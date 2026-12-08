#!/bin/bash
# ports-today.sh with two compilers: master's (0.2.2299 and this thread's two fixes) and the release 0.2.2294.
set -u
S=/home/kovarex/threads/openssl/work/scripts
C=/home/kovarex/threads/openssl/pr/tools/ports/convert.py
echo "== master (pr build)"; $S/ports-today.sh /home/kovarex/threads/openssl/pr/compiler/build/kpp $C /home/kovarex/threads/openssl/work/ports-today; a=$?
echo "== release 0.2.2294"; $S/ports-today.sh /home/kovarex/.local/bin/kpp $C /home/kovarex/threads/openssl/work/ports-2294; b=$?
for p in zlib minizip; do
  if diff -r /home/kovarex/threads/openssl/work/ports-today/$p /home/kovarex/threads/openssl/work/ports-2294/$p > /dev/null; then echo "$p: master's and 0.2.2294's conversions are the same bytes"; else echo "$p: master's and 0.2.2294's conversions differ"; fi
done
exit $((a | b))
