#!/usr/bin/env python3
# A release build's ThinLTO link (docs/compile-speed.md, "Release builds"; Driver/BackEnds.cpp): kpp runs the modules' back ends
# itself, and keeps the object of each one that an edit does not reach. EXE.backends/ran says how many it ran. A program of a few
# files in eight modules is built after edits, each time it does what its text says, and every object that is kept is compared with
# what its back end writes now (KPP_CHECK_BACK_ENDS). The back ends that run:
# - at the first build all, and none where nothing changed or an edit is taken back;
# - one for the body of a function that no other module imports, though others import from its module, or for lines added above it;
# - two for the body of a function that a second module imports, or for lines added above it;
# - one, too, where the other module imports a function that is another's alias, or one with a static variable, and these stay as they are.
# Where C code compiled for ThinLTO takes part, or a back end does not run, lld makes the whole link.
# usage: python3 compiler/tests/thin_link.py [KPP]   (KPP: compiler/build/kpp without one)
import os
import re
import shutil
import subprocess
import sys
import tempfile

SUFFIX = '.exe' if os.name == 'nt' else ''

# (first() and shared() are in one module, second() and third() in another, which imports shared(); main() is in a third)
FILES = {
    'first.kpp': """[[noinline]] i32 first(i32 n)
{
  i32 sum = 0;
  for (i32 i = 0; i < n; ++i)
    sum += shared(i) * 3;
  return sum;
}
""",
    'second.kpp': """[[noinline]] i32 second(i32 n)
{
  i32 sum = 1;
  for (i32 i = 0; i < n; ++i)
    sum += shared(i) ^ 5;
  return sum;
}
""",
    'third.kpp': """[[noinline]] i32 third(i32 n)
{
  i32 sum = 2;
  for (i32 i = 0; i < n; ++i)
    sum = sum * 7 + i;
  return sum;
}
""",
    'shared.kpp': """i32 shared(i32 n)
{
  i32 all = n;
  while (all > 10)
    all = all / 2 + 1;
  return all + 100;
}
""",
    'main.kpp': """i32 main() { return (first(5) + second(5) + third(5)) % 251; }
""",
}


# (counted<Left>() and counted<Right>() have the same code, so that a release build writes one of them as the other's alias. first()'s
# module has them, and summed(); second() is in another)
IMPORTS = {
    'first.kpp': """[[noinline]] i32 first(i32 n)
{
  i32 sum = 0;
  for (i32 i = 0; i < n; ++i)
    sum += counted(Left{i}) * 3 + summed(i);
  return sum;
}
""",
    'second.kpp': """[[noinline]] i32 second(i32 n)
{
  i32 sum = 1;
  for (i32 i = 0; i < n; ++i)
    sum = sum * 5 + counted(Right{i}) - counted(Left{i * 7}) + summed(i);
  return sum;
}
""",
    'counted.kpp': """struct Left
{
  i32 held;
};
struct Right
{
  i32 held;
};
template<typename T>
i32 counted(const T& t)
{
  i32 all = t.held;
  while (all > 10)
    all = all / 2 + 1;
  return all + 100;
}
i32 summed(i32 n)
{
  static i32 sum = 20;
  sum += n;
  return sum;
}
""",
    'main.kpp': """i32 main()
{
  const i32 before = first(5);
  return (before + second(5)) % 251;
}
""",
}


# What the first program's exit code is: its functions, with the constants that the edits change.
def expected(times=3, more=100, factor=7, extra=0):
    def shared(n):
        while n > 10:
            n = n // 2 + 1
        return n + more
    first, second, third = 0, 1, 2
    for i in range(5):
        first += shared(i) * times
        second += shared(i) ^ 5
        third = third * factor + i
    return (first + second + third + extra) % 251


# What the second one's is.
def imported(times=3, start=20, more=100):
    def counted(n):
        while n > 10:
            n = n // 2 + 1
        return n + more
    total = start
    first, second = 0, 1
    for i in range(5):
        total += i
        first += counted(i) * times + total
    for i in range(5):
        total += i
        second = second * 5 + counted(i) - counted(i * 7) + total
    return (first + second) % 251


def main():
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build', 'kpp' + SUFFIX))
    version = subprocess.run([kpp, '--version'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout
    line = re.search(r'^toolchain: (.+)', version, re.M).group(1) # (the clang on PATH may be too old for kpp; its path may hold ` (x86)`)
    clang = next(line[:end.start()] for end in re.finditer(r' \(', line) if shutil.which(line[:end.start()]))
    failures = []
    with tempfile.TemporaryDirectory() as folder:
        source = os.path.join(folder, 'source')
        os.makedirs(source)
        environment = dict(os.environ, TMPDIR=folder, KPP_CHECK_BACK_ENDS='1')

        def write(files):
            for name, text in files.items():
                path = os.path.join(source, name)
                if not os.path.exists(path) or open(path).read() != text:
                    with open(path, 'w', newline='\n') as out:
                        out.write(text)

        # A build of files, which must run so many back ends ("8 of 8"; a text that EXE.backends/ran begins with) and return code.
        def build(what, name, files, ran, code, *options, env=environment):
            write(files)
            exe = os.path.join(folder, name + SUFFIX)
            told = os.path.join(exe + '.backends', 'ran')
            if os.path.exists(told):
                os.remove(told)
            done = subprocess.run([kpp, source, '--exe', exe, '--release', '--no-std', '--modules', '8', '--quiet', *options], env=env,
                                  stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            if done.returncode != 0:
                failures.append('%s: the build: exit code %d\n%s' % (what, done.returncode, done.stdout))
                return
            says = open(told).read() if os.path.exists(told) else 'nothing'
            if not says.startswith(ran):
                failures.append('%s: the back ends that ran: %s, expected: %s' % (what, says, ran))
            returned = subprocess.run([exe]).returncode
            if returned != code:
                failures.append('%s: the program returns %d, expected: %d' % (what, returned, code))

        times = dict(FILES, **{'first.kpp': FILES['first.kpp'].replace('* 3', '* 4')})
        factor = dict(times, **{'third.kpp': FILES['third.kpp'].replace('* 7', '* 9')})
        more = dict(factor, **{'shared.kpp': FILES['shared.kpp'].replace('100', '200')})
        build('the first build', 'plain', FILES, '8 of 8', expected())
        build('the same again', 'plain', FILES, '0 of 8', expected())
        build('a body in a module that another imports from', 'plain', times, '1 of 8', expected(4))
        build('a body in a module that imports', 'plain', factor, '1 of 8', expected(4, factor=9))
        build('a body that two modules have', 'plain', more, '2 of 8', expected(4, 200, 9))
        build('that edit taken back', 'plain', factor, '0 of 8', expected(4, factor=9))
        build('all edits taken back', 'plain', FILES, '0 of 8', expected())

        def lower(name):
            return dict(FILES, **{name: '// a line\n// and another\n' + FILES[name]})
        build('with debug information', 'lines', FILES, '8 of 8', expected(), '--debug-info')
        build('lines above a function that no other module imports', 'lines', lower('first.kpp'), '1 of 8', expected(), '--debug-info')
        build('lines above one that another module imports', 'lines', lower('shared.kpp'), '2 of 8', expected(), '--debug-info')

        times = dict(IMPORTS, **{'first.kpp': IMPORTS['first.kpp'].replace('* 3', '* 4')})
        start = dict(times, **{'counted.kpp': IMPORTS['counted.kpp'].replace('= 20', '= 30')})
        more = dict(start, **{'counted.kpp': start['counted.kpp'].replace('100', '200')})
        source = os.path.join(folder, 'other')
        os.makedirs(source)
        build('an alias and a static variable that another module imports', 'imports', IMPORTS, '8 of 8', imported())
        build('a body beside them', 'imports', times, '1 of 8', imported(4))
        build("the static variable's first value", 'imports', start, '2 of 8', imported(4, 30))
        build('the body that the alias stands for', 'imports', more, '2 of 8', imported(4, 30, 200))
        build('these edits taken back', 'imports', IMPORTS, '0 of 8', imported())
        source = os.path.join(folder, 'source')

        # C code that takes part in ThinLTO: what each module imports is decided for all of the link's modules together.
        c = os.path.join(folder, 'extra.c')
        with open(c, 'w') as out:
            out.write('int extra(int n) { return n * 2; }\n')
        with_c = dict(FILES, **{'main.kpp': 'extern "C" i32 extra(i32 n);\ni32 main() { return (first(5) + second(5) + third(5) + extra(20)) % 251; }\n'})
        compiled = subprocess.run([clang, '-O2', '-flto=thin', '-c', c, '-o', c + '.o'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if compiled.returncode != 0:
            failures.append('the C code: exit code %d\n%s' % (compiled.returncode, compiled.stdout))
        else:
            build('with C code compiled for ThinLTO', 'joined', with_c, 'lld alone: other bitcode', expected(extra=40), '--lib', c + '.o')

        # A clang that compiles, links and runs no back end.
        if os.name != 'nt':
            broken = os.path.join(folder, 'broken', 'clang')
            os.makedirs(os.path.dirname(broken))
            for tool in ('ld.lld', 'llvm-ar'): # (kpp looks for them beside clang and on PATH, which may have only ld.lld-19)
                beside = subprocess.run([clang, '-print-prog-name=' + tool], stdout=subprocess.PIPE, text=True).stdout.strip()
                os.symlink(beside, os.path.join(os.path.dirname(broken), tool))
            with open(broken, 'w') as out:
                out.write('#!/bin/sh\ncase "$*" in *-fthinlto-index*) echo "no back ends here" >&2; exit 1;; esac\nexec "%s" "$@"\n' % clang)
            os.chmod(broken, 0o755)
            build('with a clang that runs no back end', 'alone', FILES, 'lld alone: the back end of', expected(), env=dict(environment, KPP_CLANG=broken))
    for failure in failures:
        print('FAILED: ' + failure)
    if not failures:
        print('a ThinLTO link in its parts: only the back ends that an edit reaches run')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
