# The nullptr pass of programs/factorio/convert.cmd and of the ports' conversions (tools/ports/convert.py; kovarex,
# 2026-11-04: "writing 0 instead of nullptr is not nice"): reads
# kpp's --zero-null-warnings --diagnostic-columns output, one line per literal 0 that converts to a
# pointer or member pointer, `PATH:LINE:COL: warning: the literal 0 is no pointer: write nullptr
# (design.md, "The core language")`, and writes nullptr for exactly that token in the converted file. The types are
# kpp's own (thread A's check), so `f(0)` choosing a pointer parameter is found as the compiler sees it. A C header's
# constant of 0 (`stream.zalloc = Z_NULL;`, zlib's macro) has its own warning, `an integer 0, `Z_NULL`, is no pointer`,
# and nullptr is written for exactly that name.
#
#   python -I tools/ports/fix-null.py WARNINGS ROOT...
#
# Only files under a ROOT (the converted trees) are rewritten; a site anywhere else (the stdlib, a
# hand-written stub), or a token at LINE:COL that is no literal 0 (`0`, `0u`, `0L`, `0ull`..., and `00`, `0x0` and
# `0b0` with them, as kpp's isZeroLiteral reads one: curl's openssl.c has `backend->server_cert = 0x0;`), fails the
# run: nothing is guessed. Prints the count of sites rewritten.
import os
import re
import sys

WARNING = re.compile(r'^(.*?):(\d+):(\d+): warning: (?:the literal 0|an integer 0, `(\w+)`,) is no pointer')
ZERO = re.compile(r'(?:0[xXbB]0+|0+)[uUlL]*(?![0-9A-Za-z_.])')


def main():
    if len(sys.argv) < 3:
        print('usage: fix-null.py WARNINGS ROOT...')
        return 2
    roots = [os.path.normcase(os.path.abspath(r)) + os.sep for r in sys.argv[2:]]
    sites = {}
    with open(sys.argv[1], encoding='utf-8', errors='replace') as f:
        for line in f:
            m = WARNING.match(line.rstrip('\r\n'))
            if not m:
                continue
            path = os.path.normcase(os.path.abspath(m.group(1)))
            if not any(path.startswith(r) for r in roots):
                print('fix-null: %s:%s:%s is outside the converted trees: write nullptr there by hand' % (m.group(1), m.group(2), m.group(3)))
                return 1
            sites.setdefault(path, set()).add((int(m.group(2)), int(m.group(3)), m.group(4) or ''))
    count = constants = 0
    for path, places in sorted(sites.items()):
        with open(path, 'rb') as f:
            lines = f.read().split(b'\n')
        for line, column, name in sorted(places, reverse=True):
            text = lines[line - 1].decode('utf-8')
            # (the column counts bytes, 1-based)
            raw = lines[line - 1]
            prefix = raw[:column - 1].decode('utf-8')
            at = len(prefix)
            m = re.compile(re.escape(name) + r'\b').match(text, at) if name else ZERO.match(text, at)
            if not m or (at > 0 and (text[at - 1].isalnum() or text[at - 1] in '_.')):
                print('fix-null: %s:%d:%d: no %s there: %s' % (path, line, column, name or 'literal 0', text.strip()))
                return 1
            text = text[:at] + 'nullptr' + text[m.end():]
            lines[line - 1] = text.encode('utf-8')
            count += not name
            constants += bool(name)
        with open(path, 'wb') as f:
            f.write(b'\n'.join(lines))
    print('fix-null: %d literal 0s%s written nullptr in %d files' % (count, ' and %d C constants of 0' % constants if constants else '', len(sites)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
