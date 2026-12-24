"""Tests ThreadSanitizer's runtime for Windows (build.py): builds it, then builds and runs the programs in tests/.

  python compiler/tsan/test.py --clang CLANG --kpp KPP [--starts N]

CLANG is as build.py's, KPP a kpp.exe. --starts: how many times the kpp program runs in each configuration (100)."""
import argparse
import os
import pathlib
import subprocess
import sys

import build

TESTS = build.HERE / 'tests'
INSTRUMENT = ['--target=x86_64-w64-windows-gnu', '-O1', '-Wall', '-Werror', '-Xclang', '-fsanitize=thread', '-mllvm',
              '-tsan-handle-cxx-exceptions=0']
LIBRARIES = ['-lpsapi', '-ldbghelp']

failures = 0


def run(name, command, code, expected, environment=None):
    """expected: the whole of the standard output; each text of a list has to be somewhere in the error output."""
    global failures
    output, messages = expected if isinstance(expected, tuple) else (expected, [])
    done = subprocess.run(command, capture_output=True, text=True, timeout=300, env={**os.environ, **(environment or {})})
    right = done.returncode == code and done.stdout == output and all(text in done.stderr for text in messages)
    if not messages and done.stderr:
        right = False
    if not right:
        failures += 1
        print(f'FAILED: {name}: exit code {done.returncode}, not {code}, or another output\n{done.stdout}{done.stderr}')
    return right


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--clang', required=True, type=pathlib.Path)
    parser.add_argument('--kpp', required=True, type=pathlib.Path)
    parser.add_argument('--starts', type=int, default=100)
    arguments = parser.parse_args()
    out = build.HERE.parent / 'build' / 'tsan'
    if subprocess.run([sys.executable, build.HERE / 'build.py', '--clang', arguments.clang, '--out', out],
                      stdout=subprocess.DEVNULL).returncode:
        return 1
    library = out / 'libkpp_tsan-x86_64-w64-windows-gnu.a'
    programs = out / 'tests'
    programs.mkdir(exist_ok=True)

    def compile(source, flags):
        program = programs / (pathlib.Path(source).stem + '.exe')
        subprocess.run([arguments.clang, *flags, TESTS / source, library, *LIBRARIES, '-o', program], check=True)
        return program

    os.environ.pop('TSAN_OPTIONS', None)
    run('layout and reset', [compile('shadow_test.cpp', [*build.FLAGS, '-Wno-unused-command-line-argument'])], 0,
        'layout and reset are right\n')
    run('a reset', [compile('reset.c', INSTRUMENT)], 0,
        'before: 1 1\nafter: 0 0\nagain: 1 1\nclocks ran out: 2\nsum: 7999998000000\n')
    run('an address outside the layout', [compile('outside.c', INSTRUMENT)], 0,
        ('6 a\n', ['WARNING: 6 accesses were not checked', 'the first: 0x50000000000']))
    run('a taken address', [compile('taken.c', INSTRUMENT)], 66,
        ('', ['cannot reserve the shadow memory at 0x100000000000-0x200000000000', '0x123400000000 is taken']))

    for mode in ([], ['--release']):
        name = f'single_thread {mode[0] if mode else "--debug"}'
        program = programs / 'single_thread.exe'
        program.unlink(missing_ok=True)
        subprocess.run([arguments.kpp, '--target', 'windows-gnu', '--sanitize', 'thread', *mode, '--exe', program,
                        TESTS / 'single_thread.kpp'], check=True, stdout=subprocess.DEVNULL,
                       env={**os.environ, 'KPP_TSAN_WINDOWS': library.as_posix(), 'KPP_CLANG': arguments.clang.as_posix()})
        passed = sum(run(name, [program], 7, '20000 item 777 199990000 999998000001 1000\n') for _ in range(arguments.starts))
        print(f'{name}: {passed} of {arguments.starts} starts are right')
    print(f'{failures} FAILED' if failures else 'ALL PASSED')
    return failures != 0


if __name__ == '__main__':
    sys.exit(main())
