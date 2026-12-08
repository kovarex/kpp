# The names any translation unit of OpenSSL's C build defines (clang -dM -E of each object's source with its flags):
# python3 -I dm-union.py OBJS.json BUILDDIR OUT
import json, subprocess, sys, concurrent.futures, os
objs = json.load(open(sys.argv[1])); build = sys.argv[2]
def run(item):
    o, v = item
    cmd = ['/usr/bin/clang-19', '-dM', '-E', '-O2', '-pthread', '-m64'] + v['inc'] + v['def'] + [v['src']]
    r = subprocess.run(cmd, cwd=build, capture_output=True, text=True)
    if r.returncode != 0:
        return o, None, r.stderr[:300]
    return o, {l.split()[1].split('(')[0] for l in r.stdout.splitlines() if l.startswith('#define ')}, None
names = set(); failed = 0
with concurrent.futures.ThreadPoolExecutor(8) as ex:
    for o, got, err in ex.map(run, objs.items()):
        if got is None:
            failed += 1; print('failed', o, err, file=sys.stderr)
        else:
            names |= got
open(sys.argv[3], 'w').write('\n'.join(sorted(names)) + '\n')
print(len(names), 'names,', failed, 'failed')
