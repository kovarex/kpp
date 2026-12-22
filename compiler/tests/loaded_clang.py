#!/usr/bin/env python3
# The C and C++ files of a project on Linux compiled by copies of a clang loaded once (docs/build.md, "How a project builds";
# host::LoadedProgram). A project with a C library of more files than are started at once is built with copies alone
# (KPP_LOADED_CLANG=1), without any (=0), and as usual:
# - copies compile all files, none, and any number of them, and the program prints the same;
# - the objects are the same, byte for byte;
# - a file that does not compile fails the build with clang's message;
# - with a clang that is a script, every file is compiled by a process of its own.
# usage: python3 compiler/tests/loaded_clang.py [KPP]   (a Linux host; KPP: compiler/build/kpp without one)
import os
import re
import shutil
import subprocess
import sys
import tempfile

BUILD = """void build(Project& project)
{
  CLibrary& parts = project.cLibrary("parts");
  parts.source("c");
  parts.include("c");
  Executable& app = project.executable("app", {"src"});
  app.link("parts");
  app.cInclude("c");
}
"""
MAIN = """extern "C" import "sum.h";

int main()
{
  std::println(sum());
  return 0;
}
"""


def main():
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build', 'kpp'))
    count = 3 * os.cpu_count() + 5
    failures = []
    with tempfile.TemporaryDirectory() as folder:
        work = os.path.join(folder, 'a project')

        def write(file, text):
            os.makedirs(os.path.dirname(os.path.join(work, file)), exist_ok=True)
            with open(os.path.join(work, file), 'w') as f:
                f.write(text)

        write('build.kpp', BUILD)
        write('src/main.kpp', MAIN)
        write('c/sum.h', '#pragma once\nint sum(void);\n')
        for n in range(count):
            write('c/part%d.c' % n, '#include <string.h>\nint part%d(void)\n{\n  return (int)strlen("%s");\n}\n' % (n, 'x' * n))
        calls = ''.join('int part%d(void);\n' % n for n in range(count)) + '#include "sum.h"\nint sum(void)\n{\n  return '
        write('c/sum.c', calls + ' + '.join('part%d()' % n for n in range(count)) + ';\n}\n')

        # What a build from an empty build/ says, how many files copies compiled, what the program prints, and the objects.
        def build(**environment):
            shutil.rmtree(os.path.join(work, 'build'), ignore_errors=True)
            built = subprocess.run([kpp, 'app', 'debug', '--no-server'], cwd=work, env=dict(os.environ, KPP_STEP_TIMES='1', **environment),
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            copies = re.search(r'^kpp C libraries: (\d+) files compiled, (\d+) of them by copies', built.stdout, re.M)
            objects = {}
            for path, _, files in os.walk(os.path.join(work, 'build')):
                for file in files:
                    if re.fullmatch(r'c_(part\d+|sum)_c\.o', file):
                        with open(os.path.join(path, file), 'rb') as f:
                            objects[file] = f.read()
            exe = os.path.join(work, 'build', 'debug', 'app')
            said = subprocess.run([exe], capture_output=True, text=True).stdout if os.path.exists(exe) else ''
            return built, [int(n) for n in copies.groups()] if copies else None, said, objects

        loaded, own, usual = build(KPP_LOADED_CLANG='1'), build(KPP_LOADED_CLANG='0'), build()
        for what, (built, copies, said, objects) in [('with copies', loaded), ('without', own), ('as usual', usual)]:
            if built.returncode or said != '%d\n' % (count * (count - 1) // 2) or len(objects) != count + 1 or not copies or copies[0] != count + 1:
                failures.append('%s: exit %d, %d objects, files and copies %s, the program printed %r: %s' %
                                (what, built.returncode, len(objects), copies, said, built.stdout))
        if loaded[1] and loaded[1][1] != loaded[1][0]:
            failures.append('KPP_LOADED_CLANG=1: %d of %d files were compiled by copies: %s' % (loaded[1][1], loaded[1][0], loaded[0].stdout))
        if own[1] and own[1][1]:
            failures.append('KPP_LOADED_CLANG=0: %d files were compiled by copies' % own[1][1])
        different = [name for name in own[3] if loaded[3].get(name) != own[3][name] or usual[3].get(name) != own[3][name]]
        if different:
            failures.append('the copies made other objects: ' + ' '.join(sorted(different)))

        version = subprocess.run([kpp, '--version'], capture_output=True, text=True).stdout
        real = re.search(r'^toolchain: (.+?) \(', version, re.M).group(1) # (the clang on PATH may be too old for kpp)
        os.mkdir(os.path.join(folder, 'script'))
        for tool in ('ld.lld', 'llvm-ar'): # (kpp looks for them beside clang and on PATH, which may have only ld.lld-19)
            path = subprocess.run([real, '-print-prog-name=' + tool], capture_output=True, text=True).stdout.strip()
            os.symlink(path, os.path.join(folder, 'script', tool))
        script = os.path.join(folder, 'script', 'clang')
        with open(script, 'w') as f:
            f.write('#!/bin/sh\nexec "%s" "$@"\n' % real)
        os.chmod(script, 0o755)
        built, copies, said, _ = build(KPP_CLANG=script, KPP_LOADED_CLANG='1')
        if built.returncode or said != own[2] or not copies or copies[1]:
            failures.append('a clang that is a script: exit %d, files and copies %s, the program printed %r: %s' % (built.returncode, copies, said, built.stdout))

        write('c/part%d.c' % (count - 1), 'int part%d(void)\n{\n  return nothing;\n}\n' % (count - 1))
        built = build(KPP_LOADED_CLANG='1')[0]
        if not built.returncode or "undeclared identifier 'nothing'" not in built.stdout:
            failures.append('a file with an error: exit %d: %s' % (built.returncode, built.stdout))
    for failure in failures:
        print('FAIL: ' + failure)
    print('loaded clang: %s' % ('%d failure(s)' % len(failures) if failures else 'ok, %d of %d files by copies as usual' % (usual[1][1], usual[1][0])))
    return 1 if failures else 0


sys.exit(main())
