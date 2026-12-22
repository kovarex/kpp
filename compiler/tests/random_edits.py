#!/usr/bin/env python3
# A compile server's builds after edits made at random (docs/compile-speed.md, "After an edit"): a small program of
# templates, whose instances are folded where their code is the same (design.md 37) and have their addresses taken in code,
# in tables and by vtables. An edit changes one to three things: a template's body or its data members, a class's layout,
# which instances a file uses, and how. After each one
# - the program prints what this script works out for it;
# - the fold, made from what the last one found, is what one from scratch gives (KPP_CHECK_FOLD=2), and in a second row of
#   edits the whole build is (--verify-incremental).
# usage: python3 compiler/tests/random_edits.py [KPP] [EDITS] [SEED] [OPTION...]   (KPP: compiler/build/kpp without one; the
# options are the builds': --incremental-link)
import os
import random
import subprocess
import sys
import tempfile

FILES = 7
TEMPLATES = """template<typename T>
struct Box
{
  T* p = nullptr;
%(member)s  void set(T* q) { this.p = q; }
  i32 weight() const { return this.p->value() * %(times)d; }
  T* get() const { return this.p; }
};

template<typename T>
i32 weigh(const T& t) { return t.value() + i32(sizeof(T)) * %(size)d; }

template<typename T>
i32 deep(const T& t) { return %(call)s + %(plus)d; }

template<typename T>
i32 pong(const T& t, i32 n);

template<typename T>
i32 ping(const T& t, i32 n) { return n == 0 ? t.value() : pong<T>(t, n - 1) + 1; }

template<typename T>
i32 pong(const T& t, i32 n) { return n == 0 ? t.value() + 1 : ping<T>(t, n - 1); }

template<typename F>
i32 apply(F f) { return f(5) + f(6); }

class Base
{
public:
  virtual ~Base() {}
  virtual i32 v() const = 0;
};
"""
MEMBERS = ['', '  i32 more = 7;\n', '  i64 more = 9;\n']
SIZES = [4, 8, 16]  # of a class with one i32 and each of those


class Program:
    def __init__(self, seed):
        self.random = random.Random(seed)
        self.templates = {'times': 2, 'size': 3, 'plus': 4, 'member': 0, 'direct': 0}
        self.files = [{'layout': i % 3, 'value': i % 2, 'box': 1, 'address': i % 2, 'table': int(i % 3 == 0), 'virtual': i % 2,
                       'lambda': 1, 'cycle': 1, 'cycle address': 0, 'other': i % 2, 'unused': 0} for i in range(FILES)]

    # One to three changes, and what they are.
    def edit(self):
        changes = []
        for _ in range(self.random.choice((1, 1, 1, 2, 3))):
            if self.random.random() < 0.2:
                where, values = 'the templates', self.templates
            else:
                file = self.random.randrange(FILES)
                where, values = 'f%d' % file, self.files[file]
            what = self.random.choice(list(values))
            values[what] = values[what] % 5 + 1 if what in ('times', 'size', 'plus') else (values[what] + 1) % (3 if what in ('layout', 'member') else 2)
            changes.append('%s: %s %d' % (where, what, values[what]))
        return ', '.join(changes)

    def file(self, i):
        f = self.files[i]
        text = 'struct S%d\n{\n  i32 a = %d;\n%s  i32 value() const { return this.a + %d; }\n};\n\n' % (i, i, MEMBERS[f['layout']], f['value'] + 1)
        if f['virtual']:
            text += 'class V%d : public Base\n{\npublic:\n  i32 v() const override { return deep(S%d()); }\n};\n\n' % (i, i)
        if f['table']:
            text += 'i32 (*const table%d[])(const S%d&) = {&weigh<S%d>, &deep<S%d>};\n\n' % (i, i, i, i)
        text += 'i32 f%d(i32 x)\n{\n  i32 r = x;\n' % i
        if not f['unused']:
            text += '  S%d s;\n' % i
            if f['box']:
                text += '  Box<S%d> b;\n  b.set(&s);\n  std::Vector<S%d*> many;\n  many.push_back(b.get());\n  r += b.weight() + i32(many.size());\n' % (i, i)
            text += '  i32 (*w)(const S%d&) = &weigh<S%d>;\n  r += w(s);\n' % (i, i) if f['address'] else '  r += weigh(s);\n'
            text += '  r += ping(s, 3);\n' if f['cycle'] else ''
            text += '  i32 (*c)(const S%d&, i32) = &ping<S%d>;\n  r += c(s, 4);\n' % (i, i) if f['cycle address'] else ''
            text += '  r += apply([&](i32 y) { return y + x; });\n' if f['lambda'] else ''
            text += '  r += deep(S%d());\n' % ((i + 1) % FILES) if f['other'] else ''
            text += '  r += table%d[1](s);\n' % i if f['table'] else ''
            text += '  V%d object;\n  const Base& base = object;\n  r += base.v();\n' % i if f['virtual'] else ''
        return text + '  return r;\n}\n'

    # What f<i>(i) returns.
    def result(self, i):
        t, f = self.templates, self.files[i]

        def value(j):
            return j + self.files[j]['value'] + 1

        def weigh(j):
            return value(j) + SIZES[self.files[j]['layout']] * t['size']

        def deep(j):
            return (value(j) if t['direct'] else weigh(j)) + t['plus']

        def ping(n):
            return value(i) if n == 0 else pong(n - 1) + 1

        def pong(n):
            return value(i) + 1 if n == 0 else ping(n - 1)

        if f['unused']:
            return i
        return (i + weigh(i) + (value(i) * t['times'] + 1) * f['box'] + ping(3) * f['cycle'] + ping(4) * f['cycle address'] +
                (11 + 2 * i) * f['lambda'] + deep((i + 1) % FILES) * f['other'] + deep(i) * (f['table'] + f['virtual']))

    def write(self, folder):
        t = self.templates
        texts = {'templates.kpp': TEMPLATES % {**t, 'member': MEMBERS[t['member']], 'call': 't.value()' if t['direct'] else 'weigh<T>(t)'},
                 'main.kpp': 'i32 main()\n{\n%s  return 0;\n}\n' % ''.join('  std::println(f%d(%d));\n' % (i, i) for i in range(FILES))}
        for i in range(FILES):
            texts['f%d.kpp' % i] = self.file(i)
        for name, text in texts.items():
            path = os.path.join(folder, name)
            if not os.path.exists(path) or open(path).read() != text:
                with open(path, 'w') as out:
                    out.write(text)


def edits(kpp, count, seed, verify, options):
    with tempfile.TemporaryDirectory() as folder:
        source, temporary = os.path.join(folder, 'src'), os.path.join(folder, 'tmp')
        os.makedirs(source)
        os.makedirs(temporary)
        environment = dict(os.environ, TMPDIR=temporary, KPP_CHECK_FOLD='1' if verify else '2', KPP_CHECK_PIECES='1', KPP_CHECK_BARRIER='1')
        program, change, folds = Program(seed), 'the first build', 0
        try:
            for step in range(count + 1):
                if step:
                    change = 'edit %d of seed %d (%s)' % (step, seed, program.edit())
                program.write(source)
                build = subprocess.run([kpp, '--server', *options, '--modules', '4', *(['--verify-incremental'] if verify else []), '--exe', './app', 'src'],
                                       cwd=folder, env=environment, stdin=subprocess.DEVNULL, capture_output=True, text=True)
                said = [l for l in build.stdout.split('\n') + build.stderr.split('\n') if 'KPP_CHECK_' in l or '--verify-incremental' in l or ' error: ' in l]
                folds += build.stderr.count('kpp: fold checked') + build.stdout.count('kpp: fold checked')
                if build.returncode or said:
                    return '%s: exit code %d\n%s' % (change, build.returncode, '\n'.join(said[:5]))
                printed = subprocess.run([os.path.join(folder, 'app')], capture_output=True, text=True).stdout.split()
                expected = [str(program.result(i)) for i in range(FILES)]
                if printed != expected:
                    return '%s: the program prints %s, not %s' % (change, printed, expected)
        finally:
            subprocess.run([kpp, '--stop-all-servers'], cwd=folder, env=environment, stdin=subprocess.DEVNULL, capture_output=True)
        return '' if verify or folds > count // 4 else 'only %d of %d builds folded from what the last one found' % (folds, count)


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, 'build', 'kpp'))
    count, seed = int(sys.argv[2]) if len(sys.argv) > 2 else 100, int(sys.argv[3]) if len(sys.argv) > 3 else 1
    failures = [f for f in (edits(kpp, count, seed, False, sys.argv[4:]), edits(kpp, count // 4, seed + 1, True, sys.argv[4:])) if f]
    for failure in failures:
        print('FAIL ' + failure)
    if not failures:
        print('random edits: %d builds print what they should, their folds as from scratch, and %d are as from scratch' % (count + 1, count // 4 + 1))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
