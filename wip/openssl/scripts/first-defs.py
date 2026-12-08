# For each name, the file of its first #define in each translation unit of OpenSSL's C build (clang -E -dD), counted:
# python3 -I first-defs.py OBJS.json BUILDDIR NAMESFILE
import json, subprocess, sys, concurrent.futures, re, collections
objs = json.load(open(sys.argv[1])); build = sys.argv[2]
names = set(open(sys.argv[3]).read().split())
marker = re.compile(r'^# \d+ "([^"]*)"')
define = re.compile(r'^#define ([A-Za-z_][A-Za-z_0-9]*)')
def run(item):
    o, v = item
    cmd = ['/usr/bin/clang-19', '-E', '-dD', '-O2', '-pthread', '-m64'] + v['inc'] + v['def'] + [v['src']]
    r = subprocess.run(cmd, cwd=build, capture_output=True, text=True)
    first = {}
    current = ''
    for line in r.stdout.splitlines():
        m = marker.match(line)
        if m:
            current = m.group(1)
            continue
        m = define.match(line)
        if m and m.group(1) in names and m.group(1) not in first:
            first[m.group(1)] = current.split('openssl-3.5.10/')[-1]
    return o, first
table = collections.defaultdict(collections.Counter)
with concurrent.futures.ThreadPoolExecutor(8) as ex:
    for o, first in ex.map(run, objs.items()):
        for n in names:
            table[n][first.get(n, '(undefined)')] += 1
for n in sorted(names):
    print(n, dict(table[n].most_common()))
