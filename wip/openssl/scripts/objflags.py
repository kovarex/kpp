"""Reads OpenSSL's make log and Makefile: for libcrypto.a's and libssl.a's objects, the source, -I and -D flags.
Prints the distinct flag sets with how many objects use each."""
import re, sys, shlex, collections, json
log, makefile, out = sys.argv[1], sys.argv[2], sys.argv[3]
text = open(makefile).read()
objs = {}
for lib in ('libcrypto.a', 'libssl.a'):
    m = re.search(r'^' + re.escape(lib) + r': (.*?)\n\t', text, re.S | re.M)
    for o in re.findall(r'\S+\.o', m.group(1)):
        objs[o] = lib
cmds = {}
for line in open(log):
    if not line.startswith('clang-19 ') or ' -c ' not in line:
        continue
    args = shlex.split(line)
    o = args[args.index('-o') + 1]
    if o in objs:
        cmds[o] = args
missing = [o for o in objs if o not in cmds]
print('objects', len(objs), 'commands', len(cmds), 'missing', len(missing), missing[:5])
sets = collections.Counter()
info = {}
for o, args in cmds.items():
    inc = tuple(a for a in args if a.startswith('-I'))
    dfs = tuple(a for a in args if a.startswith('-D'))
    src = args[-1]
    sets[(inc, dfs)] += 1
    info[o] = {'lib': objs[o], 'src': src, 'inc': list(inc), 'def': list(dfs)}
for (inc, dfs), n in sets.most_common():
    print(n, ' '.join(inc), '|', ' '.join(dfs))
json.dump(info, open(out, 'w'), indent=1)
