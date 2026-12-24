#!/usr/bin/env python3
"""Rewrites codegen's string chains `X += A + B + C;` to `append(X, A, B, C);` (Codegen/AppendText.hpp), which
appends the parts in place: no temporary string per `+`. Run from the repository's root, again on a newer master:

    python3 tools/codegen/append_in_place.py [--check] [--list] [FILE...]

Without files it rewrites compiler/src/Codegen/*.cpp and *.hpp. --check writes nothing and fails when a site is
left to convert; --list prints each site left as it is, with the reason.

A site is converted only when the script can see that it is a chain of text: a target that is a name (`fn`,
`fs.allocas`; no call or index, which the chain evaluated after its right side), two or more parts split at `+`
outside brackets, and no part holding another operator outside brackets (`a + b * c`, `x ? a : b` without
parentheses). The compiler checks the rest: append takes std::string, const char*, std::string_view and char, and
refuses an integer (`s += a + 1` added numbers, or appended a char); a part that is a number or a size is left as it
is. A whole part `std::to_string(N)` becomes
`decimal(N)`, which writes the same digits on the stack and takes integers alone.

The order of evaluation stays the chain's: clang evaluates a call's arguments in the order it evaluates the operands
of the chain's operator+ calls (left to right in Itanium's ABI, right to left in Microsoft's). What differs is when
a part that names a string is read: the chain copied it before the parts right of it ran, append reads it after all
of them. A site where a part names a string and a part right of it calls a function that may change that string
(the name is in the call, or the name is a data member and the call is not a known one) is left as it is.

A function outside namespace codegen (FoldInstances.cpp's, DebugInfo.cpp's) names it through `using codegen::append;`.
"""
import os
import re
import sys

PUNCT = ['<<=', '>>=', '->*', '...', '::', '->', '++', '--', '<<', '>>', '<=', '>=', '==', '!=', '&&', '||', '+=',
         '-=', '*=', '/=', '%=', '&=', '|=', '^=', '.*']

# Calls that change no string a part names: llType's caches, names made from types, numbers.
KNOWN_CALLS = {'std::to_string', 'decimal', 'std::string', 'std::string_view', 'static_cast', 'llType', 'll',
               'size', 'empty', 'str', 'c_str', 'substr', 'data', 'std::min', 'std::max', 'irString', 'llvmName',
               'memberOffsetType', 'parameterType'}


def tokenize(text):
    """(kind, start, end) of each token; kind: 'ws', 'comment', 'str', 'chr', 'num', 'id', 'op'."""
    tokens = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c in ' \t\r\n':
            j = i
            while j < n and text[j] in ' \t\r\n':
                j += 1
            tokens.append(('ws', i, j))
            i = j
            continue
        if text.startswith('//', i):
            j = text.find('\n', i)
            j = n if j < 0 else j
            tokens.append(('comment', i, j))
            i = j
            continue
        if text.startswith('/*', i):
            j = text.index('*/', i) + 2
            tokens.append(('comment', i, j))
            i = j
            continue
        m = re.compile(r'(?:u8|u|U|L)?R"([^(]*)\(').match(text, i)
        if m:
            close = ')' + m.group(1) + '"'
            j = text.index(close, m.end()) + len(close)
            tokens.append(('str', i, j))
            i = j
            continue
        m = re.compile(r'(?:u8|u|U|L)?(["\'])').match(text, i)
        if m:
            q = m.group(1)
            j = m.end()
            while text[j] != q:
                j += 2 if text[j] == '\\' else 1
            j += 1
            tokens.append(('str' if q == '"' else 'chr', i, j))
            i = j
            continue
        if c.isalpha() or c == '_':
            j = i
            while j < n and (text[j].isalnum() or text[j] == '_'):
                j += 1
            tokens.append(('id', i, j))
            i = j
            continue
        if c.isdigit() or (c == '.' and i + 1 < n and text[i + 1].isdigit()):
            m = re.compile(r"[0-9a-zA-Z_.']+").match(text, i)
            tokens.append(('num', i, m.end()))
            i = m.end()
            continue
        if c == '#':  # a preprocessor line is one token
            j = text.find('\n', i)
            j = n if j < 0 else j
            tokens.append(('comment', i, j))
            i = j
            continue
        for p in PUNCT:
            if text.startswith(p, i):
                tokens.append(('op', i, i + len(p)))
                i += len(p)
                break
        else:
            tokens.append(('op', i, i + 1))
            i += 1
    return tokens


OPEN = {'(': ')', '[': ']', '{': '}'}
UNARY = {'*', '&', '-', '!', '~', '::'}
CASTS = {'static_cast', 'const_cast', 'reinterpret_cast', 'dynamic_cast'}


def split_parts(code):
    """code: the right side's significant tokens [(kind, text)]. Its parts split at top-level `+`, or a reason."""
    parts, part, depth = [], [], 0
    angle = 0
    for k, (kind, t) in enumerate(code):
        if kind == 'op' and t in OPEN:
            depth += 1
        elif kind == 'op' and t in (')', ']', '}'):
            depth -= 1
        elif depth == 0 and kind == 'op':
            if t == '<' and k > 0 and code[k - 1][1] in CASTS:
                angle += 1
            elif t == '>' and angle:
                angle -= 1
            elif angle:
                pass
            elif t == '+':
                if not part:
                    return None, 'unary +'
                parts.append(part)
                part = []
                continue
            elif t in ('.', '->', '::'):
                pass
            elif t in UNARY and not part:
                pass
            else:
                return None, 'operator ' + t
        part.append((kind, t))
    if depth != 0 or not part:
        return None, 'unbalanced'
    parts.append(part)
    return parts, None


def names_in(part):
    return {t for kind, t in part if kind == 'id'}


def calls_in(part):
    """The called names of a part: `a::b(`, `x.f(` give 'a::b', 'f'."""
    calls = []
    for k, (kind, t) in enumerate(part):
        if kind == 'op' and t in ('(', '<') and k > 0 and part[k - 1][0] == 'id':
            if t == '<' and part[k - 1][1] not in CASTS:
                continue
            name = part[k - 1][1]
            if k > 2 and part[k - 2][1] == '::' and part[k - 3][0] == 'id':
                name = part[k - 3][1] + '::' + name
            calls.append(name)
    return calls


def root_names(part):
    """Names a part reads a string through: identifiers outside call parentheses that are not called."""
    roots, depth = set(), 0
    for k, (kind, t) in enumerate(part):
        if kind == 'op' and t in OPEN:
            depth += 1
        elif kind == 'op' and t in (')', ']', '}'):
            depth -= 1
        elif depth == 0 and kind == 'id':
            nxt = part[k + 1][1] if k + 1 < len(part) else ''
            prev = part[k - 1][1] if k > 0 else ''
            if nxt != '(' and prev not in ('.', '->', '::') and t not in ('std', 'this'):
                roots.add(t)
    return roots


def is_literal(part):
    return all(kind in ('str', 'chr') for kind, _ in part)


def rewrite(text, members, path, skipped):
    tokens = tokenize(text)
    sig = [k for k, tok in enumerate(tokens) if tok[0] not in ('ws', 'comment')]
    tx = lambda k: text[tokens[k][1]:tokens[k][2]]
    edits = []
    s = 0
    while s < len(sig):
        # A statement `TARGET += ...;` starts after one of these.
        if s > 0 and tx(sig[s - 1]) not in (';', '{', '}', ')', 'else'):
            s += 1
            continue
        # TARGET: names joined by . or -> (no call, no index).
        e = s
        if tokens[sig[e]][0] != 'id':
            s += 1
            continue
        while e + 2 < len(sig) and tx(sig[e + 1]) in ('.', '->') and tokens[sig[e + 2]][0] == 'id':
            e += 2
        if e + 1 >= len(sig) or tx(sig[e + 1]) != '+=':
            s += 1
            continue
        if tx(sig[s]) in ('return', 'case', 'else', 'do'):
            s += 1
            continue
        target = [tx(sig[k]) for k in range(s, e + 1)]
        # The right side, to the `;` at depth 0.
        depth, f = 0, e + 2
        while f < len(sig):
            t = tx(sig[f])
            if t in OPEN:
                depth += 1
            elif t in (')', ']', '}'):
                depth -= 1
                if depth < 0:
                    break
            elif t == ';' and depth == 0:
                break
            f += 1
        if f >= len(sig) or tx(sig[f]) != ';':
            s += 1
            continue
        code = [(tokens[sig[k]][0], tx(sig[k])) for k in range(e + 2, f)]
        line = text.count('\n', 0, tokens[sig[s]][1]) + 1
        where = '%s:%d' % (path, line)
        parts, why = split_parts(code)
        if parts is None or len(parts) < 2:
            if parts is None and '+' in [t for _, t in code]:
                skipped.append((where, why))
            s = f + 1
            continue
        why = check_parts(parts, target, members)
        if why:
            skipped.append((where, why))
            s = f + 1
            continue
        edits.append((s, e, f, parts))
        s = f + 1
    # Apply from the end.
    out = text
    for s, e, f, parts in reversed(edits):
        out = apply(out, tokens, sig, s, e, f)
    return out, len(edits)


def check_parts(parts, target, members):
    tname = target[0]
    for part in parts:
        # A part that reads the target: only its emptiness or size (append reads every part after the target grew).
        for j, (kind, t) in enumerate(part):
            if kind == 'id' and t == tname and (j == 0 or part[j - 1][1] not in ('.', '->', '::')):
                rest = [x for _, x in part[j + 1:j + 4]]
                if len(target) == 1 and rest[:3] in (['.', 'empty', '('], ['.', 'size', '(']):
                    continue
                return 'a part reads the target'
        # A number, a size or a count is no text: `size += a.size() + 1` adds.
        if part[0][0] == 'num' or (len(part) >= 3 and [t for _, t in part[-3:]] in (['size', '(', ')'], ['length', '(', ')'])):
            return 'a number'
        if part[0][1] == 'sizeof':
            return 'a number'
    # Reads before calls: a part naming a string, then a part right of it calling a function that may change it.
    read = set()
    for part in parts:
        calls = [c for c in calls_in(part) if c not in KNOWN_CALLS]
        if calls:
            mentioned = names_in(part)
            for name in read:
                if name in mentioned:
                    return 'a call right of `%s` names it' % name
                if name in members:
                    return 'a call (%s) right of the member `%s`' % (calls[0], name)
        read |= root_names(part)
    return None


def apply(text, tokens, sig, s, e, f):
    """Rewrites tokens sig[s]..sig[f] (`TARGET += A + B;`) to `append(TARGET, A, B);`, keeping layout."""
    start = tokens[sig[s]][1]
    end = tokens[sig[f]][2]
    target = text[start:tokens[sig[e]][2]]
    depth = 0
    angle = 0
    # Rebuild the right side over all its tokens (comments and line breaks kept), turning top-level `+` into `,`.
    full = list(range(sig[e + 2], sig[f]))
    result = []
    for idx in full:
        kind, a, b = tokens[idx]
        t = text[a:b]
        if kind == 'op' and t in OPEN:
            depth += 1
        elif kind == 'op' and t in (')', ']', '}'):
            depth -= 1
        elif kind == 'op' and depth == 0:
            if t == '<' and result and prev_sig(result) in CASTS:
                angle += 1
            elif t == '>' and angle:
                angle -= 1
            elif t == '+' and not angle:
                # `a + b` -> `a, b`; `a\n  + b` -> `a,\n  b`; `a +\n  b` -> `a,\n  b`.
                while result and result[-1][0] == 'ws' and '\n' not in result[-1][1]:
                    result.pop()
                if result and result[-1][0] == 'ws':
                    ws = result.pop()
                    result.append(('op', ','))
                    result.append(ws)
                    result.append(('skipws', ''))
                else:
                    result.append(('op', ','))
                    result.append(('afterplus', ''))
                continue
        if kind == 'ws' and result and result[-1][0] == 'skipws':
            continue
        if kind == 'ws' and result and result[-1][0] == 'afterplus':
            result.pop()
            result.append(('ws', t if '\n' in t else ' '))
            continue
        if result and result[-1][0] == 'afterplus':
            result.pop()
            result.append(('ws', ' '))
        result.append((kind, t))
    rhs = ''.join(t for kind, t in result if kind not in ('skipws', 'afterplus'))
    rhs = to_decimal(rhs)
    return text[:start] + 'append(' + target + ', ' + rhs + ');' + text[end:]


def prev_sig(result):
    for kind, t in reversed(result):
        if kind not in ('ws', 'comment', 'skipws'):
            return t
    return ''


def to_decimal(rhs):
    """A whole part `std::to_string(N)` -> `decimal(N)`."""
    out, i = [], 0
    pattern = re.compile(r'(^|, |,\s*\n\s*)std::to_string\(')
    while True:
        m = pattern.search(rhs, i)
        if not m:
            out.append(rhs[i:])
            return ''.join(out)
        # The matching parenthesis, and the part ending right after it.
        j, depth = m.end(), 1
        while depth:
            c = rhs[j]
            if c == '"':
                j += 1
                while rhs[j] != '"':
                    j += 2 if rhs[j] == '\\' else 1
            elif c == "'":
                j += 1
                while rhs[j] != "'":
                    j += 2 if rhs[j] == '\\' else 1
            elif c == '(':
                depth += 1
            elif c == ')':
                depth -= 1
            j += 1
        rest = rhs[j:]
        if rest == '' or rest.startswith(','):
            out.append(rhs[i:m.end() - len('std::to_string(')] + 'decimal(')
            i = m.end()
        else:
            out.append(rhs[i:m.end()])
            i = m.end()


def string_members(root):
    """The names of the std::string and Value data members declared in Codegen's headers."""
    names = set()
    for name in os.listdir(root):
        if name.endswith('.hpp'):
            with open(os.path.join(root, name), encoding='utf-8', newline='') as f:
                for m in re.finditer(r'^\s*(?:mutable\s+)?(?:std::string|Value|std::optional<Value>)\s+(\w+(?:\s*,\s*\w+)*)\s*(?:;|=|\{)',
                                     f.read(), re.M):
                    names.update(re.split(r'\s*,\s*', m.group(1)))
    return names


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    check = '--check' in sys.argv
    listing = '--list' in sys.argv
    root = 'compiler/src/Codegen'
    files = args or sorted(os.path.join(root, n) for n in os.listdir(root) if n.endswith(('.cpp', '.hpp')))
    files = [p for p in files if not p.endswith('AppendText.hpp')]
    members = string_members(root)
    total, skipped = 0, []
    for path in files:
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read()
        out, count = rewrite(text, members, path, skipped)
        total += count
        if count and not check:
            with open(path, 'w', encoding='utf-8', newline='') as f:
                f.write(out)
    print('%s %d sites, left %d' % ('to convert:' if check else 'converted', total, len(skipped)))
    if listing:
        for where, why in skipped:
            print('  %s: %s' % (where, why))
    return 1 if check and total else 0


if __name__ == '__main__':
    sys.exit(main())
