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
  access (in an optimized build the program crashes). kpp adds them ("Exceptions" below). Broken with clang
  19.1.7 for windows-gnu and 22.1.3 for msvc.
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
  - `MemoryRangeSet` writes the shadow of a whole range on Windows, where Linux remaps large ones: slow for big blocks
    (changed: "Threads and locks" below).
  - `Trace.local_head` is not initialized, which can crash when a thread ends without an event. Fixed later in LLVM
    (cdfdb06c9155); Go carries the patch.
  - A heap block in a report is looked up in TSan's own allocator, so blocks from the system's heap need another way.

## What building the runtime showed (step 2)

- **LLVM's C++ side compiles for windows-gnu nearly unchanged**: in 51 files one place needed a change (`memprof_fd`), plus
  `-fms-extensions`, LLVM's own flag for MinGW. `local_head`'s fix is the second and last patch. `SANITIZER_GO=1` is not
  needed.
- LLVM's files for POSIX were missing a dozen functions, in `compiler/tsan/windows.cpp`. An optimized build also asks for
  the pass's functions kpp never calls (`volatile_`, `read_write`): they stop the program.
- LLVM's `InstallDeadlySignalHandlers` does nothing on Windows, so a crash prints no TSan stack (left so).
- For step 8: LLVM's interface functions are dllexport, so an instrumented executable has 243 exports. msvc was not tried.

## Where a Windows process has its memory

Measured on Windows 10 (19045) with a C program that walks its whole address space (`VirtualQuery`) in a TLS callback and
again after starting 64 threads and allocating up to 8 GB: 1,000 starts plain, 200 with 13 system DLLs loaded, 60 with a
Direct3D 11 device, 100 of each other kind. Smallest and largest address seen (twelve digits):

| | plain, DLLs, Direct3D | no high-entropy ASLR | no ASLR |
|---|---|---|---|
| Stacks, TEBs, PEB | `0010'0030'0000` to `00ff'b88f'faff` | below 1 GB | below 1 GB |
| Heap, `VirtualAlloc` | `0104'6dfc'd650` to `02f6'b5a8'2110` | below 1 GB | below 1 GB |
| The executable | `7ff6'cf6b'1460` to `7ff7'e8bc'1460` | `7ff7...` | `0001'4000'1460` |
| ntdll | `7ffd'93b9'0000` (one boot) | same | same |
| `VirtualAlloc(MEM_TOP_DOWN)` | `7ff3'fddc'0000` to `7ff4'fd25'0000` | same | same |

- **With Control Flow Guard (`-mguard=cf`) top-down allocations are at `7df4...`**, below the drafted layout's `7ff0'0000'0000`,
  so the high range starts at `7d00'0000'0000`.
- No run had anything at all, at the TLS callback or later, in a 1 TB block outside `0000...` to `02ff...`, `7d00...` to
  `7dff...` and `7f00...` to `7fff...`, but the shadow itself. Reserving both shadow ranges in the callback succeeded in every run.
- Not measured: Windows 11, other machines, injected DLLs (antivirus, overlays), a program at a fixed address of its own choice.

## The shadow memory (step 3)

- `compiler/tsan/shadow.cpp`; the layout is `MappingWindows` in tsan_platform.h. `python compiler/tsan/test.py` tests it: the layout,
  resets while 8 threads touch the shadow, a reset on request and by worn-out clocks (every 4.2 million releases), an address
  outside, a taken address, and 100 starts of a kpp program, debug and release.
- `commitShadowOf(address, size)` (shadow.h) is for steps 4 and 5: a thread's stack, a large heap block. It only spares
  exceptions; the executable and the main thread's stack go through it.
- The record of committed ranges is Windows' own: walking the 16 TB with `VirtualQuery` takes about 20 ms with 2,000 ranges.
- A reset decommits and commits again. For 1 GB in use, decommitting took 68 to 146 ms and a `memset` 104 to 568 ms (64 KB to
  1 MB committed per exception), as the `memset` also touches pages the program never did.
- An exception per 64 KB costs 15% more than one per 4 MB while touching 1 GB (148 and 130 ms); 256 KB is used.
- Release builds, peak of the process (commit is the count against the machine's limit):

| Program | Plain: time, working set, commit | With the detector |
|---|---|---|
| empty | 2 ms, 3 MB, 0 MB | 7 ms, 17 MB, 88 MB |
| `tests/single_thread.kpp` | 12 ms, 12 MB, 14 MB | 0.1 s, 61 MB, 133 MB |
| fills and reads 256 MB 10 times | 0.2 s, 258 MB, 257 MB | 1.5 s, 786 MB, 858 MB |

- The check for an address outside the layout costs about 10% of a loop of nothing but reads (1.52 and 1.38 s, 15 runs each)
  and 5% to 10% of `single_thread.kpp`.
- **An instrumented TLS callback of the program that runs before the runtime's crashes, and the loader swallows it** with the callbacks
  after it. The runtime then stops the program, saying that the callbacks did not run. kpp's own programs have none.
- `Die` before the options are read exits with 0; code that runs that early calls `internal__exit(66)`.
- Trap for step 9: `MetaMap::ResetRange` (LLVM's code for an unmapped range, called by nothing yet) reserves the meta shadow
  again, which fails on Windows, so it would stop the program (read, not run).

## Threads and locks (step 4)

- `compiler/tsan/threads.cpp` and `locks.cpp`. They differ from the step's file in three places:
  - **A thread kpp did not start is met at its first `__tsan_func_entry`, not in the TLS callback.** The callbacks run under
    the loader's lock (measured), and a report holds the runtime's locks while it loads dbghelp.dll, which takes the
    loader's: registering there could deadlock (read, not seen). The pass begins every function it instruments with that call.
  - **A thread's end is only queued in the TLS callback**, for the same reason; the next thread that starts, waits for a
    thread or exits does the rest. The shadow of the stack is reset in the callback, without a lock: by the time the rest is
    done other memory can be there, where a late reset hid a race and none yet made one up (both seen).
  - **`CloseHandle` is not wrapped.** A wait finds the thread by `GetThreadId(handle)`; the id stays the thread's while a
    handle is open, so duplicated handles work and a reused handle value cannot mislead. An id keeps its last clock
    with its thread's creation time, as Windows gives it to another thread after some 300,000 more (measured).
- kpp's `thread_local` destructors (fiber-local storage callbacks) run before the TLS callbacks and without the loader's
  lock (measured), so they still belong to their thread.
- A thread's `thread_local` block is heap memory the system gives to the next thread: its shadow is written at each start.
- **An SRW lock has no destroy function**, so two locks on the stack at an ended pair's addresses gave a false "lock order
  inversion". `platform::Lock` has a destructor under `config::sanitizeThread` alone, which calls `__kpp_tsan_lock_ended`. For a
  static lock that does nothing: a thread that still runs at the program's end may use it.
  A lock in C code's structures has none.
- Starting and joining one thread took 0.6 ms while its stack's shadow (2 MB) was written whole, and takes 0.07 to 0.16 ms
  with `ZeroShadowRange`. For step 5: `MemoryRangeSet` uses it for every range over `clear_shadow_mmap_threshold` (64 KB).
- A program whose threads still run at its end waits a second there (`atexit_sleep_ms`), as on Linux.
- **A race is not reported when the earlier access has left its thread's history**: a loop that waits by polling an
  `Atomic` pushes it out within a millisecond (a snippet missed 37% of its races so). Snippets access after the wait.

## The heap (step 5)

- `compiler/tsan/heap.cpp`; LLVM's code needed no change. Wrapped: `malloc`, `calloc`, `realloc`, `free`, `_aligned_malloc`,
  `_aligned_realloc`, `_aligned_free`, `strdup`, `_strdup`, `_wcsdup`: all that kpp's code generator, the standard library
  and KPP-Factorio's sources call by name of the C library's heap. `VirtualAlloc`, `VirtualFree`, `MapViewOfFile` and
  `UnmapViewOfFile` are wrapped for kpp code alone, to clear the shadow of their range.
- **A wrapped name the program defines itself is left alone in every module and library** (`ownWrappedFunctions`). It works for the
  C library's names only: the runtime's use of `ReleaseMutex` brings the import library's, a duplicate symbol on both toolchains.
- A block whose `_msize` is not its record's is taken for one C code got after freeing ours, so `_expand` (tried: a race with the
  `free` after it is not reported) and an in-place `HeapReAlloc` of a DLL hide what comes after. Wrapping `_expand` and `_recalloc`
  takes two names in Driver/ThreadSanitizer.cpp's table; nothing of kpp's or the game's calls them.
- `realloc` always moves. In place, or in the C library's own move, the old block could be another thread's before the
  runtime marks it freed.
- LLVM marks only a freed block's first 1 KB, so a later use further in is not reported as one.
- **Finding a report's block: the search back through the meta shadow**, limited to the address's own reservation
  (`VirtualQuery`'s AllocationBase) and to committed pages. It took 9 to 23 microseconds per report (5
  lookups, three of them 1.6 MB into a reservation, in a program with 3 million blocks), and allocations pay nothing for
  it. The sorted map was neither built nor measured: every allocation would update it.
- Time of a `malloc` and `free` pair, one thread, 1,000 blocks held (plain and wrapped): 16 bytes 55 and 165 ns, 256 bytes 97 and
  300 ns, 4 KB 1.2 and 3.5 us, 64 KB 3 and 20 us. 1 GB takes 1.5 to 10 ms; its shadow, 2 GB, is committed at once.
- **A block kpp code freed goes to the system with a cleared shadow** (step 9), or C code getting it (`getaddrinfo`, COM,
  `errno`) had kpp code's reads of it reported as "heap-use-after-free". A use after a free is found while the thread
  holds the block back (its last 1,024 blocks, 1 MB; blocks over 512 KB are not held, the system unmaps those). A pair of
  `malloc` and `free` costs as much as before, within the noise of `heap.exe times`.
  Left: a block kpp code wrote and C code freed. Only seeing C code's `free` would end that.

## Exceptions (step 6)

- **The bundles**: `instrumentFunclets` (`compiler/src/Driver/ThreadSanitizer.cpp`). A module with a handler or cleanup takes
  two clang runs, the second with the optimizer's whole pipeline again; `-disable-llvm-passes` there would write a ThinLTO
  module without its summary (from LLVM's source, not tried). LLVM adds the bundles itself where it inlines into a funclet later.
- A block with instrumented accesses that a handler shares with other code cannot have one bundle: that is an error of
  the build. No program tried has one.
- **The depth is read where a `try` begins, not at the function's entry**: it stays right when the function is inlined, before
  the pass or after it. No other place needed code: the test runner's guards are kpp's own `catch`.
- **A call of a C function puts the depth back too**: `longjmp` (Lua's errors), a `setjmp` of kpp's own, a catch in C++ code.
  It costs 1 to 2 ns a call. A pair of `Mutex` operations takes 110 ns with the detector, 10 without.
- Checked with the runtime: the 161 plain spec snippets that name `catch`, debug and release, give what they give without it.
- With the unwinding switched off, the snippet of a million exceptions did not end within a minute.
- Compiling the modules of a small program (32 threads): 0.05 s plain and 1.1 s with the detector in debug (the plain ones
  do not start clang), 0.29 and 0.52 s in release.

## Reports and the test runner (step 7)

- **DbgHelp reads names and lines from lld's PDB, kpp's names as kpp writes them.** Without a PDB it names a function after the
  nearest export; with one of public names alone an optimized build's internal functions are named wrong. So the
  driver turns `--debug-info` on for Windows' `--sanitize thread`.
- Functions inlined at an address come from `SymQueryInlineTrace` (`compiler/tsan/symbols.cpp`), so a release build's report names
  the same functions as a debug build's. A line DbgHelp returned is only good until its next call: its file name changes.
- **The hook**: `__attribute__((weak))` works in a COFF static library (lld, windows-gnu, debug and ThinLTO); LLVM leaves it
  out on Windows. `__tsan_default_suppressions` and `__tsan_default_options` can be defined the same way.
- `TSAN_OPTIONS=suppressions=C:\path` ended at the drive's colon, and an empty line of a file with CRLF stopped the program.
- Every `sanitize_thread_*` snippet but `on_windows_is_error` passes through `run_spec.py` with the runtime, its `target: linux` line
  changed in a copy: debug, release and with `--debug-info`. The two `windows_pool_thread` ones are pending until step 8.
- Compared with Linux by what the snippets say and their source (kind of report, the two functions: `FUNCTIONS` in test.py), not
  by a Linux run: there is none here. A known difference: a wrapped C function is `kpp_tsan_free`, not `free`.
- **KPP-Factorio's tests run under the detector** (bb5e245c3a6, debug-tsan, windows-gnu, a scratch clone whose `build.kpp` allows
  it): 10,577 tests, 8 workers, 7.5 minutes. 195 failed, all by the false report of "The heap": memory from
  `getaddrinfo` (SocketAddress.kpp) and COM (SystemUtil.kpp) where kpp code had freed a block. With those two functions
  suppressed: 0 failed, 12 workers, 5.9 minutes. **So step 9's false report matters for the game.**
- **Lock order reports**: none in the game, its `deadlock:ThreadPool` suppression removed too. They cost no noise there and a
  snippet shows that they work, so they stay on.

## Visual Studio's toolchain (step 8)

- `build.py --clang` builds for that clang's own target. Visual Studio 2022's clang 19.1.5 and 2026's 22.1.3 compile the runtime;
  llvm-mingw's cannot build it for msvc (no Visual Studio headers). One change in LLVM's sources was needed to compile:
  `sanitizer_internal_defs.h` takes clang for cl there.
- **The one real difference: where `thread_local` destructors run.** kpp registers them with `__tlregdtor` for msvc, whose TLS
  callback runs under the loader's lock (windows-gnu: a fiber-local callback, without it). A `free` there waited for a slot
  whose owner was loading dbghelp.dll for a report: `reports_while_threads_end` hung in about half its runs (stacks seen).
  `kpp_tsan___tlregdtor` (thread_locals.cpp) uses a fiber-local slot, and `exit()` runs those of the thread that calls it.
  A linked C++ library's go the same way (`__tlregdtor`, MinGW-w64's `__cxa_thread_atexit`): left to the C++ runtime, a
  program with them hung in 6 of 20 runs, and with a constructor that locks (Visual C++ builds a `thread_local` in a TLS
  callback) in 20 of 20. So the wrappers of locks, waits and threads record nothing under the loader's lock (the PEB's).
- **DbgHelp needs the loader's lock too**: to load itself, for its delay-loaded DLLs, and in `SymInitialize` with `fInvadeProcess`.
  A report holds the runtime's locks then. When a TLS callback waited for a lock of the library's whose holder waited for
  the runtime's, the program hung (1 to 4 of 100 runs, stacks seen). So the runtime uses DbgHelp once at the start,
  closes it, and names the modules to it itself (`LoadSymbolsOf`). No start-up cost was measurable.
- **windows-gnu destroys the main thread's `thread_local` variables inside ExitProcess**, once the other threads are gone with
  whichever of the runtime's locks they held: 9 of 20 runs hung. Its runtime runs them in its own `atexit` function, before it
  decides the exit code. Inside ExitProcess (`RtlDllShutdownInProgress`) it runs none.
- DbgHelp names `__tsan_thread_start_func` whole with the runtime's debug information, with an underscore less without it.
- The runtime exports its interface, so link.exe wrote an import library beside each program: kpp passes `/NOIMPLIB` as for ASan.
- clang evaluates a call's arguments from the last to the first for msvc: two C tests relied on the other order.

## What it costs (step 8)

Windows 10, 32 hardware threads, windows-gnu, clang 19.1.7, `kpp --target windows-gnu [--release] [--sanitize thread]`.
Medians of 7 interleaved runs under the machine's timing lock, `TSAN_OPTIONS=atexit_sleep_ms=0`; the peaks are the
process's working set and its job object's commit. Spread of the times: under 10%.

| Program | Debug: time, working set, commit | with the detector | Release | with the detector |
|---|---|---|---|---|
| `programs/kpplex` over `compiler/src` and `compiler/third_party` (464 files, 16 MB) | 0.127 s, 61 MB, 66 MB | 0.463 s, 201 MB, 296 MB | 0.059 s, 61 MB, 66 MB | 0.345 s, 201 MB, 296 MB |
| `compiler/tsan/tests/single_thread.kpp` | 0.026 s, 13 MB, 14 MB | 0.116 s, 58 MB, 142 MB | 0.011 s, 12 MB, 14 MB | 0.098 s, 64 MB, 142 MB |
| 2,560 short threads, up to 128 at once, then 1,000 more one by one | 0.118 s, 6 MB, 5 MB | 0.306 s, 39 MB, 341 MB | 0.080 s, 5 MB, 4 MB | 0.207 s, 33 MB, 355 MB |

- KPP-Factorio's tests (`factorio-test --jobs 12`, 10,577 tests, debug, 2 runs each): 66 and 64 s plain, 399 and 397 s with the
  detector; peak commit of all workers together 7.5 and 57 GB.
- So a program takes 2.6 to 9 times its time, and a larger one 4.5 to 8 times its commit; a small one's is mostly the 88 MB every process
  has (the empty program of step 3) and its threads' stacks and states.
- Not compared with Linux's TSan: there is no Linux run.
- **The game's false reports are not only the two functions of step 7**: with those suppressed, the first run failed 2 tests and
  the second none, each with 2 reports: `SystemUtil::logRAMInfo` (COM) and `trio::TrioParse`, both reading a block where kpp
  code had freed one. **trio's is a read of `errno`** (trio.kpp:1475), which is in a block the C library allocates for each thread, so any
  kpp program can meet this one; clearing that block's shadow when a thread starts should end it (not tried; step 9).

## Shipping it (step 8)

- kpp looks for `lib\clang\19\lib\windows\libkpp_tsan-x86_64.a` or `kpp_tsan-x86_64.lib` beside itself. A library built by clang 22.1.3 links
  and reports with Visual Studio 2022's clang 19.1.5 too.
- Checked with the packaged zip, unpacked to a path with spaces, PATH cut to Windows' own directories and no Visual Studio, `INCLUDE`,
  `LIB` or `ProgramFiles` variable set (`--toolchain msvc` then says that no Visual Studio is installed): a debug, a release and a project
  build report their race with functions and lines. **Not proven: a machine that has no Visual Studio or Windows SDK files at all.**
- `--via-cpp` is refused beside it, so CI's via-cpp run has the snippets in `via-cpp-known-failures.txt`.
- CI's changes (the artifact `kpp` with two files, the windows-gnu spec's build of the runtime, `package`, the job `tsan_runtime`)
  have not run.

## Wider coverage (step 9)

- **Handles** (`compiler/tsan/waits.cpp`): each has a clock at a place chosen by its value, since a handle has no address. Places
  shared by two handles, and signals a wait did not end by, only add order: they can hide a race, not make one up.
- **C libraries** are linked as copies in which llvm-objcopy renames the system's locks, waits and threads to the wrappers
  (`--redefine-syms`, the `__imp_` names too; both linkers then find the runtime's function for an `__imp_` name).
  - Not `malloc`: the runtime imitates a write by the allocating thread, so a block handed over by C code's atomics, which are
    unseen, would be a new false report. `free` alone is replaced, by one that clears the block's shadow (`kpp_tsan_freeOfC`).
  - SDL finds its lock functions by GetProcAddress, so that is wrapped. `&AcquireSRWLockExclusive` is an import thunk's address with
    MinGW-w64, so the functions are compared by name, not by address.
  - `std::mutex`, `std::thread` and the like call the system in the static C++ library, so that is copied too: libcpmt.lib (24 MB,
    0.5 s of a link on a busy machine, only where a library names it) and libc++.a. An object's `/DEFAULTLIB:libcpmt` still loads
    the original, but both linkers take a function from the copy, which comes first.
  - `operator delete` calls `free` in the C runtime (msvc), which stays as it is: the runtime replaces the operator itself
    (delete.cpp), as C++ allows, so a library's own replacement wins. link.exe looks for a name in the library that asked for
    it first, so the link asks for the two operators before all else (`/INCLUDE`). libc++'s calls `free` in the copy.
  - A report puts another mark on a freed block's first bytes, so it is marked freed again, or a third free would reach the system.
  - Instrumenting C code's loads and stores is not done: its unseen atomics (inline assembly, intrinsics of MSVC's) would need
    clang's pass over all of the library, C++ exceptions included, and nothing found so far asks for it.
- **KPP-Factorio's 10,577 tests need no suppression any more**: 0 failed and no report, built by Visual Studio's
  toolchain with an empty suppressions file, and by windows-gnu with the suppressions the game has, the C libraries renamed in
  both (12 workers, 6.8 minutes). The link takes 2 s, the copies of five libraries included.
- **LLVM's internal allocator could stop a program for ever** (one of 61,603 runs of `windows_library_thread_locals_end`; stacks
  and dump read). For a region of 1 MB aligned to 1 MB it freed a larger reservation and mapped the aligned part, 10 tries at most;
  other threads could take the address each time. The message about that lists the modules, which needs the allocator's lock,
  and the failing thread held it. Now the region is committed inside its reservation, and the message ends the program.
  `compiler/tsan/tests/mapping.cpp` makes both happen: 16 threads that take every free address, and a job object's memory limit.
- A check of LLVM's that fails under that lock can still hang: its stack needs the allocator too (by reading).
- Not tried: the game itself with its window and sound, whose SDL threads call kpp code.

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

- Windows 11, and any machine but this one.

## Sources

- [tsan_platform_windows.cpp](https://github.com/llvm/llvm-project/blob/llvmorg-19.1.7/compiler-rt/lib/tsan/rtl/tsan_platform_windows.cpp),
  [tsan_platform.h](https://github.com/llvm/llvm-project/blob/llvmorg-19.1.7/compiler-rt/lib/tsan/rtl/tsan_platform.h),
  [EscapeEnumerator.cpp](https://github.com/llvm/llvm-project/blob/llvmorg-19.1.7/llvm/lib/Transforms/Utils/EscapeEnumerator.cpp)
- [Go's race runtime](https://github.com/golang/go/tree/master/src/runtime/race),
  [Go's race detector documentation](https://go.dev/doc/articles/race_detector)
- [LLVM forum: TSan on Windows](https://discourse.llvm.org/t/threadsanitizer-support-on-windows/67352)
