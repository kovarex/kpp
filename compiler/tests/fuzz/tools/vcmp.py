#!/usr/bin/env python3
# vcmp.py DIR N: steps 1..N of a split finding (DIR/stepK/*.kpp) through one server of KBIN without --verify-incremental, the
# outputs then copied to DIR/vk (the server's build), then step N built again with --verify-incremental (no change: its
# build from scratch in the same server, the same program pieces) and the outputs copied to DIR/vs. Prints the modules whose
# .hash differ, and for each whose .ll the server's build N wrote (newer than build N-1's end), a diff of the sorted lines.
import glob, os, re, shutil, subprocess, sys, hashlib, time
K = os.environ['KBIN']; D = os.path.abspath(sys.argv[1]); N = int(sys.argv[2])
steps = sorted((p for p in glob.glob(os.path.join(D, 'step*')) if os.path.isdir(p)), key=lambda p: int(re.search(r'step(\d+)$', p).group(1)))[:N]
work = os.path.join(D, 'vw'); shutil.rmtree(work, ignore_errors=True); os.makedirs(work); src = os.path.join(work, 'src'); os.makedirs(src)
tmp = '/tmp/icx/rt/v' + hashlib.md5(D.encode()).hexdigest()[:9]; shutil.rmtree(tmp, ignore_errors=True); os.makedirs(tmp)
env = dict(os.environ, TMPDIR=tmp, KPP_CLANG='/usr/bin/clang-19')
exe = os.path.join(work, 'main.out'); args = os.environ.get('KARGS', '').split() + ['--quiet', '--exe', exe, src]
mark = 0
try:
    for s in steps:
        for f in sorted(glob.glob(os.path.join(s, '*.kpp'))):
            t = open(f, encoding='utf-8').read(); p = os.path.join(src, os.path.basename(f))
            if not os.path.exists(p) or open(p, encoding='utf-8').read() != t:
                open(p, 'w', encoding='utf-8', newline='\n').write(t)
        mark = time.time(); time.sleep(0.05)
        c = subprocess.run([K, '--server', *args], env=env, capture_output=True, text=True, errors='replace', timeout=600)
        print(f'== {os.path.basename(s)}: exit {c.returncode}')
    for name, verify in (('vk', []), ('vs', ['--verify-incremental'])):
        if verify:
            shutil.rmtree(exe + '.versions', ignore_errors=True) # (else the build from scratch takes an earlier object and writes no .ll)
            c = subprocess.run([K, '--server', *verify, *args], env=env, capture_output=True, text=True, errors='replace', timeout=600)
            print('verify:', (c.stdout + c.stderr).strip()[:300])
        out = os.path.join(D, name); shutil.rmtree(out, ignore_errors=True); os.makedirs(out)
        for f in glob.glob(exe + '.*'):
            if os.path.isfile(f):
                shutil.copy2(f, out)
finally:
    subprocess.run([K, '--stop-server', *args], env=env, capture_output=True, timeout=60)
vk, vs = os.path.join(D, 'vk'), os.path.join(D, 'vs')
for h in sorted(glob.glob(os.path.join(vk, '*.hash')), key=lambda p: int(p.split('.')[-2])):
    b = os.path.basename(h); o = os.path.join(vs, b)
    if os.path.exists(o) and open(h, 'rb').read() == open(o, 'rb').read():
        continue
    ll = h[:-5] + '.ll'
    fresh = os.path.exists(ll) and os.path.getmtime(ll) >= mark
    print(f'-- {b} differs ({"written by build N" if fresh else "its .ll is older: taken from the versions"})')
    if fresh and os.path.exists(o[:-5] + '.ll'):
        a = sorted(open(ll, errors='replace').read().splitlines()); bb = sorted(open(o[:-5] + '.ll', errors='replace').read().splitlines())
        import difflib
        for l in list(difflib.unified_diff(a, bb, lineterm='', n=0))[2:40]:
            print('  ', l[:300])
