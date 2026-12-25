"""Tests ThreadSanitizer's runtime for Windows (build.py): builds it, then builds and runs the programs in tests/ and the
specification's sanitize_thread snippets, many times each and with a closer look at their reports than their own runner's.

  python compiler/tsan/test.py --clang CLANG --kpp KPP [--starts N]

CLANG is as build.py's, whose target is the one tested; KPP a kpp.exe, which gets the runtime beside it. --starts: how many times each kpp program runs in each configuration (100)."""
import argparse
import concurrent.futures
import os
import pathlib
import re
import subprocess
import sys
import traceback

import build

TESTS = build.HERE / 'tests'
INSTRUMENT = ['-O1', '-Wall', '-Werror', '-Xclang', '-fsanitize=thread', '-mllvm',
              '-tsan-handle-cxx-exceptions=0']
LIBRARIES = ['-lpsapi', '-ldbghelp']

SPEC = build.HERE.parent / 'tests' / 'spec' / 'kpp'
SNIPPETS = '''annotated_order_is_clean atomic_wait_is_clean blocks_between_threads_are_clean condition_timeout_is_clean
condition_timeout_orders_nothing data_race_is_reported destructor_changing_vptr_is_reported
destructor_keeps_vptr_without_report detached_is_clean detached_race_is_reported lock_order_inversion_is_reported
lock_order_of_ended_locks_is_clean names_the_test_that_raced race_after_exceptions_is_reported
race_after_longjmps_is_reported race_in_a_heap_block_is_reported shared_mutex_is_clean
shared_mutex_writes_of_readers_are_reported suppressed_race_is_not_reported synchronized_is_clean thread_locals_are_clean
use_of_a_freed_block_is_reported
windows_block_freed_again_by_c_code_is_reported
windows_block_of_c_code_is_clean windows_c_library_locks_are_clean
windows_cpp_library_blocks_are_clean windows_cpp_library_locks_are_clean windows_cpp_library_own_delete_runs
windows_critical_section_is_clean windows_errno_is_clean
windows_event_timeout_orders_nothing windows_exit_beside_running_threads windows_handle_to_wait_alone_is_clean
windows_handles_are_clean windows_library_thread_locals_end windows_mains_thread_local_race_is_reported
windows_memory_mapped_again_is_clean windows_memory_where_a_stack_was_is_clean
windows_own_function_is_not_wrapped windows_pool_thread_is_clean
windows_pool_thread_race_is_reported windows_pool_work_is_clean windows_pulsed_event_is_clean
windows_race_where_a_stack_was_is_reported
windows_report_keeps_last_error windows_static_mutex_at_exit_is_clean windows_suspended_thread_is_clean
windows_thread_id_is_set_before_it_runs windows_too_deep_recursion_is_reported
windows_wild_pointer_is_reported windows_write_after_resume_is_reported write_after_atomic_notify_is_reported'''
# What a report says beside its being one.
MESSAGES = {'destructor_changing_vptr_is_reported': 'data race on vptr (ctor/dtor vs virtual call)',
            'lock_order_inversion_is_reported': 'lock-order-inversion (potential deadlock)',
            'race_in_a_heap_block_is_reported': 'Location is heap block of size 4000000 at ',
            'use_of_a_freed_block_is_reported': 'WARNING: ThreadSanitizer: heap-use-after-free',
            'windows_block_freed_again_by_c_code_is_reported': 'WARNING: ThreadSanitizer: heap-use-after-free',
            'windows_too_deep_recursion_is_reported': "FATAL: ThreadSanitizer: the program's calls are nested deeper than 65024",
            'windows_wild_pointer_is_reported': 'FATAL: ThreadSanitizer: the program accessed 0x123400000000'}
# Where the address of its race is in the heap block the report names.
OFFSETS = {'race_in_a_heap_block_is_reported': 3600000}
# The most functions the stacks of the main thread's and the other thread's access have.
STACKS = {'race_after_exceptions_is_reported': (3, 5), 'race_after_longjmps_is_reported': (3, 5)}
# The functions of kpp code its two accesses are in, in either order, each of which the report has to give a line of.
FUNCTIONS = {'condition_timeout_orders_nothing': 'kpp.main work', 'data_race_is_reported': 'kpp.main work',
             'destructor_changing_vptr_is_reported': 'Base::work Base::~Base', 'detached_race_is_reported': 'kpp.main work',
             'names_the_test_that_raced': 'bump races', 'race_after_exceptions_is_reported': 'write write',
             'race_after_longjmps_is_reported': 'write write', 'race_in_a_heap_block_is_reported': 'kpp.main work',
             'shared_mutex_writes_of_readers_are_reported': 'work work', 'use_of_a_freed_block_is_reported': 'kpp.main work',
             'windows_event_timeout_orders_nothing': 'kpp.main work', 'windows_pool_thread_race_is_reported': 'kpp.main work',
             'windows_race_where_a_stack_was_is_reported': 'kpp.main write',
             'windows_report_keeps_last_error': 'kpp.main work', 'windows_write_after_resume_is_reported': 'kpp.main work',
             'write_after_atomic_notify_is_reported': 'kpp.main work'}

failures = 0


def compiled(name, command, environment=None):
    """Whether a program's build succeeded: one that did not is a failure, and the other tests still run."""
    global failures
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=environment)
    if done.returncode:
        failures += 1
        print(f'FAILED: {name}: did not compile\n{done.stdout}')
    return done.returncode == 0


def offset_in_block(errors):
    """Where the first report's address is in the heap block it names."""
    address = re.search(r' of size \d+ at 0x(\w+) by ', errors)
    block = re.search(r'Location is heap block of size \d+ at 0x(\w+) ', errors)
    return int(address[1], 16) - int(block[1], 16) if address and block else None


def stacks_are_right(errors, most):
    """Whether the first report's two accesses are in the same function, and their stacks hold nothing that has ended."""
    stacks = [re.findall(r'^    #\d+ .*\((.*)\)$', part, re.MULTILINE) for part in errors.split('\n\n')[:2]]
    return len(stacks) == 2 and all(0 < len(s) <= m for s, m in zip(stacks, most)) and stacks[0][0] == stacks[1][0]


def racing_functions(errors):
    """The functions of the first report's two accesses, sorted: the innermost of kpp code that has a line in its file."""
    found = [re.search(r'^    #\d+ ([^( ]+).* \S.*\.kpp:\d+ \(', part, re.MULTILINE) for part in errors.split('\n\n')[:2]]
    return ' '.join(sorted(match[1] for match in found if match))


def run(name, command, code, expected, environment=None, offset=None, stacks=None, functions=None):
    """expected: the whole of the standard output; each text of a list has to be somewhere in the error output."""
    global failures
    if not command[0]:
        return False # (its build failed: counted there)
    output, messages = expected if isinstance(expected, tuple) else (expected, [])
    try:
        done = subprocess.run(command, capture_output=True, text=True, timeout=300, env={**os.environ, **(environment or {})})
    except subprocess.TimeoutExpired:
        failures += 1
        print(f'FAILED: {name}: did not end in 300 s')
        return False
    # (a test build names its tests by their file's path)
    printed = done.stdout.replace(f'{SPEC}{os.sep}', '')
    right = done.returncode == code and printed == output and all(text in done.stderr for text in messages)
    if not messages and done.stderr or offset is not None and offset_in_block(done.stderr) != offset:
        right = False
    if stacks and not stacks_are_right(done.stderr, stacks):
        right = False
    if functions and racing_functions(done.stderr) != functions:
        right = False
    if not right:
        failures += 1
        print(f'FAILED: {name}: exit code {done.returncode}, not {code}, or another output\n{done.stdout}{done.stderr}')
    return right


def test_options(name, program, directory):
    """TSAN_OPTIONS with a program that has one race, between main and work()."""
    suppressions = directory / 'suppressions.txt'
    for spelling in (str(suppressions), suppressions.as_posix(), f"'{suppressions}'", suppressions.name):
        suppressions.write_text('# a comment\n\ncalled_from_lib:nothing\nrace:^work()$\n', encoding='utf-8', newline='\r\n')
        run(f'{name}, suppressions={spelling}', [program], 0, ('', ['Matched 1 suppressions']),
            {'TSAN_OPTIONS': f'suppressions={spelling}:print_suppressions=1'})
    suppressions.write_text('race:another\n', encoding='utf-8')
    run(f'{name}, not suppressed', [program], 66, ('', ['WARNING: ThreadSanitizer: data race']),
        {'TSAN_OPTIONS': f'suppressions={suppressions}'})
    run(f'{name}, exitcode', [program], 5, ('', ['WARNING: ThreadSanitizer: data race']), {'TSAN_OPTIONS': 'exitcode=5'})
    run(f'{name}, profile_memory', [program], 66, ('', ['0s: RSS ']),
        {'TSAN_OPTIONS': 'profile_memory=stderr:ignore_noninstrumented_modules=1'})
    log = directory / 'report'
    run(f'{name}, log_path', [program], 66, '', {'TSAN_OPTIONS': f'log_path={log}'})
    written = list(directory.glob('report.*'))
    if len(written) != 1 or 'data race' not in written[0].read_text(encoding='utf-8'):
        global failures
        failures += 1
        print(f'FAILED: {name}, log_path: wrote {written}')
    for file in written:
        file.unlink()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--clang', required=True, type=pathlib.Path)
    parser.add_argument('--kpp', required=True, type=pathlib.Path)
    parser.add_argument('--starts', type=int, default=100)
    arguments = parser.parse_args()
    for tool in (arguments.clang, arguments.kpp):
        if not tool.is_file():
            print(f'FAILED: there is no {tool}')
            return 1
    out = build.beside(arguments.kpp)
    if subprocess.run([sys.executable, build.HERE / 'build.py', '--clang', arguments.clang, '--out', out],
                      stdout=subprocess.DEVNULL).returncode:
        print('FAILED: the runtime did not build')
        return 1
    library = build.library_in(out, arguments.clang)
    target = 'windows' if build.is_msvc(arguments.clang) else 'windows-gnu'
    programs = build.objects_of(arguments.clang) / 'tests'
    programs.mkdir(exist_ok=True)

    def compile(source, flags):
        program = programs / (pathlib.Path(source).stem + '.exe')
        return program if compiled(source, [arguments.clang, *flags, TESTS / source, library, *LIBRARIES, '-o', program]) else None

    os.environ.pop('TSAN_OPTIONS', None)
    run('layout and reset', [compile('shadow_test.cpp', [*build.FLAGS, '-Wno-unused-command-line-argument'])], 0,
        'layout and reset are right\n')
    mapping = compile('mapping.cpp', [*build.FLAGS, '-Wno-unused-command-line-argument'])
    run('regions while other threads map memory', [mapping], 0, 'wrong regions: 0\n')
    run('a block there is no memory for', [mapping, 'full'], 66,
        ('', ['ERROR: ThreadSanitizer failed to allocate 0x4001000 (67112960) bytes of LargeMmapAllocator']))
    run('a reset', [compile('reset.c', INSTRUMENT)], 0,
        'before: 1 1\nafter: 0 0\nagain: 1 1\nclocks ran out: 2\nsum: 7999998000000\n')
    run('an address outside the layout', [compile('outside.c', INSTRUMENT)], 0,
        ('6 a\n', ['WARNING: 6 accesses were not checked', 'the first: 0x50000000000']))
    crash = compile('crash.c', INSTRUMENT)
    for arguments_of_crash in ([], ['null']):
        run(f'a jump to {"null" if arguments_of_crash else "the shadow memory"}', [crash, *arguments_of_crash], 0xC0000005, '')
    run('a taken address', [compile('taken.c', INSTRUMENT)], 66,
        ('', ['cannot reserve the shadow memory at 0x100000000000-0x200000000000', '0x123400000000 is taken']))

    handles = compile('handles.c', INSTRUMENT)
    run('handles', [handles], 0, '1 1\n42 42 5\n43\n7\n0 1\n1 1\n')
    run('a wait that timed out', [handles, 'race'], 66, ('258 77\n', ['WARNING: ThreadSanitizer: data race']))
    run("a wait for an unseen thread with an ended one's id", [handles, 'unseen'], 66, ('2\n', ['WARNING: ThreadSanitizer: data race']))
    run('flushes by the background thread', [handles, 'long'], 0, ('1 1\n42 42 5\n43\n7\n0 1\n1 1\n', ['periodic memory flush']),
        {'TSAN_OPTIONS': 'flush_memory_ms=1:verbosity=1:atexit_sleep_ms=0'})

    heap = compile('heap.c', INSTRUMENT)
    run('the heap', [heap], 0, '0 9 7\n1 1\n0 5\na copy wide\n42 1 1\ndone\n')
    run('a block freed while in use', [heap, 'free'], 66,
        ('', ['WARNING: ThreadSanitizer: data race', 'kpp_tsan_free', 'Location is heap block of size 100 at ']), offset=0)
    run('a block that moved', [heap, 'moved'], 66,
        ('', ['WARNING: ThreadSanitizer: heap-use-after-free', 'kpp_tsan_realloc']))
    run('a block freed twice', [heap, 'twice'], 66,
        ('', ['WARNING: ThreadSanitizer: heap-use-after-free', 'kpp_tsan_free']))
    run('a block among many', [heap, 'inside'], 66, ('', ['Location is heap block of size 48 at ', 'kpp_tsan_malloc']),
        offset=20)
    kpp_programs = [(TESTS / 'single_thread.kpp', 7, '20000 item 777 199990000 999998000001 1000\n'),
                    (TESTS / 'reports_while_threads_end.kpp', 66, ('400\n', ['WARNING: ThreadSanitizer: data race']))]
    for name in SNIPPETS.split():
        source = SPEC / f'sanitize_thread_{name}.kpp'
        code = re.search(r'^// exit: 66$', source.read_text(encoding='utf-8'), re.MULTILINE)
        output = source.with_suffix('.expected')
        output = output.read_text(encoding='utf-8') if output.exists() else ''
        message = MESSAGES.get(name, 'WARNING: ThreadSanitizer: data race')
        kpp_programs.append((source, 66, (output, [message])) if code else (source, 0, output))
    for source, code, expected in kpp_programs:
        snippet = source.stem.removeprefix('sanitize_thread_')
        is_test = '\n// kpp: --tests ' in source.read_text(encoding='utf-8')
        for mode in ([], ['--release']):
            name = f'{source.stem} {mode[0] if mode else "--debug"}'
            program = programs / (source.stem + '.exe')
            program.unlink(missing_ok=True)
            c_library = []
            c_source = next((file for file in (source.with_suffix('.c'), source.with_suffix('.cpp')) if file.exists()), None)
            if c_source:
                c_library = ['--lib', programs / (source.stem + '.o')]
                # (the define: Visual Studio 2022's clang takes a newer Visual C++'s headers where that is installed too)
                cpp_flags = ['-std=c++17', '-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH'] if c_source.suffix == '.cpp' else []
                if not compiled(name, [arguments.clang, *cpp_flags, '-O1', '-c', c_source, '-o', c_library[1]]):
                    continue
                if c_source.suffix == '.cpp' and target == 'windows-gnu': # (an msvc object names its C++ library itself)
                    c_library += ['--lib', '-l:libc++.a', '--lib', '-l:libunwind.a']
            if not compiled(name, [arguments.kpp, '--target', target, '--sanitize', 'thread', *mode, *c_library,
                            *(['--tests'] if is_test else []), '--exe', program, source],
                            {**os.environ, 'KPP_CLANG': arguments.clang.as_posix()}):
                continue
            # (a program whose threads still run waits a second for their races at its end: not a hundred times)
            with concurrent.futures.ThreadPoolExecutor(8) as pool:
                passed = sum(pool.map(lambda _: run(name, [program, *(['--jobs', '0'] if is_test else [])], code, expected,
                                                    {'TSAN_OPTIONS': 'atexit_sleep_ms=0'}, OFFSETS.get(snippet), STACKS.get(snippet),
                                                    FUNCTIONS.get(snippet)),
                                      range(arguments.starts)))
            print(f'{name}: {passed} of {arguments.starts} starts are right', flush=True)
            if snippet == 'data_race_is_reported':
                test_options(name, program, programs)
    print(f'{failures} FAILED' if failures else 'ALL PASSED')
    return failures != 0


if __name__ == '__main__':
    try:
        code = main()
    except Exception as error:
        traceback.print_exc(file=sys.stdout)
        print(f'FAILED: {type(error).__name__}: {error}')
        code = 1
    sys.exit(code)
