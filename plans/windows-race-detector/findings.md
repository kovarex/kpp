# Findings

Checked 2026-12-24 with kpp 0.2.3298 (its clang 19), Visual Studio 2022 Build Tools' clang 19.1.5, LLVM 19.1.7's
compiler-rt sources and Go's master branch.

## The compiler side works

- clang's driver refuses `-fsanitize=thread` for Windows. `-Xclang -fsanitize=thread` runs the pass anyway.
- **Real kpp programs go through it.** Two programs (one with exceptions, one the "synchronized is clean" spec), for
  windows-gnu and msvc, each gave an object file with about 8,060 instrumented reads, 4,560 writes and 270 atomic
  operations, the standard library's included. The IR came from `--emit-llvm`, with `sanitize_thread` added to each
  function by a script. Nothing was linked or run.
- **It needs `-mllvm -tsan-handle-cxx-exceptions=0`.** Without it all four stop with "Scoped EH not supported"
  (`EscapeEnumerator.cpp`): kpp's functions use `__C_specific_handler` on both toolchains. With it, a function left by
  an exception never calls `__tsan_func_exit` (step 6).
- Entry points these programs need: `__tsan_init`, `func_entry`, `func_exit`, `read` and `write` of 1, 2, 4, 8 bytes and
  their `unaligned_` forms, `memcpy`, `memmove`, `memset`, and `atomic8/32/64` operations and fences. Other programs
  will add 16-bit and 16-byte ones and `vptr_read`/`vptr_update`.
- **The pass breaks code inside Windows handlers and cleanups, silently.** Its `__tsan_*` calls get no `"funclet"` operand
  bundle there, and LLVM's back end takes such a call as unreachable, so a catch's body stops at its first instrumented
  access (in an optimized build the program crashes). With the bundles added to the instrumented IR by hand, the same
  program is right (tried once: a debug build, msvc, clang 22.1.3). Broken with clang 19.1.7 for windows-gnu and 22.1.3
  for msvc; pending spec `kpp/sanitize_thread_on_windows_handler_runs`.
- An optimized (ThinLTO) build links only when the runtime has every function the pass declares, called or not:
  `volatile_`, `unaligned_volatile_` and `read_write` forms, 128-bit atomics, `ignore_thread_begin`/`end`. The spec
  `kpp/sanitize_thread_on_windows_calls_the_runtime.c` is a stand-in runtime with all of them.
- C functions kpp declares are not dllimport (they go through the import thunk); only a few in code kpp writes itself
  are (`RaiseException`, `FlsAlloc`). The renaming drops the dllimport, as the runtime is linked in.
- Static local guards and `callOnce` use atomics, so they need nothing special.

## The runtime side is missing

- LLVM has no C++ TSan runtime for Windows: `tsan_platform_windows.cpp` is three empty functions, and the only Windows
  memory layout is Go's.
- Go's race detector supports windows/amd64 with the same core (licensing.md), so the core compiles and runs there.
- Traps in LLVM 19.1.7's sources, found by reading:
  - `MmapFixedNoReserve` only reserves memory on 64-bit Windows outside Go. Something must commit shadow pages; ASan
    does it in an exception handler (`asan_win.cpp`, `ShadowExceptionHandler`).
  - Resetting the shadow calls `ZeroMmapFixedRegion`, a `memset` of the whole range on Windows. With a C++ sized shadow
    that would touch terabytes.
  - `MemoryRangeSet` writes the shadow of a whole range on Windows, where Linux remaps large ones: slow for big blocks.
  - `Trace.local_head` is not initialized, which can crash when a thread ends without an event. Fixed later in LLVM
    (cdfdb06c9155); Go carries the patch.
  - A heap block in a report is looked up in TSan's own allocator, so blocks from the system's heap need another way.

## What building the runtime showed (step 2)

- **LLVM's C++ side compiles for windows-gnu nearly unchanged**: in 51 files one place needed a change (`memprof_fd`), plus
  `-fms-extensions`, LLVM's own flag for MinGW. `local_head`'s fix is the second and last patch. `SANITIZER_GO=1` is not
  needed.
- LLVM's files for POSIX were missing a dozen functions, in `compiler/tsan/windows.cpp`. An optimized build also asks for
  the pass's functions kpp never calls (`volatile_`, `read_write`): they stop the program.
- `__tsan_init` runs through flags, allocator, platform and interceptor set-up, debug and release, and stops at the shadow
  memory. Nothing past that has run: no access, thread start, report or `__tsan_memcpy`.
- Not written, each stopping the program with a message unless said otherwise:

| Function in windows.cpp | Step |
|---|---|
| `InitializeShadowMemory` | 3 |
| `ImitateTlsWrite` (asked for only when a thread's start gives a TLS range) | 4 |
| The background thread (`memory_limit_mb`, `flush_memory_ms`): LLVM's `internal_start_thread` does nothing on Windows | 4 |
| `JavaHeapBlock`: a report's heap block; prints a note and goes on, so that step 4's reports work | 5 |
| `WriteMemoryProfile`, `called_from_lib` suppressions, `ignore_noninstrumented_modules` | 7 |

- For step 3: the layout in use is still Linux's `Mapping48AddressSpace`. TSan's own allocator (`tsan_mman.cpp`, unchanged,
  with no block of the program in it) takes its fixed addresses from `kHeapMemBeg` there: keep them out of the shadow.
  `ReleaseMemoryPagesToOS` tries `VirtualFree(MEM_RELEASE)` first, so a range that starts where a reservation does gives
  back the whole reservation (read, not run).
- For step 4: the entry points take `cur_thread()`, which is null in a thread the runtime was not told of, so its first
  instrumented access crashes (read, not run). `__tsan_memcpy`, `memmove` and `memset` only copy there.
- For step 5: `OnUserAlloc` and `OnUserFree` (`tsan_mman.cpp`) record a block in any heap, and `JavaHeapBlock` is where a
  report asks for a block outside TSan's allocator: LLVM's code needs no change for either.
- For step 7: LLVM's `InstallDeadlySignalHandlers` does nothing on Windows, so a crash prints no TSan stack.
- For step 8: LLVM's interface functions are dllexport, so an instrumented executable has 243 exports. msvc was not tried.

## Where a Windows process has its memory

Six runs (three per toolchain): globals at `7ff6...` to `7ff7...`, heap at `014a...` to `02c6...` (twelve digits),
stacks at `001f...` to `00e6...`. The layout drafted in step 3 held every address of 40 more runs, and its regions do not
overlap. System DLL addresses were not printed: the address taken was the program's import thunk.

## kpp makes it easier than C++

- Locks, condition variables and threads of the standard library go through `stdlib/platform/PlatformWindows.kpp`.
- The whole program, standard library included, is compiled from source, so all of its kpp code is instrumented.
- `--sanitize thread` for Linux already has the function attribute, the vtable tag, `config::sanitizeThread`, the cache
  key and the test runner's hook.

## Value

- Over Linux's TSan it adds Windows-only code, and a run without WSL. Races in shared code that Linux's TSan can run
  are already findable: KPP-Factorio's `build.kpp` has a `debug-tsan` configuration for Linux.
- WSL is not installed on the machine this was checked on.
- Cost: Go quotes 2 to 20 times the time and 5 to 10 times the memory. Shadow and meta shadow alone are 2.5 bytes per
  byte touched, all of it committed memory on Windows.

## Not checked

- Whether anything outside kpp's control takes the shadow's addresses before the runtime reserves them.
- Speed and memory of a real program.

## Sources

- [tsan_platform_windows.cpp](https://github.com/llvm/llvm-project/blob/llvmorg-19.1.7/compiler-rt/lib/tsan/rtl/tsan_platform_windows.cpp),
  [tsan_platform.h](https://github.com/llvm/llvm-project/blob/llvmorg-19.1.7/compiler-rt/lib/tsan/rtl/tsan_platform.h),
  [EscapeEnumerator.cpp](https://github.com/llvm/llvm-project/blob/llvmorg-19.1.7/llvm/lib/Transforms/Utils/EscapeEnumerator.cpp)
- [Go's race runtime](https://github.com/golang/go/tree/master/src/runtime/race),
  [Go's race detector documentation](https://go.dev/doc/articles/race_detector)
- [LLVM forum: TSan on Windows](https://discourse.llvm.org/t/threadsanitizer-support-on-windows/67352)
