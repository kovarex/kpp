#!/usr/bin/env python3
# fndiff.py A_PREFIX B_PREFIX NAME...: the unified diff of each named definition (irdefs.py's key, `fn @"..."`) between A and B
import difflib, sys
src = open('/tmp/icx/tools/irdefs.py').read().split('a, b = defs(')[0]
sys.argv, names = sys.argv[:3], sys.argv[3:]
exec(src)
a, b = defs(sys.argv[1]), defs(sys.argv[2])
for k in names:
    print('==', k)
    for l in difflib.unified_diff(a.get(k, '').splitlines(), b.get(k, '').splitlines(), lineterm='', n=0):
        print(l[:330])
