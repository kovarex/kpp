#!/usr/bin/env python3
# replay.py DIR [N]: the fuzz finding's steps (DIR/step1.kpp ...) built again by one compile server of KBIN with
# --verify-incremental (VERIFY=0: without), its log kept in DIR/replay-tmp. N: only the first N steps.
import glob, os, re, shutil, subprocess, sys
K = os.environ['KBIN']; D = sys.argv[1]; N = int(sys.argv[2]) if len(sys.argv) > 2 else 99
steps = sorted(glob.glob(os.path.join(D, 'step*.kpp')), key=lambda p: int(re.search(r'step(\d+)', p).group(1)))[:N]
work = os.path.join(D, 'replay'); shutil.rmtree(work, ignore_errors=True); os.makedirs(work)
# (a short TMPDIR: the server's socket path must fit sun_path's 108 bytes, else no server is reached and the client builds
# in-process, which verifies nothing: a long DIR's findings all 'passed' until 2026-12-13)
import hashlib
tmp = '/tmp/icx/rt/' + hashlib.md5(os.path.abspath(D).encode()).hexdigest()[:10]; shutil.rmtree(tmp, ignore_errors=True); os.makedirs(tmp)
env = dict(os.environ, TMPDIR=tmp, KPP_CLANG='/usr/bin/clang-19')
src = os.path.join(work, 'main.kpp'); exe = os.path.join(work, 'main.out')
args = os.environ.get('KARGS', '').split() + ['--quiet', '--exe', exe, src]
verify = ['--verify-incremental'] if os.environ.get('VERIFY', '1') == '1' else []
try:
    for s in steps:
        shutil.copy(s, src)
        c = subprocess.run([K, '--server', *verify, *args], env=env, capture_output=True, text=True, errors='replace', timeout=300)
        out = (c.stdout + c.stderr).strip().splitlines()
        print(f'== {os.path.basename(s)}: exit {c.returncode}')
        if 'no compile server could be reached' in c.stdout + c.stderr:
            print('    NO SERVER: nothing verified')
        for l in out[:int(os.environ.get('LINES', '12'))]:
            print('   ', l.replace(work + '/', '')[:300])
        if os.environ.get('RUN') and c.returncode == 0:
            r = subprocess.run([exe], capture_output=True, text=True, errors='replace', timeout=60)
            print('    run:', r.stdout.strip()[:200].replace('\n', ' | '), 'exit', r.returncode)
finally:
    subprocess.run([K, '--stop-server', *args], env=env, capture_output=True, timeout=60)
for lf in glob.glob(os.path.join(tmp, 'kpp-server-*', '*.log')):
    for l in open(lf, errors='replace'):
        if re.search(r'build \d+: (not incremental|codegen in full|incremental:|codegen:)', l):
            print('  log:', l.rstrip()[24:300].replace(work + '/', ''))
