#!/usr/bin/env python3
# For each C build object whose TU includes HEADER: whether PROVIDER was included before HEADER's first include,
# from clang -H (the include tree, in order). include-order.py HEADER PROVIDER [JOBS]
import json, subprocess, sys, os, concurrent.futures
header, provider = sys.argv[1], sys.argv[2]
jobs = int(sys.argv[3]) if len(sys.argv) > 3 else 8
build = '/home/kovarex/threads/openssl/work/openssl-c/linux'
objs = json.load(open('/home/kovarex/threads/openssl/work/openssl-c/linux-objs.json'))
def run(item):
    obj, o = item
    cmd = ['clang', '-H', '-fsyntax-only', '-w'] + o['inc'] + o['def'] + [o['src']]
    r = subprocess.run(cmd, cwd=build, capture_output=True, text=True)
    order = [l.lstrip('. ').strip() for l in r.stderr.splitlines() if l.startswith('.')]
    hi = next((i for i, p in enumerate(order) if p.endswith('/' + header)), None)
    if hi is None:
        return None
    pi = next((i for i, p in enumerate(order) if p.endswith('/' + provider)), None)
    return (o['src'].split('openssl-3.5.10/')[1], pi is not None and pi < hi)
with concurrent.futures.ThreadPoolExecutor(jobs) as ex:
    results = [r for r in ex.map(run, objs.items()) if r]
before = sorted(set(s for s, b in results if b)); after = sorted(set(s for s, b in results if not b))
print(f"{len(results)} objects include {header}: {provider} before it in {len(before)} sources, not in {len(after)}")
for s in after:
    print("  without:", s)
