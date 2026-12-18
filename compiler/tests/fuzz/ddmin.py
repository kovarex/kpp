#!/usr/bin/env python3
# ddmin.py IN OUT: reduce IN's lines so that the program built by one compile server (KBIN), then built again with a comment
# line put on top (a line shift and nothing else), runs differently from its first build (exit code or output).
import os, shutil, subprocess, sys, tempfile
K = os.environ['KBIN']
lines = open(sys.argv[1]).read().split('\n')
checks = 0
def interesting(ls):
    global checks; checks += 1
    d = tempfile.mkdtemp(prefix='dd', dir='/tmp/icx/fz')
    env = dict(os.environ, TMPDIR=d, KPP_CLANG='/usr/bin/clang-19')
    src = os.path.join(d, 'main.kpp'); exe = os.path.join(d, 'm.out')
    args = ['--quiet', '--exe', exe, src]
    try:
        runs = []
        for text in ('\n'.join(ls), '// shifted\n' + '\n'.join(ls)):
            open(src, 'w').write(text)
            c = subprocess.run([K, '--server', *args], env=env, capture_output=True, text=True, errors='replace', timeout=120)
            if c.returncode != 0:
                return False
            r = subprocess.run([exe], capture_output=True, text=True, errors='replace', timeout=30)
            runs.append((r.returncode, r.stdout))
        return runs[0][0] == 0 and runs[0] != runs[1]
    except subprocess.TimeoutExpired:
        return False
    finally:
        subprocess.run([K, '--stop-server', *args], env=env, capture_output=True, timeout=60)
        shutil.rmtree(d, ignore_errors=True)
assert interesting(lines), 'not interesting to begin with'
n = 2
while len(lines) >= 2:
    chunk = max(1, len(lines) // n)
    removed = False
    for start in range(0, len(lines), chunk):
        trial = lines[:start] + lines[start + chunk:]
        if trial and interesting(trial):
            lines = trial; n = max(n - 1, 2); removed = True
            print(f'{len(lines)} lines ({checks} checks)', flush=True)
            break
    if not removed:
        if chunk == 1:
            break
        n = min(len(lines), n * 2)
open(sys.argv[2], 'w').write('\n'.join(lines))
print(f'done: {len(lines)} lines, {checks} checks')
