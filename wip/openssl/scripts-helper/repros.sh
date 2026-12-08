#!/bin/bash
# The converter repros of this thread (scratchpad/{strmac,twostruct,drv,cond,strfn,twostatic,twod,ownfn,alias}) converted by a kpp: repros.sh KPP
K=$1; S=/tmp/claude-1000/s/738127489641/scratchpad; P=/home/kovarex/threads/openssl/kpp/tools/ports
for r in strmac twostruct drv cond strfn twostatic twod ownfn; do
  o=; [ -d $S/$r/cfg ] && o="--overrides cfg"
  cd $S/$r && rm -rf out && $K --no-std --quiet --c-sources $o --convert out --ext .c,.h in > conv.txt 2>&1; echo "== $r: exit $?"; head -5 conv.txt
  for f in $(find out -name "*.kpp" ! -name c-imports.kpp | sort); do echo "-- $f"; cat $f; done
done
cd $S/alias && rm -rf out && $K --no-std --quiet --c-sources --overrides cfg --convert-platform linux --convert-predefines $P/linux-predefines.txt --convert out --ext .c,.h in > conv.txt 2>&1; echo "== alias: exit $?"; head -5 conv.txt
cat out/in/use.kpp
