#!/usr/bin/env python3
# mksteps.py SEED SNIPPET_PATH MUTS OUTDIR: writes the fuzzer's steps (step1..stepN, f0.kpp ...) of one case, as fuzzm.py
# makes them (its per-case rng), so that replaym.py can replay a case that had no finding (its work directory is gone).
import sys, os, random
sys.path.insert(0, '/tmp/icx/fuzz')
import fuzzm
seed, path, muts, out = int(sys.argv[1]), sys.argv[2], int(sys.argv[3]), sys.argv[4]
rng = random.Random(f'{seed}:{path}:split')
original = fuzzm.split(open(path, encoding='utf-8').read().replace('\r\n', '\n'))
steps = [('original', original)]
texts = original
for k in range(muts):
    what, texts = fuzzm.mutate_one(texts, rng, k)
    if what:
        steps.append((what, texts))
steps.append(('undone', original))
for m, (w, ts) in enumerate(steps):
    d = os.path.join(out, f'step{m + 1}')
    os.makedirs(d, exist_ok=True)
    for i, t in enumerate(ts):
        with open(os.path.join(d, f'f{i}.kpp'), 'w', encoding='utf-8', newline='\n') as f:
            f.write(t)
    print(m + 1, w)
