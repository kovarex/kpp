#!/usr/bin/env python3
# An unoptimized program's link on Linux (docs/compile-speed.md, "The link"): kpp runs ld.lld itself, with the arguments that
# clang's driver gives it for EXE.link.rsp's lines (Driver/ModuleCompile.cpp, askElfLink and elfLinkCommand). A program of
# several modules is built in a folder whose name has spaces:
# - EXE.link.lld.rsp is there, and clang given EXE.link.rsp links the same file, byte for byte;
# - with a clang that does not answer (a script that fails for `-###`), the link goes through clang, and there is no
#   EXE.link.lld.rsp;
# - a link that fails is an error of the build with the linker's message;
# - the same program built with another import cache, whose files another process makes, is the same file.
# And a project with a C library, whose file is compiled only once clang's driver has answered: its first build runs ld.lld
# itself too.
# And its builds after its first: ld.lld is started beside kpp's build and reads its arguments from a pipe
# (Project/Build.cpp, host::EarlyProgram). Such a build links the program with its edit; one that changes nothing, or
# whose compile fails, says nothing of the linker, which it ends.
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


PROJECT = """void build(Project& project)
{
  CLibrary& extra = project.cLibrary("extra");
  extra.source("c");
  Executable& app = project.executable("app", {"src"});
  app.link("extra");
}
"""


def project(kpp, clang, folder, failures):
    work = os.path.join(folder, 'a project')
    tools = os.path.join(folder, 'tools')
    log = os.path.join(folder, 'linked')
    asked = os.path.join(folder, 'asked')
    os.makedirs(os.path.join(work, 'src'))
    os.makedirs(os.path.join(work, 'c'))
    os.makedirs(tools)
    linker = subprocess.run([clang, '-print-prog-name=ld.lld'], capture_output=True, text=True).stdout.strip()
    # clang's driver is told to take its programs from tools/ first, whose ld.lld writes down how it was run. The library's file
    # waits for the driver's answer to the question for the linker's arguments.
    driver = '"%s" -B "%s" "$@"' % (clang, tools)
    script = """case "$*" in
*-###*) %s; code=$?; : > "%s"; exit $code;;
*extra.c*) n=0; while [ ! -e "%s" ] && [ $n -lt 100 ]; do sleep 0.1; n=$((n + 1)); done;;
esac
exec %s""" % (driver, asked, asked, driver)
    for name, text in [('ld.lld', 'echo "$@" >> "%s"\nexec "%s" "$@"' % (log, linker)), ('clang', script)]:
        with open(os.path.join(tools, name), 'w') as f:
            f.write('#!/bin/sh\n' + text + '\n')
        os.chmod(os.path.join(tools, name), 0o755)
    archiver = os.path.join(os.path.dirname(os.path.realpath(clang)), 'llvm-ar') # (kpp looks for it beside clang, then on PATH)
    if os.path.exists(archiver):
        os.symlink(archiver, os.path.join(tools, 'llvm-ar'))

    def build(main):
        for file, text in [('build.kpp', PROJECT), ('c/extra.c', 'int extra(void) { return 100; }\n'), ('src/part1.kpp', PART % (1, 10)), ('src/main.kpp', main)]:
            path = os.path.join(work, file)
            if not os.path.exists(path) or open(path).read() != text:
                with open(path, 'w') as f:
                    f.write(text)
        open(log, 'w').close()
        built = subprocess.run([kpp, 'app', 'debug', '--no-server'], cwd=work, env=dict(os.environ, KPP_CLANG=os.path.join(tools, 'clang')),
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        with open(log) as f:
            return built, f.read().split('\n')[:-1]

    program = 'extern "C" i32 extra();\n\ni32 main()\n{\n  std::println(part1(%s) + extra());\n  return 0;\n}\n'
    # How each build runs the linker: 'itself' with a response file, 'early' with the pipe; 'ended' is a start that nothing
    # links with (the kill may come before the script has written its line).
    ways = {'itself': lambda runs: len(runs) == 1 and runs[0].startswith('@') and '@/dev/fd/' not in runs[0],
            'early': lambda runs: len(runs) == 1 and '@/dev/fd/' in runs[0],
            'ended': lambda runs: all('@/dev/fd/' in run for run in runs)}
    for what, value, way in [('the first build', '1', 'itself'), ('an edit', '2', 'early'), ('no change', '2', 'ended'), ('an edit again', '3', 'early'),
                             ('an edit with an error', 'nothing', 'ended')]:
        built, runs = build(program % value)
        said = printed(os.path.join(work, 'build', 'debug', 'app'))
        if (value == 'nothing') != bool(built.returncode) or value != 'nothing' and said != '%d\n' % (int(value) + 110) or not ways[way](runs) or \
           'ld.lld' in built.stdout.replace('clang and ld.lld', ''):
            failures.append('a project, %s (exit %d): the program printed %r; ld.lld was run as %s; %s' % (what, built.returncode, said, runs, built.stdout))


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

        kept = os.path.join(folder, 'kept')
        os.mkdir(kept)
        built = build('app', TMPDIR=kept)
        if built.returncode or not os.listdir(os.path.join(kept, 'kpp-imports')) or contents('app') != linked:
            failures.append('another import cache (exit %d) gives another file: %s' % (built.returncode, built.stdout))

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
        project(kpp, clang[1], folder, failures)
    for line in failures:
        print('FAIL: ' + line)
    print('elf link: %s' % ('%d failures' % len(failures) if failures else 'ld.lld run directly links what clang does, and clang does where its driver does not answer'))
    return 1 if failures else 0


sys.exit(main())
