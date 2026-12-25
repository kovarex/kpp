"""Builds ThreadSanitizer's runtime for Windows x86-64: LLVM's core (third_party/tsan) with kpp's Windows
part (the .cpp files beside this one), as one static library.

  python compiler/tsan/build.py --clang CLANG [--out DIR]

The library is for CLANG's own target: windows-gnu with llvm-mingw's clang 19 (a kpp release's bin/clang.exe), msvc with
Visual Studio's (VC/Tools/Llvm/x64/bin/clang.exe; compiler/build.cmd builds this one). It goes into DIR, else where
compiler/build/kpp.exe looks for it (docs/build.md, "Sanitizers"). Prints its path."""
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
           [HERE / name for name in ('addresses.cpp', 'delete.cpp', 'delete_aligned.cpp', 'heap.cpp', 'locks.cpp', 'shadow.cpp', 'symbols.cpp', 'thread_locals.cpp', 'threads.cpp', 'waits.cpp', 'windows.cpp')])

# -fms-extensions: LLVM's own flag for MinGW (__pragma, __declspec). -fno-builtin: internal_memset must not become a call
# of memset. Static locals and pure virtual functions must not ask for a C++ runtime: a kpp program links none.
FLAGS = ['-std=c++17', '-O2', '-g', '-msse4.2', '-fms-extensions', '-fno-builtin',
         '-fno-exceptions', '-fno-rtti', '-fno-threadsafe-statics', '-fno-stack-protector', '-funwind-tables', '-Wall',
         '-Werror', '-Wno-unused-function', '-Wno-format', '-Wno-gnu', '-Wno-unknown-pragmas', '-DSANITIZER_GO=0',
         '-DSANITIZER_DEBUG=0', '-DTSAN_CONTAINS_UBSAN=0', '-DWINVER=0x0A00', '-D_WIN32_WINNT=0x0A00',
         f'-I{LIB}', f'-I{LIB / "tsan" / "rtl"}', f'-I{HERE}']


def is_msvc(clang):
    return 'windows-msvc' in subprocess.run([clang, '-print-target-triple'], check=True, capture_output=True, text=True).stdout


def beside(kpp):
    """Where a kpp.exe looks for the runtime."""
    return kpp.parent / 'lib' / 'clang' / '19' / 'lib' / 'windows'


def objects_of(clang):
    return HERE.parent / 'build' / 'tsan' / ('msvc' if is_msvc(clang) else 'windows-gnu')


def library_in(out, clang):
    return out / ('kpp_tsan-x86_64.lib' if is_msvc(clang) else 'libkpp_tsan-x86_64.a')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--clang', required=True, type=pathlib.Path)
    parser.add_argument('--out', type=pathlib.Path)
    arguments = parser.parse_args()
    clang = arguments.clang
    out = (arguments.out or beside(HERE.parent / 'build' / 'kpp.exe')).resolve()
    out.mkdir(parents=True, exist_ok=True)
    objects = objects_of(clang)
    objects.mkdir(parents=True, exist_ok=True)

    def compile(source):
        target = objects / (source.stem + '.o')
        run = subprocess.run([clang, *FLAGS, '-MD', '-c', source, '-o', target], capture_output=True, text=True)
        return target, run.returncode, run.stderr

    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        results = list(pool.map(compile, SOURCES))
    for _, _, messages in results:
        sys.stderr.write(messages)
    if any(code for _, code, _ in results):
        return 1

    library = library_in(out, clang)
    library.unlink(missing_ok=True) # (llvm-ar adds to an archive that is there, a removed source's object with it)
    archive = ([clang.with_name('llvm-lib.exe'), '/nologo', f'/out:{library}'] if is_msvc(clang) else
               [clang.with_name('llvm-ar.exe'), 'rcs', library])
    if subprocess.run([*archive, *(target for target, _, _ in results)]).returncode:
        return 1
    print(library.as_posix())
    return 0


if __name__ == '__main__':
    sys.exit(main())
