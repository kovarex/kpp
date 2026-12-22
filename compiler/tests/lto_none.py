#!/usr/bin/env python3
# An optimized build without LTO (--lto none, docs/build.md "Whole-program optimization", docs/compile-speed.md "Release
# builds"): each module has copies of the short functions of the others that it calls. A program whose files are in modules of
# their own is built, and
# - a short function is defined in one module and copied (available_externally) into the one that calls it, whose object does
#   not name it any more: it is inlined there. So is a [[forceinline]] one of any length; a [[noinline]] one and one with a
#   static variable are not copied. Of two instances whose code is the same, the module calls the one kept;
# - the objects and the executable are the same with 1, 2 and 8 threads, how many modules the program has included;
# - an edit of a short function's body through a compile server compiles its module and those with a copy of it, and
#   gives the objects a build from scratch gives;
# - no link of it optimizes, --lto thin's does, and the program prints the same, built one way after the other too;
#   --lto none --via-cpp is an error.
# usage: python3 compiler/tests/lto_none.py [KPP]   (a Linux host; KPP: compiler/build/kpp without one)
import os
import re
import subprocess
import sys
import tempfile

SHAPES = """i32 area(i32 width, i32 height)
{
  i32 cells = width * height;
  if (cells > 100)
    cells = 100;
  return cells + %d;
}

i32 counted()
{
  static i32 count = 0;
  return ++count;
}

[[noinline]] i32 apart(i32 a)
{
  return a * 3;
}

[[forceinline]] i32 mixed(i32 a)
{
""" + ''.join('  a = (a ^ (a >> %d)) * %d + 1;\n' % (i % 13 + 1, 2 * i + 3) for i in range(40)) + """  return a;
}
"""
BOXES = """struct Meters
{
  i32 value = 0;
};

struct Seconds
{
  i32 value = 0;
};

template<typename T>
struct Box
{
  i32 twice() const
  {
    i32 both = this.item.value;
    both += this.item.value;
    return both;
  }

  T item;
};

i32 boxes(i32 a)
{
  return Box<Meters>{{a}}.twice() + Box<Seconds>{{a + 1}}.twice();
}
"""
MAIN = """i32 main()
{
  std::println(area(3, 4), " ", counted(), " ", counted(), " ", apart(2), " ", mixed(1), " ", boxes(5), " ", Box<Seconds>{{7}}.twice());
  return 0;
}
"""


def expected(more):
    a = 1
    for i in range(40):
        a = ((a ^ (a >> (i % 13 + 1))) * (2 * i + 3) + 1) & 0xFFFFFFFF
        a -= (a & 0x80000000) << 1
    return '%d 1 2 6 %d 22 14\n' % (12 + more, a)


class Folder:
    """A folder with the program's sources, and its builds as ./app there."""

    def __init__(self, kpp, path, more):
        self.kpp, self.path = kpp, path
        os.makedirs(os.path.join(path, 'src'))
        os.makedirs(os.path.join(path, 'tmp'))
        self.environment = dict(os.environ, TMPDIR=os.path.join(path, 'tmp'))
        for name, text in [('shapes.kpp', SHAPES % more), ('boxes.kpp', BOXES), ('main.kpp', MAIN)]:
            self.write(name, text)

    def write(self, name, text):
        with open(os.path.join(self.path, 'src', name), 'w') as out:
            out.write(text)

    def build(self, *options):
        return subprocess.run([self.kpp, '--quiet', '--release', *options, '--exe', './app', 'src'], cwd=self.path, env=self.environment,
                              stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    def read(self, name):
        path = os.path.join(self.path, name)
        return open(path, 'rb').read() if os.path.exists(path) else b''

    def files(self, end):
        """The files app.K + end by module."""
        found = {}
        for name in os.listdir(self.path):
            if match := re.fullmatch(r'app\.(\d+)' + re.escape(end), name):
                found[int(match[1])] = self.read(name)
        return found

    def printed(self):
        return subprocess.run([os.path.join(self.path, 'app')], capture_output=True, text=True).stdout


def wrong(folder, built, what, more, failures):
    """Whether a build failed or its program prints something else."""
    if built.returncode or built.stdout:
        failures.append('%s: exit code %d: %s' % (what, built.returncode, built.stdout))
        return True
    if (said := folder.printed()) != expected(more):
        failures.append('%s: the program printed %r, not %r' % (what, said, expected(more)))
        return True
    return False


def placed(texts, name):
    """The modules that define a function, and those with a copy of it."""
    definitions, copies = [], []
    for k, text in texts.items():
        if match := re.search(r'^define (.*?)@"?%s"?\(' % re.escape(name), text.decode(), re.M):
            (copies if 'available_externally' in match[1] else definitions).append(k)
    return definitions, copies


def main():
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build', 'kpp'))
    failures = []
    with tempfile.TemporaryDirectory() as root:
        # More modules than files: each file has its own.
        one = Folder(kpp, os.path.join(root, 'one'), 1)
        if wrong(one, one.build('--server', '--modules', '256'), 'the first build', 1, failures):
            print('FAIL: ' + failures[0])
            return 1
        texts, objects = one.files('.ll'), one.files('.o')
        (caller, *_), _ = placed(texts, 'main') if placed(texts, 'main')[0] else ([None], None)
        for name, copied in [('area(int32, int32)', True), ('mixed(int32)', True), ('boxes(int32)', True), ('counted()', False), ('apart(int32)', False)]:
            definitions, copies = placed(texts, name)
            if len(definitions) != 1 or copies != ([caller] if copied else []) or caller in definitions:
                failures.append('%s is defined in modules %s and copied into %s; its caller is in %s' % (name, definitions, copies, caller))
            if (name.encode() in objects[caller]) == copied:
                failures.append("%s: the caller's object %s it" % (name, 'still names' if copied else 'does not name'))
        twice = {name: placed(texts, name) for name in ('Box<Meters>::twice() const', 'Box<Seconds>::twice() const')}
        kept = [name for name, (definitions, _) in twice.items() if definitions]
        called = [name for name in twice if any(re.search(r' (call|invoke) .*@"%s"\(' % re.escape(name), text.decode()) for text in texts.values())]
        if len(kept) != 1 or called != kept or caller not in twice[kept[0]][1]:
            failures.append('of the two instances with the same code, defined and copied %s, called are %s' % (twice, called))
        if b'-flto' in one.read('app.link.rsp'):
            failures.append('the link optimizes: ' + one.read('app.link.rsp').decode())

        # An edit through the compile server: which objects are made again, and that they are as from scratch.
        definitions, copies = placed(texts, 'area(int32, int32)')
        written = {k: os.stat(os.path.join(one.path, 'app.%d.o' % k)).st_mtime_ns for k in objects}
        one.write('shapes.kpp', SHAPES % 2)
        if not wrong(one, one.build('--server', '--modules', '256'), 'after an edit', 2, failures):
            again = sorted(k for k in objects if os.stat(os.path.join(one.path, 'app.%d.o' % k)).st_mtime_ns != written[k])
            if again != sorted(definitions + copies):
                failures.append('an edit of a function defined in module %s and copied into %s compiled %s again' % (definitions, copies, again))
            scratch = Folder(kpp, os.path.join(root, 'scratch'), 2)
            if not wrong(scratch, scratch.build('--modules', '256'), 'the edited program from scratch', 2, failures):
                other, now = scratch.files('.o'), one.files('.o')
                if differing := [k for k in sorted(set(other) | set(now)) if other.get(k) != now.get(k)]:
                    failures.append('after the edit, the objects of modules %s are not those of a build from scratch' % differing)
        subprocess.run([kpp, '--stop-all-servers'], cwd=one.path, env=one.environment, stdin=subprocess.DEVNULL, capture_output=True)

        # The same program whatever the threads.
        builds = {}
        for threads in (1, 2, 8):
            folder = Folder(kpp, os.path.join(root, 'threads%d' % threads), 1)
            if not wrong(folder, folder.build('-j', str(threads)), '-j %d' % threads, 1, failures):
                builds[threads] = (folder.files('.o'), folder.read('app'))
        for threads in builds:
            if builds[threads] != builds[min(builds)]:
                failures.append('-j %d gives %d modules and -j %d %d: another program' % (threads, len(builds[threads][0]), min(builds), len(builds[min(builds)][0])))

        thin = Folder(kpp, os.path.join(root, 'thin'), 1)
        if not wrong(thin, thin.build('--lto', 'thin', '--modules', '4'), '--lto thin', 1, failures) and b'-flto=thin' not in thin.read('app.link.rsp'):
            failures.append("--lto thin: the link does not optimize: " + thin.read('app.link.rsp').decode())
        if not wrong(thin, thin.build('--lto', 'none', '--modules', '4'), '--lto none after --lto thin', 1, failures):
            if kept := [k for k, text in thin.files('.o').items() if text.startswith(b'BC')]:
                failures.append('--lto none after --lto thin: modules %s are still bitcode' % kept)
        cpp = thin.build('--lto', 'none', '--via-cpp')
        if cpp.returncode != 2 or '--via-cpp' not in cpp.stdout:
            failures.append('--lto none --via-cpp: exit code %d: %s' % (cpp.returncode, cpp.stdout))
    for line in failures:
        print('FAIL: ' + line)
    print('lto none: %s' % ('%d failures' % len(failures) if failures else 'short functions are copied to their callers and inlined, an edit compiles '
                            'the modules with a copy, the same program with 1, 2 and 8 threads'))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
