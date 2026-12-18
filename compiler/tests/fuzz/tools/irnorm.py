#!/usr/bin/env python3
# irnorm.py IR OUT: the definitions of one IR text (functions, globals that are not external), their lambda instance marks
# (`__lambda_TAG_N#HASH` -> `#H`) and invented auto parameter numbers (`__auto_N`) normalized, one sha1 per definition with
# its normalized name, sorted: two builds whose code differs only in those names give the same OUT (compare with cmp/diff).
import hashlib, re, sys
text = open(sys.argv[1], errors='replace').read()
norm = lambda s: re.sub(r'%closure\.[0-9a-f]+', '%closure.H', re.sub(r'__auto_\d+', '__auto_N', re.sub(r'(__lambda_[0-9a-f]+_\d+)#[0-9a-f]+', r'\1#H', s)))
rows = []
for m in re.finditer(r'^define [^@]*(@"[^"]+"|@[\w.$]+)\(.*?^}$', text, re.M | re.S):
    n = norm(m.group(0)); rows.append(hashlib.sha1(n.encode()).hexdigest()[:16] + ' fn ' + norm(m.group(1)))
for m in re.finditer(r'^(@"[^"]+"|@[\w.$]+) = (?!external)(.*)$', text, re.M):
    n = norm(m.group(0)); rows.append(hashlib.sha1(n.encode()).hexdigest()[:16] + ' gv ' + norm(m.group(1)))
for m in re.finditer(r'^(%"[^"]+"|%[\w.$]+) = type (.*)$', text, re.M):
    n = norm(m.group(0)); rows.append(hashlib.sha1(n.encode()).hexdigest()[:16] + ' ty ' + norm(m.group(1)))
rows.sort(key=lambda r: (r[17:], r[:16]))
open(sys.argv[2], 'w').write('\n'.join(rows) + '\n')
print(len(rows), 'definitions;', len(set(re.findall(r'__lambda_[0-9a-f]+_\d+#[0-9a-f]+', text))), 'lambda instance names;',
      len(set(re.findall(r'__auto_\d+', text))), 'auto names')
