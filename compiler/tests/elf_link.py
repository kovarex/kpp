#!/usr/bin/env python3
# An unoptimized program's link on Linux (docs/compile-speed.md, "The link"): kpp runs ld.lld itself, with the arguments that
# clang's driver gives it for EXE.link.rsp's lines (Driver/ModuleCompile.cpp, askElfLink and elfLinkCommand). A program of
# several modules is built in a folder whose name has spaces:
# - EXE.link.lld.rsp is there, and clang given EXE.link.rsp links the same file, byte for byte;
# - with a clang that does not answer (a script that fails for `-###`), the link goes through clang, and there is no
#   EXE.link.lld.rsp;
# - a link that fails is an error of the build with the linker's message.
# usage: python3 compiler/tests/elf_link.py [KPP]   (a Linux host; KPP: compiler/build/kpp without one)
import os
import re
import subprocess
import sys
import tempfile

PART = """i32 part%d(i32 value)
{
  return value + %d;
}
"""
MAIN = """i32 main()
{
  std::println(part1(1) + part2(2) + part3(3));
  return 0;
}
"""


def printed(exe):
    return subprocess.run([exe], capture_output=True, text=True).stdout if os.path.exists(exe) else ''


def main():
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build', 'kpp'))
    failures = []
    with tempfile.TemporaryDirectory() as folder:
        work = os.path.join(folder, 'a name with spaces')
        os.makedirs(os.path.join(work, 'src'))
        for file, text in [('part%d.kpp' % n, PART % (n, 10 * n)) for n in (1, 2, 3)] + [('main.kpp', MAIN)]:
            with open(os.path.join(work, 'src', file), 'w') as f:
                f.write(text)

        def build(exe, *more, **environment):
            return subprocess.run([kpp, *more, '--modules', '4', '--exe', os.path.join(work, exe), os.path.join(work, 'src')], cwd=work,
                                  env=dict(os.environ, **environment), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

        def contents(exe):
            path = os.path.join(work, exe)
            return open(path, 'rb').read() if os.path.exists(path) else b''

        built = build('app')
        clang = re.search(r'^toolchain: (.+?) \(', built.stdout, re.M)
        if built.returncode or not clang:
            print('FAIL: the build exited %d: %s' % (built.returncode, built.stdout))
            return 1
        if printed(os.path.join(work, 'app')) != '66\n':
            failures.append('the program printed ' + repr(printed(os.path.join(work, 'app'))))
        if not os.path.exists(os.path.join(work, 'app.link.lld.rsp')):
            failures.append('no app.link.lld.rsp: the link went through clang')
        with open(os.path.join(work, 'app.link.rsp')) as f:
            lines = f.read()
        linked = contents('app')
        os.remove(os.path.join(work, 'app'))
        through = subprocess.run([clang[1], '@' + os.path.join(work, 'app.link.rsp')], cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if through.returncode or not linked or contents('app') != linked:
            failures.append('clang given app.link.rsp links another file (exit %d): %s\n%s' % (through.returncode, through.stdout, lines))

        # (kpp looks for ld.lld beside clang and on PATH, which may have only ld.lld-19)
        os.mkdir(os.path.join(folder, 'silent'))
        silent = os.path.join(folder, 'silent', 'clang')
        linker = subprocess.run([clang[1], '-print-prog-name=ld.lld'], capture_output=True, text=True).stdout.strip()
        os.symlink(linker, os.path.join(folder, 'silent', 'ld.lld'))
        with open(silent, 'w') as f:
            f.write('#!/bin/sh\ncase " $* " in *" -### "*) exit 1;; esac\nexec "%s" "$@"\n' % clang[1])
        os.chmod(silent, 0o755)
        built = build('other', KPP_CLANG=silent)
        if built.returncode or printed(os.path.join(work, 'other')) != '66\n' or os.path.exists(os.path.join(work, 'other.link.lld.rsp')):
            failures.append('with a clang that does not answer (exit %d%s): %s' %
                            (built.returncode, ', with an other.link.lld.rsp' if os.path.exists(os.path.join(work, 'other.link.lld.rsp')) else '', built.stdout))

        built = build('failing', '--lib', os.path.join(work, 'missing.a'))
        if built.returncode == 0 or 'missing.a' not in built.stdout:
            failures.append('a library that is not there (exit %d): %s' % (built.returncode, built.stdout))
    for line in failures:
        print('FAIL: ' + line)
    print('elf link: %s' % ('%d failures' % len(failures) if failures else 'ld.lld run directly links what clang does, and clang does where its driver does not answer'))
    return 1 if failures else 0


sys.exit(main())
