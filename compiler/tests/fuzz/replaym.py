#!/usr/bin/env python3
# replaym.py DIR [N]: a split fuzz finding's steps (DIR/step1/*.kpp ...) built again by one compile server of KBIN with
# --verify-incremental (VERIFY=0: without), the program in DIR/replay/src; RUN=1 runs each build's program.
import glob, os, re, shutil, subprocess, sys
K = os.environ['KBIN']; D = sys.argv[1]; N = int(sys.argv[2]) if len(sys.argv) > 2 else 99
steps = sorted((p for p in glob.glob(os.path.join(D, 'step*')) if os.path.isdir(p)), key=lambda p: int(re.search(r'step(\d+)$', p).group(1)))[:N]
work = os.path.join(D, 'replay'); shutil.rmtree(work, ignore_errors=True); os.makedirs(work)
src = os.path.join(work, 'src'); os.makedirs(src)
# (a short TMPDIR: the server's socket path must fit sun_path's 108 bytes, else no server is reached and the client builds
# in-process, which verifies nothing: a long DIR's findings all 'passed' until 2026-12-13)
import hashlib
tmp = '/tmp/icx/rt/' + hashlib.md5(os.path.abspath(D).encode()).hexdigest()[:10]; shutil.rmtree(tmp, ignore_errors=True); os.makedirs(tmp)
env = dict(os.environ, TMPDIR=tmp, KPP_CLANG='/usr/bin/clang-19')
exe = os.path.join(work, 'main.out')
args = os.environ.get('KARGS', '').split() + ['--quiet', '--exe', exe, src]
verify = ['--verify-incremental'] if os.environ.get('VERIFY', '1') == '1' else []
verifySteps = os.environ.get('VERIFY_STEPS')  # (only these steps verified, e.g. '3' or '2,3')
try:
    for s in steps:
        for f in sorted(glob.glob(os.path.join(s, '*.kpp'))):
            t = open(f, encoding='utf-8').read()
            p = os.path.join(src, os.path.basename(f))
            if not os.path.exists(p) or open(p, encoding='utf-8').read() != t:
                open(p, 'w', encoding='utf-8', newline='\n').write(t)
        # NO_VERSIONS=1: the build's earlier objects dropped before each step, so that each module whose text changed is
        # compiled and its IR file written: an undo took the earlier object back and left the IR file of the step before it,
        # which the noise check then compared (seed 131's templates.static_constexpr_member_in_instantiation, 2026-12-14)
        if os.environ.get('NO_VERSIONS') == '1':
            shutil.rmtree(exe + '.versions', ignore_errors=True)
        v = verify if not verifySteps or re.search(r'step(\d+)$', s).group(1) in verifySteps.split(',') else []
        extra = ['--check'] if os.environ.get('CHECK_STEPS') and re.search(r'step(\d+)$', s).group(1) in os.environ['CHECK_STEPS'].split(',') else []
        c = subprocess.run([K, '--server', *v, *extra, *args], env=env, capture_output=True, text=True, errors='replace', timeout=300)
        out = (c.stdout + c.stderr).strip().splitlines()
        print(f'== {os.path.basename(s)}: exit {c.returncode}')
        if 'no compile server could be reached' in c.stdout + c.stderr:
            print('    NO SERVER: nothing verified')
        for l in out[:int(os.environ.get('LINES', '12'))]:
            print('   ', l.replace(src + '/', '')[:300])
        if os.environ.get('RUN') and c.returncode == 0:
            r = subprocess.run([exe], capture_output=True, text=True, errors='replace', timeout=60)
            print('    run:', r.stdout.strip()[:200].replace('\n', ' | '), 'exit', r.returncode)
finally:
    subprocess.run([K, '--stop-server', *args], env=env, capture_output=True, timeout=60)
for lf in glob.glob(os.path.join(tmp, 'kpp-server-*', '*.log')):
    for l in open(lf, errors='replace'):
        if re.search(r'build \d+: (not incremental|codegen in full|incremental:|codegen:)', l):
            print('  log:', l.rstrip()[24:300].replace(src + '/', ''))
