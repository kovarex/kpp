#!/usr/bin/env python3
# defdiff.py KEPT_DIR FRESH_DIR: the functions and globals defined across each side's .ll modules (a body per name;
# weak/linkonce definitions may repeat: the first kept), and the names defined on one side only or with other bodies.
import glob, re, sys, os
def defs(d):
    out = {}
    for f in sorted(glob.glob(os.path.join(d, '*.ll'))):
        text = open(f, errors='replace').read()
        text = re.sub(r'/tmp/icx/\S*?/(replay|mf)/', 'X/', text)
        for m in re.finditer(r'^define [^@]*@("[^"]+"|[\w.$]+)\(.*?^}', text, re.M | re.S):
            body = re.sub(r'!dbg !\d+', '', m.group(0))
            out.setdefault(m.group(1), (os.path.basename(f), body))
        for m in re.finditer(r'^@("[^"]+"|[\w.$]+) = (?!external)(.*)$', text, re.M):
            out.setdefault('@' + m.group(1), (os.path.basename(f), m.group(2)))
    return out
k, f = defs(sys.argv[1]), defs(sys.argv[2])
for n in sorted(set(k) - set(f)): print('server only:', n[:150], k[n][0])
for n in sorted(set(f) - set(k)): print('scratch only:', n[:150], f[n][0])
for n in sorted(set(k) & set(f)):
    if k[n][1] != f[n][1]:
        print('differs:', n[:150], k[n][0], f[n][0])
