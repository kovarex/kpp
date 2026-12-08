#!/bin/bash
# Builds the converter fix (pr/, branch claude/convert-unreached-if-names), runs cppinput (Linux port) with it, and
# converts kpp-minizip with kpp's own recipe's undefined.txt (master's, without iowin32.c's three names).
set -u
W=/home/kovarex/threads/openssl/work
PR=/home/kovarex/threads/openssl/pr
$W/scripts/build-kpp.sh $PR || exit 1
$PR/compiler/build/kpp --version | head -1
python3 -I $W/scripts/cppinput.py $PR/compiler/build/kpp $PR/compiler/tests $W/cppin-unreached --jobs 24 > $W/cppinput-unreached.txt 2>&1
tail -1 $W/cppinput-unreached.txt
diff <(grep -v -e "^cppinput:" $W/cppinput-new.txt | cut -d: -f1) <(grep -v -e "^cppinput:" $W/cppinput-unreached.txt | cut -d: -f1)
# kpp-minizip with master's own list
rm -rf $W/ports-master-list; mkdir -p $W/ports-master-list
cp -r $W/ports/kpp-zlib $W/ports/kpp-minizip $W/ports-master-list/
(cd /home/kovarex/threads/openssl/kpp && git show origin/master:programs/factorio/c-libraries/minizip/undefined.txt) > $W/ports-master-list/kpp-minizip/convert/undefined.txt
PORTS=$W/ports-master-list $W/scripts/ports-today.sh $PR/compiler/build/kpp $PR/tools/ports/convert.py $W/ports-unreached
for p in zlib minizip; do
  if diff -r $W/ports-today/$p $W/ports-unreached/$p > /dev/null; then echo "$p: the same bytes as before the fix (ports-today)"; else echo "$p: DIFFERS from before the fix"; fi
done
