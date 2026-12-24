# Step 2: build the runtime

A static library with the C++ side of TSan for Windows x86-64. The first of the two risky steps.

## Do

1. Vendor LLVM 19.1.7's needed files into `compiler/third_party/tsan/`, unchanged, with LLVM's licence and a README in
   rpmalloc's form (source, version, hash, how to update). Keep changes as listed patches, `local_head`'s fix first.
2. Start from the file list in LLVM's `tsan/go/build.bat`, without `tsan_go.cpp` and with `SANITIZER_GO=0`. Add
   `tsan_interface.cpp`, `tsan_interface_ann.cpp`, `tsan_symbolize.cpp`, `tsan_debugging.cpp` and
   `sanitizer_symbolizer_win.cpp`, then what the linker still asks for.
3. Leave out `tsan_interceptors_posix.cpp`. Write kpp's own Windows files for what it and the POSIX platform files
   define: `InitializeInterceptors`, the shadow set-up (step 3), `__tsan_memcpy`, `__tsan_memmove` and `__tsan_memset`.
4. Look at `tsan_mman.cpp` (TSan's allocator, which step 5 does not use for the program) and `tsan_rtl_amd64.S` (setjmp
   and ELF or Mach-O directives): replace or leave out.
5. A build script beside it, with the bundled clang: no exceptions, no RTTI, a C interface only.

Try it with `KPP_TSAN_WINDOWS=<the library's path>` and `--sanitize thread` (docs/build.md, "Sanitizers").

## Risk

Unknown amount of POSIX assumptions in the C++ side. If the change list grows past what can be carried to the next LLVM
version, stop and reconsider: the fallback is building with `SANITIZER_GO=1` and writing the C++ entry points over it.

## Done when

The library links with an instrumented program with no undefined symbol, and `__tsan_init` starts.
