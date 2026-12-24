# ThreadSanitizer 19.1.7

The core of LLVM's race detector (its clocks, shadow words, traces and reports) for `--sanitize thread` on Windows
x86-64. `compiler/tsan/build.py` builds it into a static library with kpp's own part, `compiler/tsan/shadow.cpp` and
`windows.cpp`, which defines what LLVM's files for POSIX define elsewhere. Linux links LLVM's own prebuilt runtime, not this.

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
  - lib/tsan/rtl/tsan_rtl_access.cpp: an access outside the layout is counted, not recorded at another address's shadow.

To update: unpack the new archive's lib/ and LICENSE.TXT here, make the changes above that it lacks, run build.py until
it compiles (its lists of files) and an instrumented program links, then delete the files that no `.d` file in build.py's
output names. The version goes with the bundled clang's.
