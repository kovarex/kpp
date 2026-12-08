#!/usr/bin/env python3
"""The errors of a kpp check that the conversion's passes do not fix: real-errors.py CHECK.txt > REAL.txt
(not the literal-0 ones, which fix-null.py writes nullptr, nor the unused checks', which the unused pass keeps)."""
import re, sys
UNUSED = re.compile(r': error: the (?:local \S+ is (?:never used|assigned but never read)|parameter \S+ of .* is never used|'
                    r'private field \S+ of .* is never used|lambda captures \S+ and never uses it)')
for line in open(sys.argv[1], encoding='utf-8', errors='replace'):
    line = line.rstrip('\r\n')
    if ': error: ' not in line or 'the literal 0 is no pointer' in line or UNUSED.search(line):
        continue
    print(line)
