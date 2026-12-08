import re, sys, collections
c = collections.Counter()
for line in open(sys.argv[1], encoding='utf-8', errors='replace'):
    m = re.search(r': (error: .*)$', line)
    if not m:
        continue
    t = m.group(1)
    t = re.sub(r"'[^']*'", "'X'", t)
    t = re.sub(r'\(at [^)]*\)', '(at ..)', t)
    t = re.sub(r'\d+', 'N', t)
    c[t] += 1
for t, n in c.most_common(int(sys.argv[2]) if len(sys.argv) > 2 else 60):
    print('%7d %s' % (n, t[:260]))
