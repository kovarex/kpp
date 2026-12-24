"""Builds ThreadSanitizer's runtime for Windows x86-64 (windows-gnu): LLVM's core (third_party/tsan) with kpp's Windows
part (the .cpp files beside this one), as one static library.

  python compiler/tsan/build.py --clang CLANG [--out DIR]

CLANG is llvm-mingw's clang 19 (a kpp release's bin/clang.exe), with llvm-ar beside it. Prints the library's path, which
KPP_TSAN_WINDOWS takes (docs/build.md, "Sanitizers")."""
import argparse
import concurrent.futures
import os
import pathlib
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
LIB = HERE.parent / 'third_party' / 'tsan' / 'lib'

TSAN = '''debugging external fd flags ignoreset interface interface_ann interface_atomic md5 mman mutexset report rtl
rtl_access rtl_mutex rtl_proc rtl_report rtl_thread stack_trace suppressions symbolize sync vector_clock'''
COMMON = '''allocator allocator_checks allocator_report common common_libcdep deadlock_detector1 file flag_parser flags
libc mutex printf stack_store stackdepot stacktrace stacktrace_libcdep stacktrace_printer suppressions symbolizer
symbolizer_libbacktrace symbolizer_libcdep symbolizer_markup symbolizer_report symbolizer_win termination
thread_registry unwind_win win'''
SOURCES = ([LIB / 'tsan' / 'rtl' / f'tsan_{name}.cpp' for name in TSAN.split()] +
           [LIB / 'sanitizer_common' / f'sanitizer_{name}.cpp' for name in COMMON.split()] +
           [HERE / name for name in ('heap.cpp', 'locks.cpp', 'shadow.cpp', 'symbols.cpp', 'threads.cpp', 'windows.cpp')])

# -fms-extensions: LLVM's own flag for MinGW (__pragma, __declspec). -fno-builtin: internal_memset must not become a call
# of memset. Static locals and pure virtual functions must not ask for a C++ runtime: a kpp program links none.
FLAGS = ['--target=x86_64-w64-windows-gnu', '-std=c++17', '-O2', '-g', '-msse4.2', '-fms-extensions', '-fno-builtin',
         '-fno-exceptions', '-fno-rtti', '-fno-threadsafe-statics', '-fno-stack-protector', '-funwind-tables', '-Wall',
         '-Werror', '-Wno-unused-function', '-Wno-format', '-Wno-gnu', '-Wno-unknown-pragmas', '-DSANITIZER_GO=0',
         '-DSANITIZER_DEBUG=0', '-DTSAN_CONTAINS_UBSAN=0', '-DWINVER=0x0A00', '-D_WIN32_WINNT=0x0A00',
         f'-I{LIB}', f'-I{LIB / "tsan" / "rtl"}', f'-I{HERE}']


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--clang', required=True, type=pathlib.Path)
    parser.add_argument('--out', type=pathlib.Path, default=HERE.parent / 'build' / 'tsan')
    arguments = parser.parse_args()
    out = arguments.out.resolve()
    out.mkdir(parents=True, exist_ok=True)

    def compile(source):
        target = out / (source.stem + '.o')
        run = subprocess.run([arguments.clang, *FLAGS, '-MD', '-c', source, '-o', target], capture_output=True, text=True)
        return target, run.returncode, run.stderr

    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        results = list(pool.map(compile, SOURCES))
    for _, _, messages in results:
        sys.stderr.write(messages)
    if any(code for _, code, _ in results):
        return 1

    library = out / 'libkpp_tsan-x86_64-w64-windows-gnu.a'
    library.unlink(missing_ok=True) # (llvm-ar adds to an archive that is there, a removed source's object with it)
    archiver = arguments.clang.with_name('llvm-ar.exe')
    if subprocess.run([archiver, 'rcs', library, *(target for target, _, _ in results)]).returncode:
        return 1
    print(library.as_posix())
    return 0


if __name__ == '__main__':
    sys.exit(main())
