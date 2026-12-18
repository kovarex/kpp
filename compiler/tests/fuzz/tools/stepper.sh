#!/bin/bash
# stepper.sh DIR N "KARGS" [VSTEPS] [REVERIFY]: DIR/stepK/*.kpp built by one compile server (TMPDIR DIR/rt), steps 1..N,
# --verify-incremental at the steps listed in VSTEPS (e.g. "1,2,3"), each step's written files copied to DIR/snapK.
# NO_VERSIONS=1: the earlier objects dropped before each build, so that every module compiled writes its .ll.
# REVERIFY=1: step N built again with --verify-incremental (a replay, then a build from scratch in the server over the
# same paths), its files copied to DIR/snapNv: snapN against snapNv is the kept build against the server's scratch one.
D=$1; N=$2; A=$3; V=",${4:-},"; R=${5:-0}; K=${KBIN:-/home/user/wt-qc/compiler/build/kpp-ov4}
cd $D && rm -rf rt work snap* && mkdir -p rt work/src
run() { TMPDIR=$D/rt KPP_CLANG=/usr/bin/clang-19 $K --server $1 $A --quiet --exe work/main.out work/src 2>&1 | grep -v 'cannot find\|linker command' | head -5; }
for s in $(seq 1 $N); do
  for f in step$s/*.kpp; do cmp -s $f work/src/$(basename $f) || cp $f work/src/; done
  for f in work/src/*.kpp; do [ -f step$s/$(basename $f) ] || rm $f; done
  [ "${NO_VERSIONS:-0}" = 1 ] && rm -rf work/main.out.versions
  vv=""; case "$V" in *,$s,*) vv=--verify-incremental;; esac
  run "$vv"
  mkdir snap$s && cp work/main.out.*.ll work/main.out.*.hash snap$s/ 2>/dev/null
done
if [ "$R" = 1 ]; then [ "${NO_VERSIONS:-0}" = 1 ] && rm -rf work/main.out.versions; run --verify-incremental; mkdir snap${N}v && cp work/main.out.*.ll work/main.out.*.hash snap${N}v/ 2>/dev/null; fi
TMPDIR=$D/rt $K --stop-server $A --quiet --exe work/main.out work/src >/dev/null 2>&1
grep -h -E 'build [0-9]+: (not incremental|codegen in full|incremental:|codegen:|--verify)' rt/kpp-server-*/*.log | grep -v 'read the sources' | cut -c25-300
