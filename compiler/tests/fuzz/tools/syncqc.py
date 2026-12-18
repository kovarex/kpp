#!/usr/bin/env python3
# syncqc.py SRC [DST=/home/user/wt-qc]: make DST's tracked files SRC's (copy what differs, remove DST files under
# compiler/ and docs/ that SRC does not track). Scratch tool: wt-qc is the tree /tmp/icx/build-qc builds.
import filecmp, os, shutil, subprocess, sys
src = sys.argv[1]; dst = sys.argv[2] if len(sys.argv) > 2 else '/home/user/wt-qc'
files = subprocess.run(['git', '-C', src, 'ls-files'], capture_output=True, text=True, check=True).stdout.split('\n')
files = [f for f in files if f]
have = set(files)
copied = 0
for f in files:
    a, b = os.path.join(src, f), os.path.join(dst, f)
    if not os.path.isfile(a):
        continue
    if not os.path.exists(b) or not filecmp.cmp(a, b, shallow=False):
        os.makedirs(os.path.dirname(b), exist_ok=True)
        shutil.copy2(a, b); copied += 1
removed = 0
dtracked = subprocess.run(['git', '-C', dst, 'ls-files'], capture_output=True, text=True).stdout.split('\n')
for root in ('compiler/src', 'compiler/tests/spec', 'docs', 'stdlib'):
    for dp, dn, fn in os.walk(os.path.join(dst, root)):
        for n in fn:
            rel = os.path.relpath(os.path.join(dp, n), dst)
            if rel not in have and (rel.endswith('.kpp') or rel.endswith('.cpp') or rel.endswith('.hpp') or rel.endswith('.inl') or rel.endswith('.md')):
                if rel.endswith('run_spec_lx.py'):
                    continue
                os.remove(os.path.join(dp, n)); removed += 1
print(f'{copied} copied, {removed} removed')
