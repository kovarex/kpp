"""Keeps the unused names kpp's --unused-checks reports, as kovarex decided (2026-11-11: "just keep the (void)name; or
[[maybe_unused]] for now"): each `PATH:LINE:COLUMN: error: the local X is never used...`, `...the local X is assigned but
never read...`, `...the parameter X of F is never used...` or `...the private field X of C is never used...` line of a
compile's output (kpp --diagnostic-columns) gets `[[maybe_unused]] ` at its line and column, the declaration's first
token, where X is declared after it: on that line, or on the lines the declaration goes on to (OpenSSL's `const
X509V3_EXT_METHOD` at a line's end, `*method,` below it). A lambda's capture nothing uses (`...the lambda captures X and
never uses it...`, at the capture) gets `(void)X;` first in the lambda's body, after the `{` that follows its capture
list and its parameters: C++ copied it all the same (a capture kept for its copy's lifetime, a shared pointer's, still
is).

    kpp --unused-checks --diagnostic-columns --check FILES... 2> errors.txt
    python tools/unused/fix.py ROOT errors.txt       (ROOT: only files below it are written)

Prints how many were applied, left (outside ROOT) and mismatched (the name not after the column, nor on the lines the
declaration goes on to, a capture's body not found: nothing written there). A file is written byte for byte as it was
apart from the insertions: kpp's column counts bytes from the line's start, and a converted C library's file may be in
another encoding than UTF-8 (minizip's, Latin-1).
"""
import os, re, sys

LINE = re.compile(r'^(?P<path>.+?):(?P<line>\d+):(?P<col>\d+): error: (?P<msg>.*)$')
KEEP = re.compile(r'^the (?:local (?P<local>\S+) is (?:never used|assigned but never read)|parameter (?P<param>\S+) of .* is never used|'
                  r'private field (?P<field>\S+) of .* is never used): ')
CAPTURE = re.compile(r'^the lambda captures (?P<name>\S+) and never uses it')


def lambda_body(lines, line, at, name):
    """Where the body of the lambda whose capture list starts at lines[line][at] (kpp's column of the error, the `[`) or
    holds it starts: (line, offset) just after its `{`, the first one outside parentheses after the capture list's `]`
    (past the parameters, `mutable`, a return type); None when it is not found or the capture list does not name name.
    A string literal and a // comment are skipped; 40 lines at most."""
    depth = 0       # brackets, parentheses and braces opened inside the capture list, then parentheses after it
    closed = False  # the capture list's `]` seen
    captures = b''  # the capture list's text
    for l in range(line, min(line + 40, len(lines))):
        text = lines[l]
        i = (at + 1 if text[at:at + 1] == b'[' else at) if l == line else 0
        while i < len(text):
            c = text[i:i + 1]
            if not closed:
                captures += c
            if c == b'"':
                i += 1
                while i < len(text) and text[i:i + 1] != b'"':
                    i += 2 if text[i:i + 1] == b'\\' else 1
            elif text[i:i + 2] == b'//':
                break
            elif not closed and c in b'([{':
                depth += 1
            elif not closed and c in b')]}':
                if depth == 0:
                    if c != b']':
                        return None
                    closed = True
                else:
                    depth -= 1
            elif closed and c == b'(':
                depth += 1
            elif closed and c == b')':
                depth -= 1
            elif closed and depth == 0 and c == b'{':
                return (l, i + 1) if re.search(rb'\b' + re.escape(name) + rb'\b', captures) else None
            elif closed and depth == 0 and c in b';}':
                return None
            i += 1
    return None


def named_after(lines, line, at, name):
    """Whether the declaration whose first token is at lines[line][at] (kpp's column of the error) names name after it:
    on that line, or where the line ends before the declaration does (no `,`, `;`, `)`, `{` or `=` after the column
    outside parentheses and brackets), on the lines it goes on to, up to its end: OpenSSL's `static
    STACK_OF(CONF_VALUE) *i2v_EXTENDED_KEY_USAGE(const X509V3_EXT_METHOD` names the parameter on the next line,
    `*method,`. 8 lines at most."""
    pattern = re.compile(rb'\b' + re.escape(name) + rb'\b')
    if pattern.search(lines[line][at:]):
        return True
    depth = 0
    for l in range(line, min(line + 8, len(lines))):
        text = lines[l][at:] if l == line else lines[l]
        end = len(text)
        for i in range(len(text)):
            c = text[i:i + 1]
            if c in b'([':
                depth += 1
            elif c in b')]' and depth > 0:
                depth -= 1
            elif depth == 0 and c in b',;){=':
                end = i
                break
        if l > line and pattern.search(text[:end]):
            return True
        if end < len(text):
            return False
    return False


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    root = os.path.normcase(os.path.abspath(sys.argv[1]))
    edits = {}
    left = []
    for name in sys.argv[2:]:
        for raw in open(name, encoding='utf-8', errors='replace'):
            m = LINE.match(raw.rstrip('\r\n'))
            if not m or m['path'].startswith('<'):
                continue
            k = KEEP.match(m['msg'])
            c = CAPTURE.match(m['msg'])
            if not k and not c:
                continue
            path = os.path.normcase(os.path.abspath(m['path']))
            if not path.startswith(root + os.sep):
                left.append(raw.rstrip('\r\n'))
                continue
            name = c['name'] if c else k['local'] or k['param'] or k['field']
            edits.setdefault(path, set()).add((int(m['line']), int(m['col']), name, bool(c)))
    applied = mismatched = 0
    for path, wanted in sorted(edits.items()):
        # (lines as the lexer counts them, each \n; a \r stays at its line's end)
        lines = open(path, 'rb').read().split(b'\n')
        # (line, offset, text): where each is written, found in the file as it was read
        inserts = []
        for line, col, name, capture in sorted(wanted):
            text = lines[line - 1] if line - 1 < len(lines) else b''
            at = col - 1
            body = lambda_body(lines, line - 1, at, name.encode('utf-8')) if capture and at <= len(text) else None
            if at > len(text) or (capture and not body) or \
               (not capture and (not named_after(lines, line - 1, at, name.encode('utf-8')) or text[at:].startswith(b'[[maybe_unused]]'))):
                mismatched += 1
                print('mismatched: %s:%d:%d %s' % (path, line, col, name))
                continue
            inserts.append((body[0], body[1], b' (void)' + name.encode('utf-8') + b';') if capture else (line - 1, at, b'[[maybe_unused]] '))
            applied += 1
        # (the last first: an insertion moves what follows it on its line; two at one place keep the errors' order)
        for _, (line, at, insert) in sorted(enumerate(inserts), key=lambda x: (x[1][0], x[1][1], x[0]), reverse=True):
            lines[line] = lines[line][:at] + insert + lines[line][at:]
        open(path, 'wb').write(b'\n'.join(lines))
    for l in left:
        print('left: ' + l)
    print('unused: %d applied, %d left, %d mismatched' % (applied, len(left), mismatched))
    return 1 if mismatched else 0


if __name__ == '__main__':
    sys.exit(main())
