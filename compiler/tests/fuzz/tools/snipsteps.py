#!/usr/bin/env python3
# snipsteps.py SNIPPET DIR: a server snippet's steps as DIR/stepN/*.kpp (the step's text as main.kpp, each file as named).
import os, re, sys, shutil
text = open(sys.argv[1]).read(); out = sys.argv[2]
for d in os.listdir(out) if os.path.isdir(out) else []:
    if re.match(r'step\d+$', d): shutil.rmtree(os.path.join(out, d))
steps = re.split(r'^//--- step:.*\n', text, flags=re.M)[1:]
for n, s in enumerate(steps, 1):
    d = os.path.join(out, f'step{n}'); os.makedirs(d)
    parts = re.split(r'^//--- file: (.*)\n', s, flags=re.M)
    open(os.path.join(d, 'main.kpp'), 'w').write(parts[0])
    for i in range(1, len(parts), 2):
        open(os.path.join(d, parts[i].strip()), 'w').write(parts[i + 1])
print(len(steps), 'steps')
