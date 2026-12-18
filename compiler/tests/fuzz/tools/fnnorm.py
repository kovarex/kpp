#!/usr/bin/env python3
# fnnorm.py A_PREFIX B_PREFIX NAME: NAME's definition in A's and B's modules, local value names renumbered by first use, diffed.
import re, glob, sys, difflib
def find(prefix, name):
    for path in glob.glob(prefix + '.*.ll'):
        text = open(path, errors='replace').read()
        for m in re.finditer(r'^define [^@]*(@"[^"]+"|@[\w.$]+)\(.*?^}$', text, re.M | re.S):
            if m.group(1) == name:
                return m.group(0)
    return ""
def norm(t):
    names = {}
    def sub(m):
        k = m.group(0)
        if k not in names:
            names[k] = '%L' + str(len(names))
        return names[k]
    return re.sub(r'%[a-z]+\d+\b', sub, t)
a, b = find(sys.argv[1], sys.argv[3]), find(sys.argv[2], sys.argv[3])
na, nb = norm(a).splitlines(), norm(b).splitlines()
print(len(na), len(nb))
d = list(difflib.unified_diff(na, nb, 'server', 'scratch', lineterm='', n=1))
print(len(d))
print("\n".join(d[:int(sys.argv[4]) if len(sys.argv) > 4 else 60]))
