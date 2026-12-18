#!/usr/bin/env python3
# crlfedit.py FILE EDITS.py: applies EDITS (a Python file defining `edits`, a list of (old, new) pairs, LF) to FILE,
# keeping its line endings (CRLF or LF); each old must occur exactly once.
import sys
path, spec = sys.argv[1], sys.argv[2]
raw = open(path, 'rb').read().decode('utf-8')
crlf = '\r\n' in raw
text = raw.replace('\r\n', '\n')
ns = {}
exec(open(spec).read(), ns)
for i, (old, new) in enumerate(ns['edits']):
    n = text.count(old)
    if n != 1:
        sys.exit(f'{path}: edit {i}: {n} matches for {old[:120]!r}')
    text = text.replace(old, new)
if crlf:
    text = text.replace('\n', '\r\n')
open(path, 'wb').write(text.encode('utf-8'))
print(f'{path}: {len(ns["edits"])} edit(s)')
