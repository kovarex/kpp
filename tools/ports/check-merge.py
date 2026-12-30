"""Checks a C library's conversion for several platforms, made one text by kpp's --convert-merge-platform and
--convert-merge, against one of the platforms' own conversion: with the choices of both made for the platform
(`if constexpr (config::platform == Platform::Linux) { ... }`, `when (...)` before a declaration, `(COND ? a : b)`, a
file's `requires COND;`), each file must be the same, token by token, comments and empty statements left out, and an
empty statement of an if, an else or a loop the same as `;` and as `{}`, which the merge writes for it, and any other
statement of theirs the same with braces around it and without, which the merge writes around a choice. A merge that
gives a platform another platform's code is an error here; its text alone may compile, and run wrongly.

    python tools/ports/check-merge.py MERGED OWN PLATFORM [ARCHITECTURE]

MERGED is the merged conversion's directory, OWN the platform's own conversion's, with marks or without, PLATFORM and
ARCHITECTURE the names kpp gives them (Linux, Arm64; without ARCHITECTURE, X86_64). Exit code 1, and a line for each
file that differs with both texts from where they part.
"""
import os
import re
import sys

TOKEN = re.compile(r'''
    //[^\n]* | /\*.*?\*/                      # a comment
  | R"([^()\\\s]*)\(.*?\)\1"                  # a raw string literal
  | "(?:\\.|[^"\\\n])*" | '(?:\\.|[^'\\\n])*' # a string or character literal
  | [A-Za-z_]\w*                              # a word
  | \.?[0-9](?:[eEpP][+-]|[\w.]|'(?=\w))*     # a number
  | ::|->\*?|\+\+|--|<<=|>>=|<=>|<=|>=|==|!=|&&|\|\||[-+*/%&|^]=|\.\.\.|\#\#
  | \S
''', re.X | re.S)
CLOSING = {'(': ')', '[': ']', '{': '}'}


class Unreadable(Exception):
    """A text that is no conversion's: a bracket, a statement or a choice in it has no end."""


class Text:
    """A file's tokens, comments left out, and the line each is on."""

    def __init__(self, path):
        with open(path, encoding='latin-1') as f:
            text = f.read()
        self.tokens = []
        self.lines = []
        line, counted = 1, 0
        for m in TOKEN.finditer(text):
            if m.group(0).startswith(('//', '/*')):
                continue
            line += text.count('\n', counted, m.start())
            counted = m.start()
            self.tokens.append(m.group(0))
            self.lines.append(line)


class Choices:
    """A file's tokens with its choices made for the constants' values: made is the numbers of those that stay, OPEN and
    CLOSE braces around a choice that is an if's, an else's or a loop's statement."""

    OPEN, CLOSE = -1, -2

    def __init__(self, text, constants):
        self.t = text.tokens
        self.constants = constants
        self.made = []
        start, end = 0, len(self.t)
        if self.at(0) == 'requires':
            semicolon = self.t.index(';')
            value = self.condition(1, semicolon)
            if value is not None:
                start, end = semicolon + 1, end if value else semicolon + 1
        self.make(start, end)

    def at(self, i):
        return self.t[i] if i < len(self.t) else ''

    def closing(self, i):
        """The bracket that closes the one at i."""
        open_brackets = []
        for k in range(i, len(self.t)):
            if self.t[k] in CLOSING:
                open_brackets.append(CLOSING[self.t[k]])
            elif self.t[k] in CLOSING.values():
                if open_brackets.pop() != self.t[k]:
                    break
                if not open_brackets:
                    return k
        raise Unreadable('the bracket %s has no end' % self.t[i], i)

    def condition(self, i, end):
        """The value of the tokens from i to end where they are a merge's condition, comparisons of the constants with
        ||, &&, ! and parentheses: None where they are anything else."""
        python, compared = [], False
        while i < end:
            constant = ''.join(self.t[i:i + 3])
            if constant in self.constants and self.at(i + 3) in ('==', '!=') and i + 7 <= end:
                python.append(str((self.t[i + 6] == self.constants[constant]) == (self.t[i + 3] == '==')))
                compared = True
                i += 7
            elif self.t[i] in ('||', '&&', '!', '(', ')'):
                python.append({'||': 'or', '&&': 'and', '!': 'not'}.get(self.t[i], self.t[i]))
                i += 1
            else:
                return None
        return eval(' '.join(python)) if compared else None

    def declaration_end(self, i):
        """The end of the declaration or simple statement that starts at i: past its `;`, or its function's body."""
        k = i
        while k < len(self.t):
            if self.t[k] == ';':
                return k + 1
            if self.t[k] in CLOSING:
                body = self.t[k] == '{' and self.t[k - 1] == ')'
                k = self.closing(k)
                if body and self.at(k + 1) not in (';', ','):
                    return k + 1
            k += 1
        raise Unreadable('the statement has no end', i)

    def statement_end(self, i):
        """The end of the statement that starts at i."""
        word = self.at(i)
        if word == '{':
            return self.closing(i) + 1
        if word == 'do':
            return self.statement_end(self.statement_end(i + 1))  # (its `while (...);`, read as a loop of nothing)
        if word not in ('if', 'for', 'while', 'switch'):
            return self.declaration_end(i)
        end = self.statement_end(self.closing(i + 2 if self.at(i + 1) == 'constexpr' else i + 1) + 1)
        return self.statement_end(end + 1) if word == 'if' and self.at(end) == 'else' else end

    def branch(self, i, taken):
        """Makes the choices of an if constexpr's statement at i, a block's without its braces, when it is taken: where
        it ends."""
        end = self.statement_end(i)
        if taken:
            self.make(*((i + 1, end - 1) if self.t[i] == '{' else (i, end)))
        return end

    def is_statement_of_another(self, i):
        """Whether the statement at i is an if's, an else's or a loop's, whose choice was not made (its head stays)."""
        if not self.made or self.made[-1] != i - 1:
            return False
        if self.t[i - 1] != ')':
            return self.t[i - 1] in ('else', 'do')
        k, nested = i - 1, 0
        while k > 0:
            nested += (self.t[k] == ')') - (self.t[k] == '(')
            if nested == 0:
                return self.t[k - 1] in ('if', 'constexpr', 'for', 'while', 'switch')
            k -= 1
        return False

    def make(self, i, end):
        while i < end:
            if self.t[i] == 'when' and self.at(i + 1) == '(':
                close = self.closing(i + 1)
                value = self.condition(i + 2, close)
                if value is not None:
                    declared = self.declaration_end(close + 1)
                    if value:
                        self.make(close + 1, declared)
                    i = declared
                    continue
            if self.t[i:i + 3] == ['if', 'constexpr', '(']:
                close = self.closing(i + 2)
                value = self.condition(i + 3, close)
                if value is not None:
                    # (an if's statement is this choice alone, a `{}` where nothing is chosen, and never what follows it)
                    braces = self.is_statement_of_another(i)
                    if braces:
                        self.made.append(self.OPEN)
                    i = self.branch(close + 1, value)
                    if self.at(i) == 'else':
                        i = self.branch(i + 1, not value)
                    if braces:
                        self.made.append(self.CLOSE)
                    continue
            if ''.join(self.t[i:i + 3]) in self.constants:
                question = next((k for k in range(i, end) if self.t[k] in ('?', ';', '{', '}')), end)
                value = self.condition(i, question) if self.at(question) == '?' else None
                if value is not None:
                    i = self.arms(i, question, end, value)
                    continue
            self.made.append(i)
            i += 1

    def arms(self, i, question, end, value):
        """Makes the choice of `COND ? a : b`, COND at i, its parentheses left out where it fills them: where it ends."""
        colon, nested = question + 1, 0
        while self.at(colon) != ':' or nested:
            if colon >= end:
                raise Unreadable('the choice has no `:`', i)
            nested += (self.t[colon] == '?') - (self.t[colon] == ':')
            colon = self.closing(colon) + 1 if self.t[colon] in CLOSING else colon + 1
        after = colon + 1
        while after < end and self.t[after] not in (')', ']', '}', ';', ','):
            after = self.closing(after) + 1 if self.t[after] in CLOSING else after + 1
        filled = self.made and self.made[-1] == i - 1 and self.t[i - 1] == '(' and self.at(after) == ')'
        if filled:
            self.made.pop()
        self.make(*((question + 1, colon) if value else (colon + 1, after)))
        return after + 1 if filled else after


class Statements(Choices):
    """The ends of the statements of tokens whose choices are made."""

    def __init__(self, tokens):
        self.t = tokens


def with_braces(tokens):
    """The (token, line) pairs with braces around each statement of an if, an else or a loop that has none, and one pair
    around a block alone in the braces of one."""
    words = [t for t, _ in tokens]
    statements = Statements(words)
    opened, closed, doubled = set(), {}, set()
    heads = []  # for each open parenthesis, whether a statement follows its end
    for k, word in enumerate(words):
        starts = word in ('else', 'do')
        if word == '(':
            heads.append(k > 0 and words[k - 1] in ('if', 'constexpr', 'for', 'while', 'switch'))
        elif word == ')' and heads:
            starts = heads.pop()
        if starts and k + 1 < len(words) and words[k + 1] not in ('{', ';'):
            opened.add(k + 1)
            end = statements.statement_end(k + 1)
            closed[end] = closed.get(end, 0) + 1
        elif starts and k + 1 < len(words) and words[k + 1] == '{':
            inner, end = k + 2, statements.closing(k + 1)
            while words[inner] == '{' and statements.closing(inner) == end - 1:
                doubled |= {inner, end - 1}
                inner, end = inner + 1, end - 1
    out = []
    for k in range(len(tokens) + 1):
        if k in closed:
            out += [('}', tokens[k - 1][1])] * closed[k]
        if k < len(tokens):
            if k in opened:
                out.append(('{', tokens[k][1]))
            if k not in doubled:
                out.append(tokens[k])
    return out


def without_empty_statements(tokens):
    """The (token, line) pairs without each `;` that ends no statement (a macro written out as nothing leaves one), and
    with `;` for each `{}` that is all of an if's, an else's or a loop's statement: where a conversion has
    `if (n < 0) ;`, the merge writes `if (n < 0) {}`."""
    tokens, out, k = list(tokens), [], 0
    heads = []  # for each open parenthesis, whether a statement follows its end
    statement = False  # whether an if's, an else's or a loop's statement starts at k
    while k < len(tokens):
        word, line = tokens[k]
        if statement and word == '{' and k + 1 < len(tokens) and tokens[k + 1][0] == '}':
            word, k = ';', k + 1
        if word != ';' or out and out[-1][0] not in (';', '{', '}'):
            out.append((word, line))
        statement = word in ('else', 'do')
        if word == '(':
            heads.append(len(out) > 1 and out[-2][0] in ('if', 'constexpr', 'for', 'while', 'switch'))
        elif word == ')' and heads:
            statement = heads.pop()
        k += 1
    return out


def chosen(path, constants):
    """The (token, line) pairs of a file with its choices made."""
    text = Text(path)
    try:
        tokens = []
        for k in Choices(text, constants).made:
            brace = {Choices.OPEN: '{', Choices.CLOSE: '}'}.get(k)
            tokens.append((brace, tokens[-1][1]) if brace else (text.tokens[k], text.lines[k]))
        kept = without_empty_statements(tokens)
        try:
            return without_empty_statements(with_braces(kept))
        except Unreadable as e:
            raise Unreadable('line %d of %s: %s' % (kept[e.args[1]][1], path, e.args[0])) from None
    except Unreadable as e:
        if len(e.args) == 1:
            raise
        raise Unreadable('line %d of %s: %s' % (text.lines[e.args[1]], path, e.args[0])) from None


def imports(files, constants):
    """{directory: the C headers its c-imports files import}."""
    found = {}
    for name, path in files.items():
        if os.path.basename(name).startswith('c-imports'):
            tokens = [t for t, _ in chosen(path, constants)]
            found.setdefault(os.path.dirname(name), set()).update(b for a, b in zip(tokens, tokens[1:]) if a == 'import')
    return found


def part(tokens, k):
    """The tokens from k on, for a message."""
    return 'line %d `%s`' % (tokens[k][1], ' '.join(t for t, _ in tokens[k:k + 12])) if k < len(tokens) else 'its end'


def files_below(root):
    """{relative path with /: full path} of the .kpp files below root."""
    found = {}
    for directory, _, names in os.walk(root):
        for name in names:
            if name.endswith('.kpp'):
                path = os.path.join(directory, name)
                found[os.path.relpath(path, root).replace(os.sep, '/')] = path
    return found


def main():
    if len(sys.argv) not in (4, 5):
        sys.exit(__doc__)
    merged, own, platform = sys.argv[1:4]
    constants = {'config::platform': platform, 'config::arch': sys.argv[4] if len(sys.argv) == 5 else 'X86_64'}
    one, other = files_below(merged), files_below(own)
    if not one:
        sys.exit('error: %s: no .kpp file' % merged)
    different = []
    for name in sorted(set(one) | set(other)):
        if os.path.basename(name).startswith('c-imports'):
            continue
        try:
            texts = [chosen(files[name], constants) if name in files else [] for files in (one, other)]
        except Unreadable as e:
            different.append(str(e))
            continue
        k = next((k for k, (a, b) in enumerate(zip(*texts)) if a[0] != b[0]), min(map(len, texts)))
        if k < max(map(len, texts)):
            here, there = (part(tokens, k) for tokens in texts)
            different.append('%s: %s, where %s\'s own conversion has %s' % (name, here, platform, there))
    # (an imports file's lines are in the merge's own order; intrin.h, x86's, a merge gives every platform)
    here, there = imports(one, constants), imports(other, constants)
    for directory in sorted(set(here) | set(there)):
        a, b = here.get(directory, set()), there.get(directory, set())
        if a - b - {'"intrin.h"'} or b - a:
            different.append('%s: it imports %s, where %s\'s own conversion imports %s' % (
                directory or '.', ' '.join(sorted(a - b)) or 'less', platform, ' '.join(sorted(b - a)) or 'less'))
    for line in different:
        print('error: ' + line)
    return 1 if different else 0


if __name__ == '__main__':
    sys.exit(main())
