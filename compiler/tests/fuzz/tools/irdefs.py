#!/usr/bin/env python3
# irdefs.py A_PREFIX B_PREFIX: the definitions (functions, globals that are not external) of every module A_PREFIX.K.ll against
# B_PREFIX.K.ll's, whatever module each is in (a server's edit pieces move them): those only in one, and those whose text differs.
# A metadata reference (!dbg !N, a variable's !N) is compared by what it says, not its number (numbers are per module, and a
# server's module assembled from pieces numbers them otherwise): a node's kind and its names, lines, columns and file,
# following its scope, inlinedAt, variable and file, so a line that moved compares.
import glob, re, sys
KEEP = ('name', 'linkageName', 'line', 'column', 'scopeLine', 'filename', 'directory', 'tag', 'arg', 'scope', 'inlinedAt',
        'var', 'file', 'expr')
FOLLOW = ('scope', 'inlinedAt', 'var', 'file', 'expr')
def describe(md, n, depth):
    text = md.get(n)
    if text is None:
        return '!?'
    m = re.match(r'(distinct )?(!\w+)\((.*)\)$', text)
    if not m:
        return re.sub(r'!(\d+)', lambda r: describe(md, r.group(1), depth - 1) if depth > 0 else '!_', text)
    kind, body = m.group(2), m.group(3)
    parts = []
    for f in re.finditer(r'(\w+): ("(?:[^"\\]|\\.)*"|![\w.]+\([^)]*\)|[^,]+)', body):
        key, value = f.group(1), f.group(2).strip()
        if key not in KEEP:
            continue
        if re.fullmatch(r'!\d+', value):
            value = describe(md, value[1:], depth - 1) if key in FOLLOW and depth > 0 else '!_'
        parts.append(f'{key}: {value}')
    return kind + '(' + ', '.join(parts) + ')'
def defs(prefix):
    out = {}
    for path in glob.glob(prefix + '.*.ll'):
        text = open(path, errors='replace').read()
        md = {m.group(1): m.group(2) for m in re.finditer(r'^!(\d+) = (?:distinct )?(.*)$', text, re.M)}
        norm = lambda s: re.sub(r'!(\d+)\b', lambda r: describe(md, r.group(1), 4), s) if md else s
        for m in re.finditer(r'^define [^@]*(@"[^"]+"|@[\w.$]+)\(.*?^}$', text, re.M | re.S):
            out['fn ' + m.group(1)] = norm(m.group(0))
        for m in re.finditer(r'^(@"[^"]+"|@[\w.$]+) = (?!external)(.*)$', text, re.M):
            out['gv ' + m.group(1)] = norm(m.group(2))
    return out
a, b = defs(sys.argv[1]), defs(sys.argv[2])
for k in sorted(set(a) | set(b)):
    if k not in b:
        print('only in A:', k)
    elif k not in a:
        print('only in B:', k)
    elif re.sub(r'(weak_odr|linkonce_odr|internal|private)', 'L', a[k]) != re.sub(r'(weak_odr|linkonce_odr|internal|private)', 'L', b[k]):
        print('differs:', k)
