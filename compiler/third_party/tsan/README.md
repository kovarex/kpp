# ThreadSanitizer 19.1.7

The core of LLVM's race detector (its clocks, shadow words, traces and reports) for `--sanitize thread` on Windows
x86-64. `compiler/tsan/build.py` builds it into a static library with kpp's own part, the `.cpp` files of
`compiler/tsan`, which define what LLVM's files for POSIX define elsewhere. Linux links LLVM's own prebuilt runtime, not this.

- Source: LLVM 19.1.7, the version of the clang whose pass writes the calls into it (docs/build.md, "Sanitizers"), from
  https://github.com/llvm/llvm-project/releases/download/llvmorg-19.1.7/compiler-rt-19.1.7.src.tar.xz, SHA-256
  c12b6e764202c615c1a3af9a13d477846878757ae0e29e5f8979215a6958fffc.
- Kept, at their places in the archive: LICENSE.TXT and, of lib/, the files build.py compiles and the ones those include.
- Licence: the Apache License 2.0 with LLVM Exceptions, as kpp (LICENSE.TXT).
- kpp's changes, each marked `kpp:` where it is:
  - lib/tsan/rtl/tsan_trace.h: `Trace::local_head` starts as null (LLVM's cdfdb06c9155, after 19): a thread that ends
    without an event read it uninitialized.
  - lib/tsan/rtl/tsan_rtl.cpp: `profile_memory`'s stdout and stderr are `kStdoutFd` and `kStderrFd`, since a file is a
    handle, not a number, on Windows and the line did not compile.
  - lib/tsan/rtl/tsan_platform.h, tsan_rtl.h: `MappingWindows`, the memory layout of a Windows process, and
    `IsOutsideLayout`.
  - lib/tsan/rtl/tsan_rtl.cpp: a reset calls `ResetShadowMemory` (shadow.cpp), not a `memset` of the whole shadow.
  - lib/tsan/rtl/tsan_rtl_access.cpp: an access outside the layout is counted, not recorded at another address's shadow
    (one of the shadow itself stops the program);
    the shadow of a large range is zeroed by its pages (`ZeroShadowRange`, shadow.cpp), as elsewhere, not written whole.
  - lib/tsan/rtl/tsan_interface.inc, tsan_rtl.h: `__tsan_func_entry` makes a thread known that the program did not start
    (`EnterForeignThread`, threads.cpp), and tsan_report.cpp says so of it, not that it is a GCD worker.
  - lib/tsan/rtl/tsan_rtl.h: a report keeps the program's `GetLastError` (`ScopedLastError`, threads.cpp).
  - lib/tsan/rtl/tsan_rtl.cpp: a page nothing may touch ends the record of a thread's calls, which `FuncEntry` has no check
    for: a program that nests more stops with a message (shadow.cpp), not in whatever memory comes next.
  - lib/tsan/rtl/tsan_rtl_report.cpp: a stack ends at `main` or `wmain`, or where the runtime starts a thread, however many
    frames of the C library's start are below.
  - lib/sanitizer_common/sanitizer_internal_defs.h: `SANITIZER_WEAK_DEFAULT_IMPL` is weak on Windows too, so that a program
    can define `__tsan_on_report` and the others. For msvc clang gets clang's definitions (`THREADLOCAL`, `LIKELY`), not
    cl's: with `__declspec(thread)` tsan_rtl.h does not compile.
  - lib/sanitizer_common/sanitizer_symbolizer_win.cpp: a stack has the functions inlined at an address too
    (`AddInlinedFrames`, symbols.cpp), DbgHelp is told of the modules (`LoadSymbolsOf`), as finding them itself takes
    the loader's lock, and names are UTF-8 (`ToUtf8`; sanitizer_dbghelp.h has DbgHelp's functions for UTF-16).
  - lib/sanitizer_common/sanitizer_flag_parser.cpp: the colon after a drive's letter does not end an option's value.
  - lib/sanitizer_common/sanitizer_suppressions.cpp: a suppressions file with Windows' line ends may have empty lines.
  - lib/sanitizer_common/sanitizer_win.cpp: `internal_start_thread` and `internal_join_thread` were empty. An aligned
    region is committed inside a larger reservation, which stays, not freed and mapped again: another thread could take the
    address in between.
  - lib/sanitizer_common/sanitizer_common.cpp: memory that cannot be mapped or unmapped ends the program after the message,
    without the list of modules: that needs the internal allocator's lock, which the caller may hold.

To update: unpack the new archive's lib/ and LICENSE.TXT here, make the changes above that it lacks, run build.py until
it compiles (its lists of files) and an instrumented program links, then delete the files that no `.d` file in build.py's
output names. The version goes with the bundled clang's.
