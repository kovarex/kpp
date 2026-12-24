"""Tests ThreadSanitizer's runtime for Windows (build.py): builds it, then builds and runs the programs in tests/ and the
specification's snippets it is ready for, whose own runner has no such runtime.

  python compiler/tsan/test.py --clang CLANG --kpp KPP [--starts N]

CLANG is as build.py's, KPP a kpp.exe. --starts: how many times each kpp program runs in each configuration (100)."""
import argparse
import concurrent.futures
import os
import pathlib
import re
import subprocess
import sys

import build

TESTS = build.HERE / 'tests'
INSTRUMENT = ['--target=x86_64-w64-windows-gnu', '-O1', '-Wall', '-Werror', '-Xclang', '-fsanitize=thread', '-mllvm',
              '-tsan-handle-cxx-exceptions=0']
LIBRARIES = ['-lpsapi', '-ldbghelp']

SPEC = build.HERE.parent / 'tests' / 'spec' / 'kpp'
SNIPPETS = '''atomic_wait_is_clean blocks_between_threads_are_clean condition_timeout_is_clean
condition_timeout_orders_nothing data_race_is_reported detached_is_clean detached_race_is_reported
lock_order_of_ended_locks_is_clean race_after_exceptions_is_reported race_after_longjmps_is_reported
race_in_a_heap_block_is_reported shared_mutex_is_clean
shared_mutex_writes_of_readers_are_reported synchronized_is_clean thread_locals_are_clean use_of_a_freed_block_is_reported
windows_pool_thread_is_clean windows_pool_thread_race_is_reported write_after_atomic_notify_is_reported'''
# What a report says beside its being one.
MESSAGES = {'race_in_a_heap_block_is_reported': 'Location is heap block of size 4000000 at ',
            'use_of_a_freed_block_is_reported': 'WARNING: ThreadSanitizer: heap-use-after-free'}
# Where the address of its race is in the heap block the report names.
OFFSETS = {'race_in_a_heap_block_is_reported': 3600000}
# The most functions the stacks of the main thread's and the other thread's access have (a release build inlines some).
STACKS = {'race_after_exceptions_is_reported': (4, 6), 'race_after_longjmps_is_reported': (4, 6)}

failures = 0


def offset_in_block(errors):
    """Where the first report's address is in the heap block it names."""
    address = re.search(r' of size \d+ at 0x(\w+) by ', errors)
    block = re.search(r'Location is heap block of size \d+ at 0x(\w+) ', errors)
    return int(address[1], 16) - int(block[1], 16) if address and block else None


def stacks_are_right(errors, most):
    """Whether the first report's two accesses are in the same function, and their stacks hold nothing that has ended."""
    stacks = [re.findall(r'^    #\d+ .*\((.*)\)$', part, re.MULTILINE) for part in errors.split('\n\n')[:2]]
    return len(stacks) == 2 and all(0 < len(s) <= m for s, m in zip(stacks, most)) and stacks[0][0] == stacks[1][0]


def run(name, command, code, expected, environment=None, offset=None, stacks=None):
    """expected: the whole of the standard output; each text of a list has to be somewhere in the error output."""
    global failures
    output, messages = expected if isinstance(expected, tuple) else (expected, [])
    done = subprocess.run(command, capture_output=True, text=True, timeout=300, env={**os.environ, **(environment or {})})
    right = done.returncode == code and done.stdout == output and all(text in done.stderr for text in messages)
    if not messages and done.stderr or offset is not None and offset_in_block(done.stderr) != offset:
        right = False
    if stacks and not stacks_are_right(done.stderr, stacks):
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

    handles = compile('handles.c', INSTRUMENT)
    run('handles', [handles], 0, '1 1\n42 42 5\n43\n7\n0 1\n1 1\n')
    run('a wait that timed out', [handles, 'race'], 66, ('258 77\n', ['WARNING: ThreadSanitizer: data race']))
    run('flushes by the background thread', [handles, 'long'], 0, ('1 1\n42 42 5\n43\n7\n0 1\n1 1\n', ['periodic memory flush']),
        {'TSAN_OPTIONS': 'flush_memory_ms=1:verbosity=1:atexit_sleep_ms=0'})

    heap = compile('heap.c', INSTRUMENT)
    run('the heap', [heap], 0, '0 9 7\n1 1\n0 5\na copy wide\n42 1 1\ndone\n')
    run('a block freed while in use', [heap, 'free'], 66,
        ('', ['WARNING: ThreadSanitizer: data race', 'kpp_tsan_free', 'Location is heap block of size 100 at ']), offset=0)
    run('a block that moved', [heap, 'moved'], 66,
        ('', ['WARNING: ThreadSanitizer: heap-use-after-free', 'kpp_tsan_realloc']))
    run('a block among many', [heap, 'inside'], 66, ('', ['Location is heap block of size 48 at ', 'kpp_tsan_malloc']),
        offset=20)
    kpp_programs = [(TESTS / 'single_thread.kpp', 7, '20000 item 777 199990000 999998000001 1000\n'),
                    (TESTS / 'reports_while_threads_end.kpp', 66, ('400\n', ['WARNING: ThreadSanitizer: data race']))]
    for name in SNIPPETS.split():
        source = SPEC / f'sanitize_thread_{name}.kpp'
        code = re.search(r'^// exit: (\d+)$', source.read_text(encoding='utf-8'), re.MULTILINE)
        output = source.with_suffix('.expected')
        output = output.read_text(encoding='utf-8') if output.exists() else ''
        message = MESSAGES.get(name, 'WARNING: ThreadSanitizer: data race')
        kpp_programs.append((source, 66, (output, [message])) if code else (source, 0, output))
    for source, code, expected in kpp_programs:
        for mode in ([], ['--release']):
            name = f'{source.stem} {mode[0] if mode else "--debug"}'
            program = programs / (source.stem + '.exe')
            program.unlink(missing_ok=True)
            c_library = []
            if source.with_suffix('.c').exists():
                c_library = ['--lib', programs / (source.stem + '.o')]
                subprocess.run([arguments.clang, '--target=x86_64-w64-windows-gnu', '-O1', '-c', source.with_suffix('.c'), '-o', c_library[1]],
                               check=True)
            subprocess.run([arguments.kpp, '--target', 'windows-gnu', '--sanitize', 'thread', *mode, *c_library, '--exe', program, source],
                           check=True, stdout=subprocess.DEVNULL,
                           env={**os.environ, 'KPP_TSAN_WINDOWS': library.as_posix(), 'KPP_CLANG': arguments.clang.as_posix()})
            # (a program whose threads still run waits a second for their races at its end: not a hundred times)
            with concurrent.futures.ThreadPoolExecutor(8) as pool:
                passed = sum(pool.map(lambda _: run(name, [program], code, expected, {'TSAN_OPTIONS': 'atexit_sleep_ms=0'},
                                                    OFFSETS.get(source.stem.removeprefix('sanitize_thread_')),
                                                    STACKS.get(source.stem.removeprefix('sanitize_thread_'))),
                                      range(arguments.starts)))
            print(f'{name}: {passed} of {arguments.starts} starts are right', flush=True)
    print(f'{failures} FAILED' if failures else 'ALL PASSED')
    return failures != 0


if __name__ == '__main__':
    sys.exit(main())
