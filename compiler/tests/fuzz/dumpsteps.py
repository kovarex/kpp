#!/usr/bin/env python3
# dumpsteps.py SPECPATH SEED MUTS OUTDIR: the fuzzer's steps for one snippet (as fuzzm.py makes them, same env: FILES,
# XMOVE, NEWMUTS) written as OUTDIR/stepN/fI.kpp, for replaym.py.
import os, random, sys, importlib.util
sys.argv, args = sys.argv[:1], sys.argv[1:]
os.environ.setdefault('KBIN', '/bin/true')
spec = importlib.util.spec_from_file_location('fuzzm', '/tmp/icx/fuzz/fuzzm.py')
fz = importlib.util.module_from_spec(spec); spec.loader.exec_module(fz)
path, seed, muts, out = args[0], int(args[1]), int(args[2]), args[3]
rng = random.Random(f'{seed}:{path}:split')
original = fz.split(open(path, encoding='utf-8').read().replace('\r\n', '\n'))
steps = [('original', original)]
texts = original
for k in range(muts):
    what, texts = fz.mutate_one(texts, rng, k)
    if what:
        steps.append((what, texts))
steps.append(('undone', original))
for m, (w, ts) in enumerate(steps):
    d = os.path.join(out, f'step{m + 1}'); os.makedirs(d, exist_ok=True)
    for i, t in enumerate(ts):
        open(os.path.join(d, f'f{i}.kpp'), 'w', encoding='utf-8', newline='\n').write(t)
    print(m + 1, w)
