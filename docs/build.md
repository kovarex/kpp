# Building kpp programs

How a kpp program is built: the command and its options, the compile server, a project's description in
`build.kpp` (its targets, configurations, steps and libraries), project files for editors, installing, versions and
continuous integration.

## The command

**One command builds a program.** `kpp [options] <file-or-dir>...` compiles the whole program in one process: every
`.kpp` under the given roots, and the standard library (`stdlib/` next to kpp, or `--std DIR`, or none with
`--no-std`). It runs the front end and code generation on all threads, splits the IR into modules (two per thread by
default, `--modules N`), compiles each module whose IR changed (the `.N.hash` and `.N.o` files next to the executable
are the object cache) and links. A module compiled again loses its hash file first and gets the new one once its new
object is whole, so that a build cut short (Ctrl+C, a crash, a compile server that died) leaves no object under
another text's hash (CI's linux_host "an interrupted build"; a module TPDE compiles from its pieces is hashed by their
identity, [compile-speed.md](compile-speed.md), "The back end"). The object a module's new text replaces is kept, under
its text's hash, in `EXE.versions` beside the executable, so that an edit taken back, or made again, takes its
modules' objects from there instead of compiling them (each module keeps its last four, all of them together no more
than the build's own objects take; CI's linux_host "an edit taken back takes its earlier objects"). A debug build for
Windows (windows or windows-gnu) or Linux compiles its modules with LLVM's back end inside kpp, when kpp was built
with it; every other build runs the bundled clang per module on its `.N.ll` file
([compile-speed.md](compile-speed.md), "The back end"). Either way every module is checked first: by LLVM's verifier
(clang with `-fverify-intermediate-code`, which a release clang leaves off; tests\verifier.ps1), or by kir's check of
the same rules where TPDE compiles it from kpp's own reading of its text. There are no headers, no per-file compile
steps and nothing like make: a build of kpp code is only the choice of kpp's arguments.

**Options.** A build is controlled by the command line alone:

| Option | What it does |
|---|---|
| sources | directories (recursive) and files; every one is part of the one program |
| `--exe F` | the executable; the object cache sits next to it |
| `--config N=V` | a constant `config::N` (bool, integer, enumerator, string) the code reads with `if constexpr` |
| `--release` | the same as `--config debug=false` |
| `--optimize`, `--no-optimize` | clang `-O2` (ThinLTO, a whole link) or `-O0`, whatever `config::debug` is; unset, `-O2` when `config::debug` is false |
| `--lto thin\|full` | an optimized build's optimization across modules, in lld's link: ThinLTO (the default) or full LTO, one optimization over the whole program ("Whole-program optimization" below) |
| `--lto-partitions N` | full LTO's code generated in N partitions (the default: one per thread); 1 when C libraries built with `-flto` join it |
| `--opt-level N` | clang's `-O` for an optimized build's modules and its link: 2 (the default) or 3 |
| `--profile-generate D` | an optimized build whose program counts what it runs and, as it ends, adds the counts to those in the directory D ("Profile guided optimization" below) |
| `--profile-use P` | an optimized build optimized for such counts: those in the directory P, or a profile merged from them |
| `--lib F` | passed to the link: a `.lib`, `-lname`, `-Wl,/OPT`, a `.res` |
| `--cinclude D` | a directory searched by the C headers the code imports |
| `--clang-flags F` | more flags for clang's compile of the modules |
| `--via-cpp` | each module written as C++ (`EXE.k.cpp`) and compiled as that, for a platform whose own C++ compiler builds the program ([cpp-backend.md](cpp-backend.md)); needs a kpp with LLVM in it |
| `--sanitize L` | sanitizers, `address`, `thread` (clang's), `undefined` and `overflow` (kpp's own) ("Sanitizers" below); `config::sanitizeAddress`, `config::sanitizeThread`, `config::sanitizeUndefined` and `config::sanitizeOverflow` say which |
| `--incremental-link` | debug builds only: the next link redoes only the changed objects. For Windows it is link.exe's `/INCREMENTAL`; the modules have no section per function (the link keeps every function). For x86-64 Linux, on such a machine, it is kpp's own, which changes the executable in place ([compile-speed.md](compile-speed.md), "The link"). An error for another target |
| `--subsystem S` | a Windows program's subsystem: `console` (the default) or `windows`, the GUI one, which opens no console window when the program starts (link.exe's `/SUBSYSTEM:WINDOWS` with main's entry named, `/ENTRY:mainCRTStartup` or wmain's; windows-gnu `--subsystem windows`). What it prints still reaches a redirection. A runtime failure of such a program (a failed assert, an unhandled exception) shows its report in an error dialog when its standard error is no file or pipe (design.md 36). Another target's build refuses it |
| `--file-prefix-map FROM=TO` | the source paths the program's text holds (an assertion's message, a `CallerLocation`'s file) start with TO in place of the directory FROM, `/` between names; diagnostics and debug info keep theirs. kpp's release and final builds pass the standard library's as `stdlib`, each kpp library's as its name, and the project's as nothing (`src/main.kpp`), so that a release binary holds no path of the machine that built it |
| `--no-inline` | kpp emits no trivial function into its callers (a diagnostic tool; inlining is on by default) |
| `--keep-going`, `--stub-missing` | bring-up tools: link what was emitted despite errors, stub what is missing; `--check --keep-going` lists the code generator's errors beside the front end's, which `--check` alone reports first |
| `--server` | build through a persistent compile server ([compile-speed.md](compile-speed.md)) |
| `--server-idle MINUTES` | the build's compile server exits after MINUTES without a build, not after an hour ("The compile server" below) |
| `--emit-asm F` | with `--exe`: the assembly of the executable's code, written to F ("The assembly of a build" below) |
| `--msvc-diagnostics` | errors as `path(line): error: ...`, which Visual Studio's Error List reads |

**Two switches: `config::debug` and optimization.** `config::debug` defaults to true, and optimization follows it
unless `--optimize` or `--no-optimize` says otherwise (build.kpp's fastdebug is `config::debug` true, optimized):

| | `config::debug` true (default) | false (`--release`) |
|---|---|---|
| `assert` | compiled in | compiles to nothing (`release_assert` stays) |
| clang (`--optimize` decides) | `-O0` | `-O2`, ThinLTO when there are several modules (lld runs the back ends) |
| link (`--optimize` decides) | link.exe for Windows with Visual Studio's toolchain, else lld; `--incremental-link` allowed | lld, whole program; `--incremental-link` is an error |
| debug info | only with `--debug-info` (CodeView line tables, a PDB) | the same |
| kpp inlining of trivial functions | on | on |

**Whole-program optimization.** `--lto full` makes the modules bitcode for full LTO (`-flto`, not `-flto=thin`), and
lld merges them, with the C libraries a configuration builds with `-flto` (build.kpp's `cFlag`), into one module,
optimizes it once, and generates its code in one partition per thread (`/opt:lldltopartitions`, as `/LTCG`'s
`/CGTHREADS`; lld's MinGW driver has no such option, so windows-gnu generates it in one). C libraries built with
`-flto` join it only with one partition (`--lto-partitions 1`): to generate the partitions in parallel, LLVM's module
splitting makes every static that two partitions share external under its own name, which can collide with a system
library's symbol of that name (SDL's hidapi with SETUPAPI.lib's and uuid.lib's). ThinLTO, the release default,
optimizes each module with what it imports from the others, in parallel, and keeps the unchanged modules' results in
a cache. `--opt-level 3` makes the modules' and the link's optimization `-O3` (lld's `/opt:lldlto=3`, `--lto-O3`).
Either way the C runtime is the static one (`/MT`: clang links libcmt, and the executable imports no VCRUNTIME or
api-ms-win-crt DLL), and lld's LTO puts every function and datum in a section of its own, as `/Gy` and `/Gw` do, for
`/OPT:REF`. kpp compiles every C library without stack cookies (`/GS-`, clang's `-fno-stack-protector`).
tests\lto.ps1 builds a program both ways for Windows and windows-gnu; tests\project.ps1 builds a configuration with
`--lto full` and C flags of its own.

**Profile guided optimization.** A program can be optimized for what it is seen to do: which functions run often, which
way a branch mostly goes, how many times a loop runs. It takes two builds with a run of the first between them:

```
kpp game release --profile-generate counts    # a program that counts
build/release/game --benchmark save.zip       # what the program is to be fast at, as many runs as it takes
kpp game release --profile-use counts         # the program optimized for these runs
```

- **The counts** are LLVM's (clang's `-fprofile-generate` and `-fprofile-use`): one for each branch of each function,
  written into the directory as the program ends by itself (one that is killed or crashes writes none), one `.profraw`
  file for a program, to which its further runs add theirs. `LLVM_PROFILE_FILE` names another file. Threads count
  without waiting for each other and lose a few, so two runs' counts are never quite the same. A counting program is
  slower, and its code is not what a build without counts has: it is for counting alone.
- **`--profile-use`** merges the directory's files with LLVM's llvm-profdata into one profile, `EXE.profdata`, which it
  also takes itself: one file to keep and to build with elsewhere. A function that no run reached is optimized as
  without a profile (llvm-profdata's `-sparse`). The profile's content is part of each module's cache key: the same
  counts compile nothing again, others everything.
- **Both builds are optimized ones**, and may differ otherwise: the counts of a ThinLTO build, which links faster, serve
  a `--lto full` one.
- **A profile ages with the program.** A function whose code changed since is optimized without its counts, never with
  wrong ones: it is no error, and a note says how far the profile fits: `note: since the profile was made 12
  function(s) changed and 3 are gone: 4.1% of its counts are not used`. The counts are taken after small functions are
  inlined, so a function also changes with what it calls, with the number of modules (`--modules`), which decides what
  is inlined before, and with the target.
- **What it needs:** the library that writes the counts, compiler-rt's `profile`, and llvm-profdata, which merges them.
  The Windows release has both; elsewhere they are clang's own (Ubuntu's libclang-rt-19-dev and llvm-19), and an error
  says where they come from. A build with a merged profile needs neither.
- In a project the two options go on the command line, D and P relative to where it is typed; a build.kpp may name a
  profile that is kept (`argument("--profile-use")`, `argument("game.profdata")`, relative to the project).

tests/profile_guided.py builds a program both ways, on Windows for both toolchains and with `--sanitize thread` too, and runs it.

**The compile server.** `--server` anywhere on the line makes kpp a client. The server is keyed by kpp's version,
commit and path, the working directory and the argument list, so every distinct argument list has its own server,
and no kpp reaches another kpp's server. A server keeps the last build's program in memory, rebuilds only what an edit
touched, and ends after an hour idle ("How long a compile server stays" below), or as soon as the kpp it was started
from changes (a rebuild, an install; the installer also stops the compile servers its kpp.exe started before it replaces the files). `--stop-server` with the
same arguments stops it; `--stop-all-servers` alone stops every compile server of this user. `--msvc-diagnostics` is
left out of the key: it changes only the form a diagnostic's place is printed in, which the client gives it (the
server marks each place), so a Visual Studio build and the command line's share one server and its kept build, each
reading its errors in its own form.

**How long a compile server stays.** A server holds its program in memory between builds (a large program's takes
gigabytes), and exits by itself once it has had no build for an hour. `--server-idle MINUTES` on a build's command
line says another time for that build's server, a whole number from 0 to 10080 (a week): it holds until the server's
next build, and one without the option goes back to the hour. With 0 the server exits as soon as the build is done
(within its check's 2 s). The option is no part of the server's key: a build with it and one without share a server.
In a project, build.kpp.user's `serverIdleMinutes` says the time for every build of the project's cells, and the
command line's `--server-idle` goes before it ("build.kpp.user" below). The server's log says why it went (`idle for
5 minutes: exiting`). Once a server has waited 30 s after a request, it gives the free memory its allocator keeps
back to the system ("The allocator" below), and its log says how much (`waited 30s: 1390 MB of free memory given
back`): the next build maps what it needs again. `--no-server` builds with no server at all, in a project's directory and with `--run` and
`--test`: the build runs in a kpp process that ends with it, and nothing is left in memory; the next build then
reads the whole program again. tests\project.ps1 (serveridle) builds with `--server-idle 0` and waits for the
server's log line, and builds with `--no-server` and finds no server.

**The assembly of a build.** `--emit-asm F` beside `--exe` writes the assembly of the code the executable is linked
from into F, one file, each module's under a `# NAME` line; in a project's directory `kpp TARGET CONFIGURATION
--emit-asm F` writes that cell's (one target and one configuration: more cells are an error), F relative to where
the command was run. The build is the one without the option, and the assembly is made beside it:
- a build whose modules are compiled to objects (a debug build, an optimized one of a single module) compiles each
  module's text once more with clang's `-S` and the flags of its object;
- a build whose code the link generates (an optimized build's ThinLTO, `--lto full`) links once more with lld writing
  each LTO module's assembly in place of the executable (lld-link's `/lldemit:asm`, ld.lld's `--lto-emit-asm`),
  without ThinLTO's cache, so the assembly is the link's own optimization across modules, the C libraries built
  with `-flto` among them. An optimized build for macOS has none (neither ld64.lld nor Apple's linker writes
  assembly): an error.

It builds without the compile server (a server's build after an edit holds no text of the modules it kept), which a
project's command does by itself; with `--server` it is an error, as it is without `--exe`, with `--emit-llvm` and
with `--via-cpp`. A build without the option does nothing of this and writes none of its files. tests\project.ps1
(emitasm) writes a project's debug and release assembly and finds a function of the program in each.

**Long paths.** Windows' tools open no path of 260 characters or more (MAX_PATH), whatever the system's
LongPathsEnabled says: kpp has no long-path manifest, and link.exe cannot open its output there even when given it as
a `\\?\` path (LNK1104); lld-link and clang can. The longest name kpp writes beside the executable is
`NAME.failed-functions.txt`, so on a Windows host an `--exe` whose full path is longer than 238 characters is a
command-line error before any work (exit 2, naming the limit). kpp does not rewrite its paths as `\\?\` ones: the
MSVC toolchain's link would still fail, and every file kpp touches would need it. The spec runner keeps its paths
short instead: a snippet's build directory is `<area>.<name>`, a name of more than 40 characters cut to 32 and its
SHA-256's first 8 hex digits, and its program is `program.exe`. tests\longpaths.ps1 builds an executable at 238
characters, expects the error at 239, and runs that snippet under a 140-character output directory.

**The allocator.** kpp's malloc is rpmalloc 1.4.5 (public domain), vendored unchanged in compiler/third_party/rpmalloc
(its README names the archive and its SHA-256), on Windows, Linux and FreeBSD, with LLVM or without.
compiler/src/allocator.c compiles it into kpp:
- Windows: kpp is built with the static C runtime (/MT), since only that lets an executable replace malloc.
  rpmalloc's own malloc.c defines malloc and the runtime's `_malloc_base` family, which the linker takes before
  libucrt's. A thread's heap is made at its first allocation and released at its exit by a fiber-local storage
  callback.
- Linux and FreeBSD: allocator.c defines malloc, free, calloc, realloc, the aligned ones and malloc_usable_size in
  the executable, where they interpose libc's for every library. It does not use rpmalloc's
  preload mode, which replaces pthread_create through dlsym and finalizes the allocator from a destructor at exit,
  while kpp's detached threads (the compile server's idle check) may still allocate. Instead a thread's heap is made
  at its first allocation and released at its exit by a pthread key's destructor.
- macOS: kpp uses macOS's malloc. A definition of malloc in the executable is not taken by libSystem or libc++ (the
  two-level namespace), so a block from libc++'s operator new would reach rpmalloc's free; rpmalloc there needs a
  malloc zone of its own, not built yet.

`kpp --version` checks it: each way kpp allocates (malloc, calloc, realloc, operator new and new[], the C runtime's
strdup) must return the block rpmalloc's heap of that thread hands out next. Its last line is
`allocator: rpmalloc 1.4.5`, or `allocator: not rpmalloc 1.4.5: ...` naming the ones that went elsewhere, with exit
code 1. run_tests' project test and CI's Linux jobs run it.

rpmalloc keeps the memory a thread freed: an ending thread's free spans go to a cache of the process, whose limits
a compiler never meets, and a block freed after the thread that allocated it ended waits in that thread's heap. A
build's threads end with it, so a compile server would hold gigabytes that nothing uses. `allocator::trim`
(allocator.c's `kppAllocatorTrim`) gives them back to the system: the cache's spans but 256 MB, and what the heaps of
ended threads hold. A living thread's own cache stays. A compile server calls it once it has waited 30 s after a
request ("How long a compile server stays" above). `kpp --version` with `KPP_ALLOCATOR_TRIM_TEST=1` checks it
beside threads that allocate, free each other's blocks and end (tests\servers.ps1): its line is
`allocator trim: checked`.

**Sanitizers.** `--sanitize address` builds with AddressSanitizer: every load and store of kpp's code is checked, and
a use after free, a heap or stack overflow or a use after return stops the program with ASan's report and exit code
1. `--sanitize thread` builds with ThreadSanitizer, for Linux and Windows x86-64 (on Windows it sees less, below): an
error for another target, never a build without it. kpp writes `sanitize_address` (or `sanitize_thread`) on every function it
defines and passes `-fsanitize=...` to clang's compile and link: the attribute is what clang's instrumentation looks
for, and clang's `-fsanitize=undefined` does nothing on kpp's IR (UBSan's checks are written by clang's front end,
not by an LLVM pass), so kpp has its own.
- `--sanitize undefined` (kpp's own, every target, either back end, no runtime library): what C++ leaves undefined
  in integer arithmetic and conversions is checked where it runs, and calls the assert hook with the file, line and
  column and a message in the constant evaluator's words: a division or remainder by zero and INT_MIN / -1
  (`a division by zero`), and a float or double converted to an integer that cannot hold it (`a floating value out
  of the range of uint8`). `--sanitize overflow` adds signed overflow of `+ - *` and unary minus
  (`signed overflow in int32 (addition)`), a sanitizer of its own because kpp's signed arithmetic wraps, as C++
  built with -fwrapv does, and code may mean it to. Unsigned arithmetic wraps, as defined, and imported C keeps C's
  behaviour. A hook that returns (a test's) goes on: the arithmetic wrapped, a division by 1 in place of the
  processor's trap. A shift count is no check: kpp takes it modulo the width, defined (design.md, "Sanitizers and
  debug checks"). A check in a trivial callee inlined in its caller holds the callee's line, which a compile server
  patches or emits again when an edit moves it. `config::sanitizeUndefined` and `config::sanitizeOverflow` say they
  are on. Both go with `address` or `thread`.
- The sanitizer is part of each module's cache key (it goes with `--clang-flags`), and a sanitized build is clang's:
  the back end in kpp steps aside, as for `--clang-flags`.
- Windows (MSVC): ASan is linked statically where the clang has the static runtime (`clang_rt.asan-x86_64.lib`, to
  LLVM 18), with `/NOIMPLIB /NOEXP` (its runtime exports its interface from the executable, and link.exe would write
  an import library beside it on every build). A later clang has the DLL alone, which the executable imports: kpp
  copies `clang_rt.asan_dynamic-x86_64.dll` from that clang's resource directory beside the executable. windows-gnu:
  MinGW-w64's ASan is a DLL only, so kpp copies llvm-mingw's `libclang_rt.asan_dynamic-x86_64.dll`, `libc++.dll` and
  `libunwind.dll` beside the executable.
- The runtime's files go where the executable goes: a project's `linkAfterBuild("{exe}", ...)` of a configuration
  with `sanitize("address")` places them beside the linked executable too ("Steps after the build" below), or the
  program would not start from there. A file that is there with its source's size and time is left, so a build that
  changes nothing copies nothing. tests\project.ps1 (sanitize) checks the files beside both, and that a second build
  writes none of them again.
- Linux: clang links ASan's and TSan's runtimes statically, from its resource directory. Ubuntu's clang-19 has them
  (libclang-rt-19-dev); Visual Studio's and llvm-mingw's clangs have none for Linux, so kpp brings LLVM 19.1.7's
  beside itself, `lib\clang\19\lib\x86_64-unknown-linux-gnu\` for x86-64 and `aarch64-unknown-linux-gnu\` for arm64
  (`libclang_rt.tsan.a`, `libclang_rt.asan.a`, their `.syms`, `asan_static`, `asan-preinit`, from LLVM's own Linux
  releases, which `tools\sysroot\llvm-linux.ps1` (x86-64's) and `llvm-linux.sh [--arch x86_64|arm64]` stream them out
  of: x86-64's archive pinned by the SHA-256 LLVM attests, arm64's, the release's AArch64 build, by the SHA-256 of the
  file its release signature signs), and links with `-resource-dir` naming its own when the runtime is there;
  else its clang's (either layout, `lib/<triple>/` or `lib/linux/`), else a build says where it comes from. The
  Windows package and the Linux x86-64 one carry x86-64's, the Linux arm64 one arm64's, so the Windows one builds a
  TSan program for Linux (run under WSL) and a Linux one links them with llvm-mingw's clang. A data race is
  ThreadSanitizer's report on stderr, the program goes on, and its exit code at the end is 66. A vtable pointer's
  loads and stores carry TBAA's "vtable pointer" tag, as clang's C++ ones do, so TSan checks them as
  `__tsan_vptr_read`/`__tsan_vptr_update`: a destructor's store of the pointer the object already has is no race with
  another thread's virtual call, and one that changes it is "data race on vptr (ctor/dtor vs virtual call)".
  `TSAN_OPTIONS=suppressions=FILE` takes a suppressions file.
- Windows x86-64's ThreadSanitizer reports the data races of kpp code's threads, ordered by the standard library's
  locks, condition variables, atomics and joins, wrong lock orders, and uses of a heap block's first 1 KB after its
  free (as on Linux, a later use further in is not found). The exit
  code after a report is 66, and `TSAN_OPTIONS` is as on Linux (`suppressions=C:\work\tsan.txt`: an option's path may
  have a drive's colon). **What it does not see**, as nothing intercepts C functions in the running program:
  - Loads and stores of C and C++ code, a project's own C sources included, and of the system's DLLs. The locks, waits
    and threads of the C libraries linked in (`--lib`, build.kpp's `cLibrary`) are seen: the link takes copies of them,
    `EXE.tsanN.NAME`, in which llvm-objcopy named the runtime's wrappers. It takes no object of clang's `-flto`. A C++
    library's `std::mutex`, `std::shared_mutex`, `std::condition_variable` and `std::thread` are seen too, as the static C++
    library they are in is copied with it: Visual C++'s libcpmt.lib where a library names it (its debug one, libcpmtd.lib,
    is not), and llvm-mingw's libc++.a (`-l:libc++.a`, which build.kpp's C++ libraries get). (On Linux the C library's
    functions are intercepted, and so checked, whoever calls them.)
  - What a function the program defines itself does under a name of the table in Driver/ThreadSanitizer.cpp (its own
    `free`): kpp code and the C libraries call it, not the wrapper, so the detector learns nothing from the call. A
    program that defines one of the table's functions of Windows (`ReleaseMutex`) does not link, "already defined", nor
    does one with a C library that defines one, or `free`, `realloc` or `_aligned_free`.
  - What orders threads other than the functions of the table in Driver/ThreadSanitizer.cpp called from kpp code or a
    linked C library: threads and the waits for them, SRW locks, critical sections, condition variables, events,
    semaphores, mutexes, one-time initialization, `TrySubmitThreadpoolCallback`, `QueueUserWorkItem` and packets posted
    to a completion port. Data that something else alone guards is reported as a race: a lock inside a DLL (a C++
    library's `std::mutex` when its C++ library is one: `/MD`, `libc++.dll`), a C or C++ library's atomic operations,
    `std::call_once` and static local variables, overlapped I/O, a thread pool's timers, waits and work objects,
    `MsgWaitForMultipleObjects`, a handle's duplicate (but a thread's). `std::happensBefore` and `std::happensAfter`
    (docs/stdlib/thread.md) in the kpp code on both sides tell the detector.
  - What caused the work of a thread kpp code did not start and gave no work: a DLL's callback. The thread is known from
    the first kpp function it runs, and nothing orders it after other threads.
  - Heap blocks a DLL gets or frees. One that kpp code wrote and a DLL freed leaves those writes behind: they can be
    reported as a race with what kpp code does to the next block a DLL or C library gets there. (A block that a linked C or
    C++ library frees or moves, by `free`, `realloc`, `_aligned_free` or `delete`, leaves nothing; one that kpp code had
    freed before is reported as a use after free. A block kpp code frees leaves nothing: its thread holds it back for a
    while, in which a use of its first 1 KB is reported, and clears its shadow before the system gets it. A thread holds
    the last 1,024 blocks it freed at most, 1 MB of them together, and none over 512 KB, so a use after the free of a
    larger one is not reported.)
  - Uses of memory after its `VirtualFree` or `UnmapViewOfFile`: the next to get the address has new memory, also when
    `VirtualAlloc` or `MapViewOfFile` gave it. Memory that kpp code takes by another function (`VirtualAlloc2`,
    `MapViewOfFileEx`) where something unseen gave it back can be reported as a race with its earlier use.
  - What a DLL does, the system's or another, is out of reach for good: annotate the kpp code around it as above, or
    suppress the kpp function the report names (`race:SocketAddress::lookUp` in the suppressions file).
  - Memory from 0400'0000'0000 to 7d00'0000'0000 (`MappingWindows`, tsan_platform.h), where Windows puts nothing by
    itself: accesses there are not checked, and the program's end says how many there were. The detector's own memory is
    there (1000'0000'0000 to 2000'0000'0000 and 3000'0000'0000 to 3400'0000'0000): an access of kpp code's to it, through a
    wrong pointer, is an error that stops the program with exit code 66. One of C code's is not seen and does not crash.
  - A heap block's size after something the detector does not see changed it in place (`_expand`, a DLL's `HeapReAlloc`):
    the block is taken for one of C code's, so a race with its `free` or a use after it is not reported.
- Calls nest up to 65,024 deep in a thread, more than its default 1 MB of stack holds: with a larger stack, a deeper
  recursion stops the program with an error that names the last calls, exit code 66.
- Its shadow memory takes 2.5 bytes for each byte the program touches, all of it counted against the machine's commit
  limit. It is committed as it is touched, by a vectored exception handler: a debugger that stops at access violations
  stops there too.
- Its runtime is kpp's own, as LLVM has none for Windows: LLVM's core (compiler/third_party/tsan) with kpp's part
  (compiler/tsan), one static library per toolchain in `lib\clang\19\lib\windows\` beside kpp,
  `libkpp_tsan-x86_64.a` for windows-gnu and `kpp_tsan-x86_64.lib` for msvc. A release has both. In a build of kpp
  build.cmd makes msvc's when it finds Python, and `python compiler/tsan/build.py --clang CLANG` the one for CLANG's
  target (llvm-mingw's clang: windows-gnu, which run_spec.py's `--target windows-gnu` needs). A build that finds
  none is refused, naming the place. `python compiler/tsan/test.py --clang CLANG --kpp KPP` tests it.
- Its reports' names and lines, functions inlined by an optimized build included, are DbgHelp's, from the PDB, so such a
  build always writes one, as with `--debug-info`. A wrapped C function has its wrapper's name in a stack
  (`kpp_tsan_free`), and a suppression of a file matches backslashes and takes
  the name in UTF-8.
- How kpp builds for it: clang's driver refuses the sanitizer for Windows, so the modules'
  compile gets it as `-Xclang -fsanitize=thread`, with `-mllvm -tsan-handle-cxx-exceptions=0`. The calls the pass adds in a handler or a cleanup lack the "funclet" operand
  bundle, without which LLVM cuts the code there, so a module that has any is compiled in two steps: clang instruments
  it into IR, kpp adds the bundles (`instrumentFunclets`), and clang compiles that without the pass and without the flags of
  `--profile-generate` or `--profile-use`, which the first step has done with. tests/sanitize_thread_builds.py checks what such
  builds say and leave, and the paths they take. A function an
  exception leaves does not call `__tsan_func_exit`, so a `try` notes the depth of the runtime's call stack and its
  handler goes back to it (`__kpp_tsan_depth`, `__kpp_tsan_unwind_to`), and so does a call of a C function, which may
  catch the exception or `longjmp` over kpp's functions. A destructor an exception runs is before that: a report's stack
  of an access in it has the functions already left between it and its caller. `--via-cpp` is refused beside it. A C function the runtime wraps
  (Driver/ThreadSanitizer.cpp's table) is named `kpp_tsan_NAME` in the modules, called or its address taken, since
  nothing intercepts it in the running program. The runtime destroys a thread's `thread_local` variables, kpp code's
  and a linked C++ library's, from a fiber-local slot's callback: the C++ runtimes do it under the loader's lock, which a
  report needs. The thread that ends the program has them destroyed while the other threads still run, so a race there is
  reported too; a program that ends by `_exit` or `ExitProcess` leaves them undestroyed. What a library does under the
  loader's lock (a Visual C++ `thread_local` variable's constructor, a TLS callback, a `DllMain`) is not seen: a wrapper only
  calls the system's function there.
- macOS arm64: ASan is a dylib only, LLVM 19.1.7's `libclang_rt.asan_osx_dynamic.dylib`, which no clang kpp builds
  with has, so kpp brings it at its place in clang's resource directory beside itself, `lib\clang\19\lib\darwin\` (a
  release's own; in a build of kpp `tools\sysroot\llvm-macos.ps1` puts it there: the one file taken from LLVM's macOS
  release, pinned by the SHA-256 LLVM attests). Without one beside it kpp takes its clang's own, from that clang's
  resource directory (on a Mac, Homebrew's llvm@19 has it: CI's macos_spec runs the ASan snippets natively with it).
  The link takes it by that path (`-fno-sanitize-link-runtime`: clang would look in its own resource directory), the
  executable names it `@rpath/libclang_rt.asan_osx_dynamic.dylib` and looks beside itself (an `@executable_path`
  rpath), and kpp copies it there, so the program runs on a Mac wherever it is copied with it. Without the file a
  build says where it belongs and where it comes from. FreeBSD and macos-x64: an error, kpp's toolchain has no runtime
  for them (LLVM's x86-64 one needs macOS 13.7).
- C libraries kpp compiles and the prebuilt libraries it links are not instrumented (a configuration's
  `cFlag("-fsanitize=address")` adds kpp's C libraries); their memory still comes from ASan's malloc.
- A configuration in build.kpp: `project.configuration("asan", "debug").sanitize("address");`. Such a configuration
  never links incrementally (link.exe's /INCREMENTAL and ASan's runtime do not go together).

## The build description

A project's builds are described in `build.kpp`, a kpp file at the project's root. The project has `src/` for its
code and `libraries/` for its own libraries and forks. One project may build several executables from shared
sources: a target leaves files out (its other program's `main`) instead of having its `main` replaced. The
description is one for every tool, the command line and the editors alike, in kpp itself, and a project needs none to
start.

### build.kpp

- **What it is.** kpp compiles `build.kpp` on its own, with the standard library and projectlib (`Project`,
  `Executable`, `Step`), and runs its `build` function in the interpreter once, for every target and configuration
  ("Targets and configurations", below). The function can compute (loops, functions, the standard library), but it
  can only describe: it fills in a `Project`, and kpp builds what that says.
- **It cannot act.** It cannot read a file, start a process or call C: that is the interpreter's limit, so no
  separate sandbox is needed. What a used library's description can still point kpp at (its roots, system libraries
  and use() paths) is confined, and the rest of a used library's description is not taken: design.md, "What a
  library's build.kpp can do".
- **Its errors are kpp errors**, with the same Error List, colouring and editor navigation.
- **The program does not see build.kpp's declarations.** What crosses over are the `config::` constants the build
  sets.
- **Inputs from outside come only from the command line.** `kpp --set SDK=D:\sdk` is read as
  `project.setting("SDK", "C:/sdk")`, so a build depends only on its files and its arguments. The arguments are part
  of the server's key.
- **Its result is kept** until build.kpp, projectlib, the settings or kpp change.
- **Its budget:** `build()` and `describe()` run as one evaluation of at most 32 million steps and 32 million values
  made, where a constant expression has a million steps (the interpreter's ConstBudget), and a loop that never ends
  stops at its line with "an evaluation of more than 32 million steps".

```kpp
void build(Project& project)
{
  project.use("json");                                  // every executable uses it
  project.configuration("fastdebug", "debug").optimize = true;

  Executable& game = project.executable("game", {"src"});
  game.linkAfterBuild("{exe}", "bin/{configuration}/game.exe");

  Executable& tests = project.executable("game-test", {"src", "tests"});
  tests.exclude("src/Main.kpp");
}
```

- **The command line.** In a directory with build.kpp, or below one, the compiler with no sources builds the
  project:

  ```
  kpp                     every target, debug
  kpp release             every target, release
  kpp game fastdebug      one cell: a target in a configuration
  kpp game --run          build it, then run it
  kpp --test              build and run the tests
  ```

  debug is the default and may be written out (`--debug` and `--release` say the same). A file or directory given on
  the command line still means a plain build of those sources, with no build.kpp.
- **Targets.** `project.executable(name, roots)` is one program. It gets the project's settings and libraries, plus
  its own. Each target is a whole program: two executables from one `src/` share the front end through the server,
  but each generates its own code. `exclude` leaves files out, so each program has exactly one `main`.
- **Configurations.** `debug` and `release` are built in. `project.configuration("asan", "debug")` adds one based on
  another ("Targets and configurations", below).
- **Steps** are for what is not compiling kpp or C: build information, copies after the build ("Steps after the
  build") and programs of the project's own choosing ("Command steps"). Only the root project declares steps: a
  library's build.kpp may not, so adding a library runs none of its code on your machine (design.md, "What
  build.kpp can run").
- **With no build.kpp** the project is the defaults: the directory's name, one executable from `src/`, debug and
  release, no libraries. `kpp new hello` writes build.kpp, `src/main.kpp` and a `.gitignore`.

### Building a project

compiler/src/Project/ and projectlib/Project.kpp; tests/project.ps1 in run_tests.cmd.
- **The commands.** In a directory with build.kpp, or below one, `kpp` takes executables' names, not sources:
  - `kpp [targets] [configurations]` builds those cells, every target when none is named, debug when no
    configuration is;
  - `kpp NAME --run ARGS` builds and runs one; one built for another platform (`--target freebsd`, linux) is an error
    before the build, as `kpp --run`'s: build it without `--run`;
  - `kpp --run FILE.kpp ARGS`, with no target or configuration named before `--run`, is the one exception to names:
    it runs that file with ARGS, as outside a project, and a FILE.kpp that is not there is an error. Any other first
    argument (`kpp --run input.txt`, a directory) goes to the project's program, and `kpp NAME --run FILE.kpp` gives
    it a .kpp file;
  - `--generate-visual-studio-files` and `--generate-vs-code-files` write one solution for all executables, whose
    builds run `kpp NAME CONFIGURATION --msvc-diagnostics`, so an edit of build.kpp needs no new project files; with
    `--server-idle MINUTES` beside them, the files' builds have that option too: an IDE's builds whose compile
    servers stay that long, or with 0 exit once each build is done (`--no-server` beside them is that command's
    own: build.kpp is described without a server);
  - `--no-server` builds without the compile server: each cell's build runs in a kpp process that ends with it, so
    nothing stays in memory afterwards, and the next build reads the whole program again (unchanged modules keep
    their objects); `--server-idle MINUTES` keeps the servers, each for that long after its build ("How long a
    compile server stays" above);
  - `kpp TARGET CONFIGURATION --emit-asm FILE` writes the assembly of that cell's code beside its build ("The
    assembly of a build" above);
  - `--set NAME=VALUE` gives a setting, and `--stop-server` stops
    the project's servers, every one whose arguments name a file of the project (a build with options of its own,
    `--verbose` or another `--toolchain`, has a server of its own) and those that answer its code queries (`kpp query`,
    `kpp --mcp`), and says which it stopped; `--verbose` shows
    kpp's report of each build (its phases' times), which a project's builds otherwise keep quiet; `--registry URL`
    takes registry libraries from a registry over HTTPS, `--registry DIR` from a store in a directory, and `--locked`
    makes a change of build.lock an error ("build.lock and the copies");
  - `--rebuild` builds the cells asked for from scratch, and `--clean` only takes their kpp build state away: every
    compile server whose build writes the cell's executable stopped, then the executable and what kpp and the link
    write beside it deleted: under its name (`EXE.N.o` and `.hash`, the modules' objects; `.ll`; `.link.pending`,
    `.link.state`, `.command`, `.inputs` and the response files; `.debug`; the directory `EXE.versions`, the modules' earlier
    objects) and under its stem (`.pdb`, `.ilk`, `.natvis`, `.lib`, `.exp`). It says how many files went. The C
    libraries' objects stay (`build\clib\`, shared by every cell: a Rebuild of one Visual Studio project rebuilds no
    other project, and `kpp measure`'s clean build keeps them too), and so does the opt-in shared object cache
    (KPP_OBJECT_CACHE: keyed by all an object is made of, the compiler included, so it gives a rebuild nothing stale);
  - `--check` runs kpp's check of each cell (its front end, which writes no executable) and nothing else: no C
    library compiles, no link, no step; it says `kpp: checked NAME (CONFIGURATION, ...)` and exits 0 when the check
    found no error;
  - `kpp` alone in a console shows a menu of these, each with its command, and so in Git Bash (mintty) and Cygwin,
    whose terminals give programs a pipe, not a console (its name, `\msys-...-pty0-from-master`, says it is one).
    With input from a file or another pipe, it lists the commands, says it asked nothing, and exits with 2. `kpp new
    [DIR]` writes build.kpp, `src\main.kpp` and a `.gitignore` (`build/`, `.vscode/` and `build.kpp.user`, below).
    `kpp new --help` prints its usage; any other argument that starts with `-`, and a second directory, is an error
    that writes nothing.

  An argument that is an existing file or directory makes it a plain build of those sources.
- **How build.kpp runs.** kpp runs `kpp --run-build matrix` on build.kpp, projectlib and a generated
  `build\kpp\settings.kpp` (the `--set` values and the project's name), through the compile server. The interpreter
  (GlobalScope::runBuild) default-constructs a Project, runs build(project) and then projectlib's
  `String describe(const Project&)` (which runs configure() for every cell), and kpp reads the text it returns.
  The description is made in parts at once, as many as kpp's threads and at most 8: each part is an evaluation on a
  thread of its own that runs build(project) and then `kppDescribe(project, part, parts)`, the part of describe()'s
  text with its share of the cells, in their order (the lines before the cells in the first part, those after them
  in the last, which have fewer cells for it), and the parts joined in order are describe()'s text, whatever the
  number of parts. A cell needs nothing of another (configure() has a copy of its own, and build.kpp writes no
  global). The answer is describe()'s on one thread at any thread count: the parts together, build() counted once,
  stay within the budget, and when a part fails or they do not, the description is made again on one thread, whose
  error is the one said.
  Nothing is linked or run. An I/O call in build() is an error naming it: `build.kpp:4: a call to puts, a C function,
  which has no body to run at compile time`. The result is kept, keyed by build.kpp, projectlib, the settings and kpp
  itself.
- **projectlib** (`projectlib/Project.kpp`). Lists are `Vector<String>`, paths join with `+`
  (`project.cInclude(project.setting("ROOT", "C:/x") + "/include")`), and executables and C libraries are Deques, so
  the reference `executable()` returns stays valid. Settings are methods: `game.linkAfterBuild("{exe}",
  "bin/game.exe")`, `game.debug(command, arguments, directory)`, `library.standard("c++20")`. `{exe}` (the
  configuration's executable) and `{configuration}` are expanded in the steps, and in debug()'s command, arguments
  and directory as well. `kpp NAME --run`, F5 in the generated Visual Studio project and VS Code's launch.json then
  start each configuration's own program: `game.debug("copies/{configuration}/game.exe")`. A name per configuration
  that is not the configuration's own is made in configure(Cell&), below, from `cell.configuration.name`
  (`"bin/" + name + "/game.exe"`). tests/project.ps1 checks both.
- Not built yet: `kpp add`, and kpp.net as the registry a project takes its libraries from when it names none
  (`--registry URL|DIR` or build.lock names one: "build.lock and the copies").

### Build information

`game.buildInfo()` gives the program `buildInfo::` constants that kpp reads itself, so that no script of the project
runs before the build. kpp writes them as `build\kpp\buildinfo\TARGET\BuildInfo.kpp`, one of the program's sources,
before each build and each check (`--check`, an editor's), and only when its text changes, so an unchanged number
recompiles nothing.

```kpp
game.buildInfo().countSince("e20534c41b745b1dae4f29bc4e7cb43ad0b2cd6d", 82606).text("version", "version.txt");
```

| Constant | What it is |
|---|---|
| `buildInfo::number` (i64) | HEAD's commits (`git rev-list --count HEAD`); with `countSince(COMMIT, BASE)`, the commits after COMMIT plus BASE; with `given(NUMBER)`, that number and no git read |
| `buildInfo::revision` | HEAD's commit, its whole hash; `""` with `given` |
| `buildInfo::NAME` | `text(NAME, PATH)`'s: the project file's text, its trailing blanks and line ends left out; the file must be in the project |

- **git.** kpp finds the repository at the project's directory or above it (a worktree's `.git` file too) and reads
  HEAD's commit from git's files. When it is the one the written file was counted at, no git runs, since a count of a
  long history takes seconds with a cold disk cache. Otherwise kpp runs git itself, a fixed command line with the
  repository's fsmonitor hook off, found on PATH's absolute directories (never the project's or the current
  directory) or in `C:\Program Files\Git`.
- **Errors, not guesses:** no repository, no git, a shallow clone (its count is not the history's: `git fetch
  --unshallow --filter=tree:0 origin`), a COMMIT not in the history, a given number of anything but digits, a text
  file outside the project or missing. A build without git (a packager's, a release branch whose number is the
  official one) gives the number: `if (project.setting("buildNumber", "") != "")
  info.given(project.setting("buildNumber", ""));` with `kpp --set buildNumber=87995`.
- Tested by tests/project.ps1, section buildinfo.

### Steps after the build

kpp copies and writes files itself, inside the project's directory, after a build that wrote the executable (and
with `--keep-going` when one is there), in the order given. Paths are relative to the project's directory, `{exe}`
and `{configuration}` expanded as in the commands, and both ends must be inside the project (links and junctions
followed): one outside is an error.

| Step | What it does |
|---|---|
| `linkAfterBuild(FROM, TO)` | TO made a hard link to FROM, replacing what is there (a copy where a link cannot be made, which kpp says); TO's directory made |
| `linkAfterBuildIfThere(FROM, TO)` | the same, nothing when FROM is missing (a PDB) |
| `linkDirectoryAfterBuild(FROM, TO)` | every file under the directory FROM linked at the same path under TO (a copy where a link cannot be made); a file that is there and the same is left, and nothing under TO is removed (an app bundle's Resources) |
| `writeAfterBuildIfMissing(PATH, TEXT)` | PATH written with TEXT when it is missing; one that is there (a config file a person edited) kept |

Two builds at once (Visual Studio builds two executables together) write each file through a name of their own,
moved into place. Tested by tests/project.ps1, section buildinfo.

A `linkAfterBuild` or `linkAfterBuildIfThere` of the executable itself, in a configuration with
`sanitize("address")`, also places AddressSanitizer's runtime files that the build put beside the executable into
TO's directory ("Sanitizers" above), each copied only when it is missing there or differs.

### Command steps

A project runs programs of its own choosing as steps of a target (design.md, "What build.kpp can run": the
project being built may, a kpp library may not). A step is a program with its arguments, the files it reads
and the files it writes; kpp runs it only when it is out of date.

```kpp
void build(Project& project)
{
  Executable& game = project.executable("game", {"src"});
  // before the compile: it writes a source file
  game.step("protocol").run("tools/generate", {"protocol/xdg-shell.xml", "src/XdgShell.kpp"})
      .input("protocol/xdg-shell.xml").output("src/XdgShell.kpp");
}

void configure(Cell& cell)
{
  if (cell.platform != Platform::Mac)
    return;
  // after the link: it names the executable
  Step& dsym = cell.target.step("dsym");
  dsym.run("dsymutil", {"{exe}", "-o", "{exe}.dSYM"});
  dsym.input("{exe}").output("{exe}.dSYM/Contents/Info.plist");
  cell.target.step("dsym-plist").run("scripts/update-dsym-info-plist.sh", {"{exe}.dSYM/Contents/Info.plist"})
      .input("src/Info/BuildVersion.kpp").after(dsym);
}
```

| Call | What it says |
|---|---|
| `target.step(NAME)` | the step NAME of the target, made when new; NAME is letters, digits, `_`, `-` and `.` |
| `.run(PROGRAM, {ARGUMENTS})` | the program and its arguments, each argument passed as it is: no shell reads them, so `&&`, a pipe and `>` mean nothing (a script is a file of the project, run as the program). A bare name is found on PATH; a name with a `/` is a file of the project |
| `.argument(TEXT)` | one more argument |
| `.input(PATH)` | a file it reads, or a directory (every file under it) |
| `.output(PATH)` | a file it writes, inside the project's directory; its directory is made |
| `.after(STEP)` | it runs after that step of the same target, and again whenever that one ran |
| `.directory(PATH)` | where the program starts: the project's directory without it |

Paths are relative to the project's directory; `{exe}` and `{configuration}` are expanded everywhere, as in
the steps after the build.

- **When a step runs.** On its first build; when a file it reads has another size or time than at its last
  run (a file added to or removed from an input directory too); when a file it writes is missing; when its
  program, arguments or directory changed; and when a step it comes after ran. A step that names no input,
  no output and no step before it runs on every build. kpp keeps what each step last ran with in
  `build\kpp\steps\TARGET\CONFIGURATION\NAME.txt`; `--clean` and `--rebuild` remove it, so every step runs
  again. A build with nothing changed starts no process.
- **Before or after.** A step that names `{exe}` anywhere, or comes after one that does, runs after the link
  of a build that succeeded, before the steps after the build (a `linkAfterBuild` takes what a command made
  of the executable). Every other step runs before anything compiles, so what it writes can be a source
  file of the program or of a C library.
- **Order.** The order build.kpp gives them, each after the steps it names with `after` and after the step
  that writes a file it reads, one after another.
- **What kpp shows.** A line per step run, with why and the command: `kpp: step dsym (C:\...\game.exe
  changed): dsymutil.exe ...`, then the program's own output. A program that cannot be started, exits with
  another code than 0, or does not write a file it said it writes, fails the build, and the step runs again
  next time.
- **What is an error before anything runs** (under `--check` too): a step without a program, after a step
  that is not there, steps that wait for each other in a circle, an output outside the project's
  directory, one file the output of two steps, and a step in the build.kpp of a kpp library.
- **What never runs one:** `--check`, the language server, `--generate-visual-studio-files` and the other
  generators. A step whose output is a source file must have run once (a build) before a check finds it.
- Not built yet: a step over several cells (`lipo` of two architectures' builds), steps in parallel, a
  typed step that copies a directory. Tested by tests/project.ps1, section commands.

### build.kpp.user

How kpp builds the project for one person on one machine: the most configurations kept in memory, and how long
their compile servers stay (design.md 12). `compiler/src/Project/UserSettings.cpp`.
- **The file.** `build.kpp.user`, beside build.kpp, is never committed. `kpp new`'s .gitignore names it, and
  `*.user` (Visual Studio's own per-user files) is in most .gitignores already (kpp's own, for its libraries'
  projects). A project's command (a build, `--run`, `--test`, `--check`, `options`, the IDE files; not
  `--stop-server`) that finds none writes it, every setting at its default under a comment saying what it does,
  and says so: `kpp: wrote C:\...\build.kpp.user, your settings for building this project, each at its
  default: it is yours alone, keep it out of git`. One that cannot be written is a warning, and the defaults
  hold. It is written under a name of the process's own and moved into place: Visual Studio builds two
  targets at once.
- **Its lines** are `NAME = VALUE`, `//` comments and blank lines (a byte order mark and CRLF line ends are
  read too). A setting it does not give has its default. A name kpp does not know, a setting given twice and a
  value out of range are errors, each with its line (``build.kpp.user:3: error: kpp has no setting
  `maxConfigurations` (build.kpp.user's settings: maxConfigurationsInMemory, serverIdleMinutes)``), and the command builds
  nothing until the file is fixed: no setting is silently not what its line says.
- **`maxConfigurationsInMemory`** (a whole number from 1 to 1000, 2 by default): the most of the project's
  configurations whose compile servers stay. A configuration built through the compile server (`kpp debug`, `kpp
  release`, Visual Studio's builds of it) keeps a server for each target it built, holding its program for the next
  build, which is then incremental: a project of a game and its tests keeps two in debug. When one configuration more
  is built, the servers of the one built least recently exit, all of them; its next build starts a new server, which
  reads the whole program again (unchanged modules keep their objects). With 2, debug and release stay incremental
  side by side, and a third (final, fastdebug) takes the place of the one used least recently.
  - **How it is kept** (server.cpp, beyondProjectLimit): a server of a project's cell (one whose builds run
    in the project's directory and write `build/CONFIGURATION/`) checks itself every 2 s between its builds,
    as it checks its kpp's stamp. A configuration was used when the last of its servers that run was, which
    is when that server's record (`KEY.args` in the server directory) was last written: its client writes it
    as it starts the server, and the server as each build starts and ends and every 2 s during one. (Which
    servers run: on Windows the process list's, each running from its copy `kpp-server-KEY.exe`; on POSIX
    those whose `KEY.lock` is held.) A server
    whose configuration has `maxConfigurationsInMemory` of the project's other configurations used after it
    logs why and exits (`the project's configuration debug was used before 2 of its others (release, third),
    and its build.kpp.user keeps 2 (maxConfigurationsInMemory): exiting`). No server exits during a build,
    so a project that builds more configurations at once than its limit keeps them all until their builds
    end. An edit of the file holds at the servers' next check; while it has an error, they keep the limit
    they read last.
  - **Not counted:** build.kpp's description's server (one per project, small) and `kpp --test`'s, which
    builds in kpp's run cache (run.cpp): they end after an idle hour.
- **`serverIdleMinutes`** (a whole number from 1 to 10080, 60 by default): the minutes a compile server of the
  project's cells stays in memory after its last build before it exits ("How long a compile server stays" above).
  The servers read it at their check, every 2 s, so an edit holds at once, also for servers that run. A build with
  `--server-idle MINUTES` says another time for its server, until that server's next build. build.kpp's
  description's server and `kpp --test`'s stay an hour, or as long as the command line's `--server-idle` says.
- **Tested by** tests/project.ps1 (usersettings) and CI's Linux step "a project's configurations within
  build.kpp.user's limit": the file written with the default; two targets built in debug, release and third
  leave release's and third's servers, debug's two logging why; app built in debug again takes both of
  release's away; the limit lowered to 1 leaves debug's alone; `maxConfigurationsInMemory = 0` builds
  nothing.

### The lowest kpp a project builds with

`project.minimumKpp` is the lowest kpp that builds the project, `major.minor.patch` (a missing part
is 0); empty, the default, is any. An older kpp stops with one error before it compiles anything:

```kpp
void build(Project& project)
{
  project.minimumKpp = "0.2.2199"; // kpp 0.2.2199 or newer
  project.executable("game", {"src"});
}
```

```
build.kpp: error: this project needs kpp 0.2.2199 or later, and this is kpp 0.2.2190 (the releases: https://github.com/kovarex/kpp/releases)
```

- **Before build.kpp is compiled.** kpp reads each `minimumKpp = "VERSION"` from build.kpp's text (a
  string literal, outside `//` comments) before it compiles build.kpp, so the error comes first and alone
  also when build.kpp uses a setting the older kpp's projectlib lacks, which would otherwise stop it with
  that setting's error. A value build() computes is checked once build.kpp has run, before the sources
  compile. A used library's `minimumKpp` (below) is read the same way, and the error names the library.
- **Compared with** kpp's own version, as a library's (`kpp --version`'s; 0.2.N+dirty counts as 0.2.N): a
  kpp built outside a git checkout has no version, and a project with a `minimumKpp` is an error there,
  not a guess. A value that is not a version is an error naming it.
- **A kpp from before 0.2.2199** has no `minimumKpp` in its projectlib: it stops at that line of build.kpp
  with an error that names the setting, so a comment there saying which kpp is needed is the message it
  shows.
- **Tested by** tests/project.ps1 (libraries) and CI's Linux step "a project's lowest kpp": this kpp's
  own version builds; its next patch is refused with the one error, also beside a setting of a later kpp
  and when build() computes the value; a commented assignment is none; `"two"` is no version; a used
  library's names the library.

### kpp libraries

**A library is a project without an executable.** Its build.kpp declares it with
`project.library(NAME)` instead of `project.executable(...)`, and its sources join the program of
every executable that uses it. Tested by `tests/project.ps1`.

```kpp
// libraries/json/build.kpp
void build(Project& project)
{
  Library& json = project.library("json");
  json.version = "0.1.0";        // major.minor.patch: required
  json.license = "Apache-2.0 WITH LLVM-exception"; // SPDX
  json.minimumKpp = "0.1.0";     // optional: the lowest kpp it compiles with
  json.root("src");              // its sources; none given: src
  json.test("tests");            // sources only its own tests build
  json.use("base64");            // a library it uses
}
```

- **The fields** are the registry's manifest (library-registry.md, "What a library is"): `name`
  (from `library()`), `version`, `license`, `minimumKpp`, the source roots and the test roots.
  `version` must be `major.minor.patch`. kpp compares `minimumKpp` with its own version ("Versions"
  below: `kpp --version`'s; a build with changes, 0.2.N+dirty, counts as 0.2.N) and refuses a
  library that needs a newer one. A kpp built outside a git checkout has no version: a library with a
  `minimumKpp` is then an error, not a guess. A `minimumKpp` written as a string literal is read
  from the library's build.kpp before it is compiled, as a project's is ("The lowest kpp a project
  builds with", above).
- **More fields** (library-registry.md): `revision`, the package revision (0 when not given; a
  port's version is upstream's, `zlib 1.3.2#1`); `upstream(NAME, VERSION, URL, SHA256)`, where a
  port's code comes from; `converter`, the kpp version whose converter wrote a port's sources;
  `targets({Platform::Windows, Platform::Linux})`, the platforms it supports: a program built for
  another that uses it is an error naming it, before anything compiles (tests/project.ps1, section
  publish); `summary`, `homepage`, `repository` (optional, https:// URLs) and `author(NAME)`, for
  the library's page; `release(PATH)`, what its releases hold beside what they always do ("Publishing
  a library" below); `cInclude(DIR)` and `cInclude(DIR, Platform::Linux)`, a C include directory inside
  the library's own directory (one outside it is an error, as for roots), which the C import searches for
  the library's imports and those of every program that uses it, after the program's own directories,
  and whose files are in every release (tests/project.ps1, section cinclude). A library's name is an
  identifier; a registry name is lowercase letters, digits and `_`.
- **Using one:** `project.use("json")` for every executable, `game.use("json")` for one, and
  `json.use("base64")` in a library. `use("json", "0.2")` also states the lowest version that will
  do; a lower one is an error. `use("json", local("../json"))` gives the library's directory,
  relative to the build.kpp that says it.
- **For some platforms:** `use("openssl", Platform::Linux)` uses it in a build for that platform alone (its
  `--target`, as `systemLibrary(NAME, Platform)`), one `use()` for each platform, after a lowest version or a
  directory too (`use("openssl", "3.5.10", Platform::FreeBSD)`). A build for another platform leaves it out, its
  sources, options and system libraries, and so the libraries it uses unless something else uses them there; such a
  library need not support that platform (`targets()`), as a program for Windows and Linux uses the OpenSSL port on
  Linux and Windows' own TLS on Windows. Its code is the platform's own: in files that say `requires
  config::platform == Platform::Linux`. Every `use()` is resolved whichever platform a build is for, so build.lock
  pins its release all the same (tests/project.ps1, sections publish and registry).
- **Where `use("json")` looks,** in order:
  1. the project's `libraries/json` (the root project's, for the whole graph: so it is also the
     override of a library a library uses, and of the registry's later);
  2. for a library in a directory named `libraries`, next to it (`libraries/base64` for
     `libraries/json`), so the libraries of one `libraries/` directory use each other and each
     builds and tests on its own;
  3. kpp's own libraries: `libraries\` beside `stdlib\`, a release's (the official libraries,
     this release's versions: so the installed kpp alone builds a project that uses httpclient,
     with no checkout), or a checkout's for a build of kpp. `kpp --version`
     names the directory and its libraries (`libraries: C:\Program Files\kpp\libraries (base64,
     bcrypt, ...)`). The project's own copy, by 1 or by `local(...)`, comes first;
  4. the registry: the release build.lock pins, or the one minimal version selection chooses, from
     kpp's cache, downloaded into it from a registry over HTTPS or unpacked into it from a store in a
     directory (`--registry URL|DIR`, else the one build.lock names); "build.lock and the copies" below. A
     library in none of them is an error naming where kpp looked.
- **What kpp does with it:** it describes the library's build.kpp (the same configuration and `--set` settings; the
  description is kept in the using project's `build\kpp\uses\NAME`, never in the library's directory, which may be
  read-only, as an installed kpp's libraries are; a file kpp cannot write is an error that names it), checks the
  version and minimumKpp, gives kpp its roots as the library's, with its scope ("Library scopes" below), and does the
  same for the libraries it uses, depth first. The descriptions are made before that, at once, each in a kpp of its
  own, a level at a time (the libraries the project uses, then those they use), where kpp finds a library first (all
  but the registry's); one that fails or says anything is made again in its turn, which says it. The first level starts
  with the description of the project's own build.kpp, for the libraries its text names in quotes: a name that is no
  use() costs a description nobody reads. A library rooted at
  its own directory (`root(".")`, a converted C library's) keeps its build.kpp out of its sources (kpp passes
  `--exclude`); the cell's kpp options apply to its roots too, so a cell's `--ext .kpp` leaves out the C headers
  beside a converted library's kpp. One name in two directories is an error: a program has one copy of each library.
  Only the library part of its build.kpp is read: its executables and their commands are never built or run, and C
  libraries (`cLibrary`) in a used library are an error (not built yet).
- **System libraries:** `lib.systemLibrary("ssl")`
  is linked by every program that uses the library, its own tests included, as
  `Executable::systemLibrary` is for one executable (kpp's `--lib -lssl`). With a platform,
  `systemLibrary("ssl", Platform::FreeBSD)`, only a build for that platform (its `--target`, from
  build.kpp's arguments or the command line; windows without one) links it. Each name is linked once
  however many libraries name it. Tested by `tests/project.ps1` (a library linking version.dll for
  Windows, and a library no platform has for FreeBSD, left out; with FreeBSD's sysroot beside kpp,
  `kpp --target freebsd` fails to link that one and leaves out the same library for Linux).
  An executable's own takes a platform the same way (`app.systemLibrary("ssl", Platform::FreeBSD)`),
  and is linked once with its libraries' of the same name.
- **A program's own .natvis:** `game.natvis("tools/game.natvis")`, a file
  relative to the project with Visual Studio's display rules for the program's types, is linked into
  the PDB of a `--debug-info` build for Windows beside the rules kpp writes for the standard library
  (kpp's `--natvis FILE`; link.exe's or lld-link's `/NATVIS`, lld's MinGW driver's `--Xlink`).
  Visual Studio finds it with the program (debugging.md, "Values in Visual Studio"). A missing file
  fails the link. Tested by `tests/natvis.ps1` (natvis\project). A change of the file alone links
  again: kpp keeps the stamps (size and time) of the link's inputs besides kpp's objects, the
  .natvis files and the libraries, those named by path (`linkFile`) and its C libraries', in
  `<exe>.link.inputs`, and links when one differs, also where the compile server replays an unchanged
  build (project.ps1's linkinputs part).
- **Files to open from Visual Studio:** `project.solutionFile("data/changelog.txt")`, a file relative to the project,
  is listed in the generated solution's folder *Solution Items* (a solution folder: it builds nothing, and Go To File
  finds it). A file that is not there makes `--generate-visual-studio-files` an error. VS Code's files need nothing:
  it shows the whole directory. Tested by `tests/project.ps1` (matrix). A path may be a pattern, `*` and `?` within a
  name and `**` for any number of directories (none too): `project.solutionFile("data/base/**/*.lua")` lists every Lua
  file below data/base, sorted; one that matches no file is an error too. build.kpp itself is listed without being
  named. Each file is in a folder of *Solution Items* per directory below the project's (data, base in it, prototypes
  in that), as the files are on disk, and once however many patterns name it; a file outside the project's directory
  is in *Solution Items* itself.
- **`kpp --test [names] [-- runner arguments]`** builds and runs the tests (design.md, "kpp --test and
  the runner") of the executables and libraries named, all when none is: each one's roots, a
  library's test roots too, through `kpp --test` with its build's options, once the C libraries it
  links are built for its configuration. `kpp --test -- --filter "json.kpp > parse"` runs some.
  The exit code is 1 when a test failed. The `test` blocks in the source roots of the libraries a
  program uses are in its test build too, so a library keeps its tests in its test roots when they
  should not run in its users' tests.
- **In an editor** (`kpp --lsp`), a library project is checked as its sources and test sources,
  with its `test` blocks.
- **A library's own build** (`kpp` in its directory) builds nothing: it has no executable.

#### Publishing a library

`kpp publish --registry URL` in a library's directory makes a release of it and sends it to the registry at
the https:// URL ("A registry over HTTPS" below); `kpp publish --store DIR` writes it into the store at DIR
instead, laid out as kpp.net's ([kppnet/registry/layout.md](../kppnet/registry/layout.md)). `kpp publish NAME`
names the library when build.kpp declares several; `--registry` and `--locked` are also a build's, for the
registry libraries it uses (its tests are built with them). `kpp login` adds the computer's key to the
publisher's account on a registry over HTTPS first (below). Tested by tests/project.ps1, sections publish and
https.

```
kpp publish --registry https://kpp.net/registry/
kpp: testing zlib (debug)
kpp: signing zlib 1.3.2#1 with C:\Users\me\.ssh\id_ed25519 (SHA256:gQ2u3T...)
kpp: sending zlib 1.3.2#1 (sha256-tree:84a9...) to https://kpp.net/registry.cgi/publish
kpp: https://kpp.net/registry/: kpp.net keeps zlib 1.3.2#1 (sha256-tree:84a9...) back until kovarex confirms it with the code kpp.net mailed to kovarex's address: ...
kpp: the code from the mail for zlib (Enter: none now): 4829 1374
kpp: https://kpp.net/registry/: published zlib 1.3.2#1 (sha256-tree:84a9...) by kovarex, who owns the name now
```

- **What a release holds:** build.kpp, the library's roots, the paths `release(PATH)` names, its C
  include directories (`cInclude`, every platform's), and the files at its top whose names start with
  README, LICENSE, LICENCE, COPYING, NOTICE, AUTHORS or CHANGELOG (in any letter case). Left out:
  anything whose name starts with a dot (`.git`), the test roots unless `release()` names them, and at
  the top `build/`, `libraries/` (the libraries it uses, which are releases of their own),
  build.kpp.user and build.lock (the library's own pins: its users choose the releases of the
  libraries it uses). A symbolic link or another file that is not a regular one, two paths that
  differ only in letter case, a prebuilt binary (`.exe`, `.dll`, `.so`, `.lib`, `.a`, `.o`, `.obj`,
  `.pdb`...) and a path `release()`, a root or a C include directory names that the release would
  leave out are errors. A release has at most 65535 files and 64 MiB.
- **Its tree hash** is the registry's: tree_hash.py's manifest of those files, as stored (a line per
  file: SHA-256, size, path), and the SHA-256 of the manifest. kpp computes it itself and agrees with
  tree_hash.py byte for byte (the test unpacks the archive and hashes it with tree_hash.py).
- **Its archive** is a zip of those files in the manifest's order, dated 1980-01-01, stored without
  compression (not built yet: compression, with kpp's downloads). Packing the same files gives the
  same bytes.
- **Checked before anything is built:** a registry name; a version of three numbers and a revision
  of 0 or more; an SPDX `license` (its form; whether each identifier is on SPDX's list is not
  checked) and a licence file (LICENSE, LICENCE or COPYING) at the top; https:// URLs; all four of
  `upstream()`'s values, its SHA-256 as 64 lowercase hex digits; no `use()` by `local(...)`, which
  its users do not have (a published library names a registry library: `use("zlib", "1.3")`). The
  release comes after the registry's last one of the library (its index), by version then revision: the
  same one again, or an older one, is an error. A new revision of a version keeps every option of the
  version's last revision, of the same type: one taken away or changed is an error, unless
  `--breaking` says a kpp language change forced it (the index entry then has `"breaking": true`).
  Not built yet: the exported names compared (`kpp --exports`).
- **Then its tests run** (`kpp --test` of the library, in debug); a failure publishes nothing.
- **The signature:** `kpp publish` signs the release's name, version, revision and tree hash (the text
  in layout.md, ".sig") with the maintainer's SSH key through OpenSSH's `ssh-keygen -Y sign`, in the
  namespace `kpp-release`. The key is `--key FILE`, else `KPP_PUBLISH_KEY`, else `~/.ssh/id_ed25519`,
  and an Ed25519 one (`ed25519-sk` for a hardware key): another type is an error. ssh-keygen asks for
  the key's passphrase itself. A registry over HTTPS checks the signature against the library's
  maintainers' keys and names the maintainer as the index entry's `publisher`; in a store in a
  directory, the `publisher` is the key's fingerprint.
- **To a registry over HTTPS,** in one request: a `multipart/form-data` POST to the publish URL its
  `index/config.json` names (kpp.net's: https://kpp.net/registry.cgi/publish), of the parts `release`
  (JSON: the name, version, revision and tree hash, and the index entry's fields the release gives),
  `archive` and `signature` (layout.md, "Publishing"). The registry checks them and writes them into
  its store as below; kpp prints its answer, or its refusal (`... refused zlib 1.3.2#1 (HTTP 403): ...`)
  and ends with exit code 1.
- **The publisher's code:** a registry that keeps a release back until the code it mails the publisher
  confirms it (kpp.net's, which also keeps a new library's name until an admin approves it) answers so
  (`kpp-publish: pending`). kpp then asks for the code on a terminal and sends it with the library's name
  to the publish URL's `/confirm`, asking again after a wrong one; Enter alone leaves the release waiting,
  for the page the mail links to or for `kpp publish [NAME] --confirm --registry URL`, which sends the
  code for a release that waits (from stdin when no one answers on a terminal: one line). With input from
  a file or a pipe, kpp publish asks for no code.
- **`kpp login --registry URL [--key FILE] [--email ADDRESS] [--name NAME]`**, in a project's directory or
  not, adds the key kpp publish signs with (`--key`, `KPP_PUBLISH_KEY` or `~/.ssh/id_ed25519`, its
  `.pub` beside it) to the account of the address on the registry, after the code the registry mails
  there: the key joins the account's keys, with the computer's name, and an address no account has gets a
  new account, named NAME (kpp asks for it). A key that is not there is made with `ssh-keygen -t ed25519`
  when someone answers on a terminal (ssh-keygen asks for its passphrase). Its two requests go beside the
  publish URL that the registry's config.json names (`.../publish`): `.../login/code` with the address,
  then `.../login/key` (layout.md, "Publishing"). What kpp asks for (the address, the code, a new
  account's name) is read from stdin, a line each, when no one answers on a terminal.
- **Into a store in a directory,** in this order: the archive, its manifest and the signature under
  `archives/HH/HEX` (write once: an archive already there is kept), the library's `index/NAME.json`
  with the release added, `index/config.json` when the store is new, and a line of `log/YYYY-MM.jsonl`.
  Each file is written whole through a temporary file and a rename.

#### Library options

A project that adds a library learns which values the library needs from it, with their defaults.

```kpp
// libraries/zlib/build.kpp
Library& zlib = project.library("zlib");
zlib.option("debug", false, "Extra consistency checks (ZLIB_DEBUG)");   // bool, its default
zlib.option("window", 15, "Window bits");                               // int
zlib.option("strategy", "default", "Compression strategy", {"default", "filtered", "huffman"});
zlib.requiredOption("level", "int", "Compression level, 0 to 9");       // no default: users must set it

// the project's build.kpp
project.use("zlib").config("level", 6);              // for whatever uses it here
project.configuration("debug").config("zlib::debug", true);
```

- **A library declares its options** in its build.kpp, each with a type (bool, int, string), a
  default and a description. A string option may list its values. An option with no default
  (`requiredOption`) is required.
- **The library's code reads `config::zlib::debug`,** its own scope, so libraries never collide
  with each other or with the program's constants. It is an ordinary `config::` constant: in
  expressions, `if constexpr` and `conditional(...)`, at declaration scope too (kpp's
  `--config zlib::debug=true`; tests/spec/kpp/config_library_scope).
- **The user sets one** with `use("zlib").config(NAME, VALUE)`, or as a constant named
  `zlib::NAME` of the project, a configuration, a target or a cell (`config("zlib::debug", true)`),
  or with `kpp --config zlib::debug=true`. The later one wins, in that order, over the default.
- **No silent fallbacks.** These are errors, each naming the build.kpp, the cell and who set the
  value:
  - a required option nothing sets (the message names the option, its type, its description and
    the three ways to set it);
  - an option the library does not declare (the message lists the ones it does);
  - a `zlib::` constant when no target uses zlib;
  - a value not of its type, or not among a string option's values.
  They are checked for every cell whenever kpp reads the description: building, listing or
  checking in an editor.
- **`kpp options [targets] [configurations]`** lists each cell's library options: the value, the
  type, the default (or "required"), who set it ("the default", `use("zlib") in ...build.kpp`,
  "the configuration release", "the command line (--config)") and the description. The language
  server gets the same per cell (`ProjectCell::options`, project.hpp), and the registry lists a
  release's options (library-registry.md).
- **A library's own tests** (`kpp --test` in its directory) build with its defaults; a required
  option needs `--config` there.

#### config:: defaults in source

```kpp
// libraries/zlib/src/Deflate.kpp
// How hard deflate tries, 1 to 9.
config i32 level = 6;
config bool checked;          // no default: its users must set it

// the program's own, src/BuildConstants.kpp
// Leaves out the developer-only code in a build that ships.
config bool finalRelease = false;
```

- **A declaration** stands at a file's top level, first on its line: `config TYPE NAME = DEFAULT;`,
  or `config TYPE NAME;` for a required one. Types: bool, the integer types (i8 to u64, int,
  unsigned...; the default must fit), StringView (a plain `"..."` default) and an enumeration
  (`Platform`, `zlib::Mode`: named as from the global scope, the default `TYPE::NAME`). The `//`
  lines right above it are its description.
- **Its name** is `config::NAME` in the program, `config::LIB::NAME` in a library (its options'
  scope). The constant has the declared type.
- **Who wins:** its default is the lowest value. A library's are its options, as build.kpp's
  `option()`s are: set by `use("zlib").config(...)`, a `zlib::NAME` constant of the project, a
  configuration, a target or a cell, or `kpp --config zlib::level=9`, and listed by `kpp options`
  ("set by the default", with the declaration's FILE:LINE). The program's are set by its own
  constants of build.kpp and `--config`. kpp alone takes them too: `kpp --exe a.exe
  src` with no `--config` builds with the defaults.
- **Errors**, each at the declaration: a required one nothing sets; two declarations of one name
  that differ (both named); a value of another type (`--config level=x`, an i8's 300, a bool's 1);
  `debug`, `platform`, `mingw` or `tests` (kpp's own); a library's name declared both in source and
  by `option()`; a malformed declaration, one not first on its line, and one anywhere but a file's
  top level. A top-level `config` followed by a name is always a declaration.
- **How:** kpp reads the declarations from the tokens of the files that may hold one (src/config.cpp:
  a text check picks them, the lexer decides, so a commented-out one is not one), before any file is
  parsed, and writes them into `<config>` with their types; the parser drops their tokens. A compile
  server's build whose `<config>` changed (an edited default) is not incremental. kpp reads a used
  library's declarations the same way from its roots.
- **Open:** whether these replace build.kpp's `option()`; both work.

#### Library scopes

Adding a library must not mean changing unrelated code to remove an ambiguity, and each library decides whether its
names are scoped (design.md 16).

```kpp
// libraries/zlib/build.kpp: scoped, the default
Library& zlib = project.library("zlib");   // its users write zlib::compress, zlib::Stream

// libraries/util/build.kpp: a project's own foundation library
Library& util = project.library("util");
util.unscoped = true;                       // its names are bare everywhere, as the stdlib's
```

- **Scoped by default:** a program or another library names a library's declarations through its
  name, `zlib::compress`; inside the library (its roots and its test roots) they are bare. The
  name is the qualifier, so it must be an identifier: `project.library("te-xt")` is an error, and so
  is a library name that is also a C++ namespace or a top-level name of the program (`zlib::x` would
  be ambiguous).
- **`lib.thisReference = true`** is accepted and changes nothing: `this` is the object in every library's sources
  (design.md 23d).
- **`lib.unscoped = true`:** its names are reachable only bare, never as `NAME::x` (its name is for
  diagnostics only), and share the one global scope with the
  program, the other unscoped libraries and the C imports; a clash is a compile error. The
  standard library is unscoped. Meant for a project's own libraries and foundations; the registry
  shows it on the library's page.
- **Adding a scoped library never changes existing code's meaning.** There is no per-file
  `using`: a name means the same in every file.
- **What a project build gives its compile,** per root of each library a cell uses, in resolveUses' order:
  `--library-root NAME DIR` (scoped) or `--unscoped-library-root NAME DIR` (kpp's options); the program's own roots
  stay plain arguments, and the stdlib, which kpp adds itself, is unscoped. A library's own tests (`kpp --test` in its
  directory) build its roots and test roots as the program, so its names are bare there; the libraries it uses come as
  library roots. Visual Studio's project lists the libraries' files too. Tested by tests/project.ps1 (a bare use of a
  scoped library's function is "did you mean greet::greeting").
- **`kpp options`** lists each cell's libraries, `library zlib, scoped: zlib::NAME` or `library
  util, unscoped: its names are bare`, before their options; the language server gets the same
  (`ProjectCell::libraries`, project.hpp; `libraries` in `kpp/cells`, editors.md).

### C and C++ libraries

A C or C++ library a program links is one kind of target: kpp builds it from its sources, or takes it prebuilt, and
an executable links it by name.

```kpp
void build(Project& project)
{
  CLibrary& zlib = project.cLibrary("zlib");
  zlib.source("libraries/zlib");             // every .c/.cpp under it, or files one by one
  zlib.include("libraries/zlib");            // its own include directories
  zlib.define("ZLIB_CONST");
  CLibrary& native = project.cLibrary("native");
  native.source("libraries/native");
  native.include("libraries/imgui");
  native.standard("c++20");                  // a C++ file's standard: c++17 (unset) or c++20
  native.resource("libraries/native/game.rc");

  Executable& game = project.executable("game", {"src"});
  game.link("zlib");
  game.link("native");
  game.systemLibrary("gdi32");
}
```

- **Building one.** kpp compiles each source with the clang it already uses (clang-cl driver mode for Windows), in
  parallel, with the library's includes and defines, and starts each clang itself, with no shell between. It caches
  each object by the hash of its source, its flags and the headers clang reports (-MD). It archives the objects into
  `build\<configuration>\<name>.lib` with llvm-lib, again whenever an object was compiled or the objects are not the
  ones the archive was made of (`objects.rsp` beside it), so that a source removed or excluded leaves no object in the
  archive. `prebuiltLibrary(PATH)` takes a `.lib` as it is instead. A library's error is reported at its file and line
  in the same Error List.
- **Its configuration.** C libraries are compiled /MT (one CRT is linked) and with NDEBUG; an optimized
  configuration's at /O2, an unoptimized one's (debug) at /Od (libraryFlags in Project/CLibraryBuild.cpp), each in a
  directory of its flags' own. A configuration's `cFlag(FLAG)` adds a flag to every C library of its cells (`-flto`,
  `-fsanitize=address`).
- **A library's entries are a short list:** sources, excludes, includes, defines, prebuilt libraries, resources, the
  C++ standard, a precompiled or a prefix header and `objcArc`. It has no free-form flag, so its build stays readable
  and the registry (library-registry.md, "C dependencies") can take the same list.
- **Other platforms.** A program built for another platform (its `--target`, build.kpp's or the command line's) has
  its C libraries built for that platform: clang for the target's triple with the target's sysroot (the program's
  `--sysroot`, else the one beside kpp), `-c -O2 -DNDEBUG -w -fno-stack-protector`, ELF objects and an archive
  llvm-ar makes, `build\clib-linux\NAME.a` (`build\clib-freebsd\...`), so that building for one platform leaves
  another's objects as they are. Every entry of a library may name its platform, as `systemLibrary(NAME, PLATFORM)`
  does: `source`, `exclude`, `include`, `define`, `prebuiltLibrary` and `resource` with a `Platform` second argument
  count only in a build for that platform (`numbers.define("PLATFORM_ID=2", Platform::Linux);`, kept as "linux
  PLATFORM_ID=2", compiler/src/Project/CLibraryBuild.cpp's forPlatform), and an entry without one counts on every
  platform. So does an include directory of the C import, an executable's or the project's `cInclude` (kpp's
  `--cinclude`): `game.cInclude("libraries/libbacktrace", Platform::Linux)` for the import only Linux's files have.
  An include directory that starts with `=` is in the target's sysroot, as GCC's `-I=` (which Visual Studio's clang
  does not take with a Windows sysroot path): SDL3's `include("=/usr/include/dbus-1.0", Platform::Linux)`; in a build
  for Windows it is an error. A resource script in a build for Linux or FreeBSD is an error (only a Windows program
  links a .res). A library with C++ files links its C++ library, which an ELF object does not name as a COFF one
  names MSVC's: libstdc++ statically for Linux (`-l:libstdc++.a`, so the program needs no particular libstdc++ of the
  system it runs on), libc++ and libcxxrt for FreeBSD. The Linux sysroot carries libstdc++'s headers and libraries for
  it (tools/sysroot/linux.ps1, linux.sh on Linux). Test: tests/targets.ps1's C library project
  (tests/targets/clibrary, a C file, a C++ file and a define per platform), built and run for Windows, built and run
  under WSL for Linux, and built and linked statically for FreeBSD: `42 windows 10`, `42 linux 10`.
- **Objective-C and frameworks, in a build for macOS.** A library's `.m` and `.mm` files (Objective-C,
  Objective-C++) are sources there, beside its `.c`, `.cc` and `.cpp`: under a directory given as a source, or named
  (`cocoa.source("src/video/cocoa", Platform::Mac)`). In a build for another platform they are no sources, as a
  header is none. `cocoa.objcArc()` compiles them with automatic reference counting (`-fobjc-arc`), as code written
  for it needs (SDL3's Cocoa files). A `.mm` file is a C++ file too: the library's C++ standard, and libc++ at the
  link. A precompiled header is not used for them (it is C's or C++'s). What crosses into kpp is still C functions: a
  kpp program reaches AppKit or Metal through a `.m` or `.mm` file of its own that exports them. A target links
  Apple's frameworks by name: `game.framework("Metal")`, and `game.weakFramework("CoreHaptics")` for one the program
  must also start without (its symbols are null there); both count in a build for macOS only, with lld and with
  Apple's linker (`--toolchain xcode`) alike. Test: tests/targets/objc (a C, an Objective-C and an Objective-C++ file
  with ARC, Foundation and a weak CoreHaptics: `objc 42 7 5`), built and run by ci.yml's macos_host job with both
  toolchains, in debug and release.
- **A universal executable.** macOS programs for both of Apple's processors are one file, the arm64 and the x86-64
  executables joined by `lipo`. In build.kpp that is a cell that compiles nothing: in `configure(Cell& cell)`,
  `if (cell.configuration.name == "universal") cell.universal({"arm64", "x64"});` names the configurations whose
  executables of the same target it is made of, each a configuration with its own `--target` (`macos`,
  `macos-x64`). `kpp game universal` builds each of them as the cell it is, joins them when one of them is another
  file than at the last join (or the executable is missing), and then runs the cell's own steps on the result, as
  after any link: its command steps (`dsymutil` on the universal executable) and its steps after the build.
  `--check` checks the parts and joins nothing. The tool is Apple's `lipo` on a Mac, LLVM's `llvm-lipo` elsewhere.
  kpp's lines: `kpp: built .../universal/game (universal, universal: arm64 + x64 joined by lipo)`, and `... is up to
  date` when nothing changed (which needs the compile server: without it every build links its parts again). Test:
  tests/targets/universal, built by ci.yml's macos_host job with both toolchains.
- **A precompiled header.** `sdl.precompiledHeader("SDL_internal.h")`: the header, the file the library's include
  directories give, is compiled once per language its sources are in (C, C++), and every source whose first
  directive is `#include` of it as written (comments and blank lines before it allowed) uses it: clang-cl's `/Yc` and
  `/Yu` in MSVC's dialect, `-include-pch` in GNU's (windows-gnu, Linux, FreeBSD). A source that includes something
  else first, defines a macro first, or has a file of that name beside it (which its `#include "..."` would find
  first) compiles as it is. The precompiled headers are built first in the libraries' pool, a source that uses one
  waits for it, and a header rebuilt (one of the files it read changed) recompiles every source that uses it. The
  objects are the same as without it, but for the COFF header's time stamp. Tests: tests/project.ps1's pch section;
  tests/targets/clibrary's numbers library uses one on every platform (targets.ps1, windowsgnu.ps1, CI's Linux host).
- **A prefix header.** `openssl.prefixHeader("openssl_prefix.h")`, for a library whose files include the same headers,
  each in an order of its own, and no common one first: a header of the project's own, in one of the library's include
  directories, that includes the headers most files read. It is compiled once per language and put before every
  source (`-include-pch`; clang-cl's `/FI` and `/Yu`), whose own `#include`s of those headers then have nothing left to
  read. Unlike a precompiled header it is a change of what is compiled: a source sees every name of the prefix header, and
  its headers in the prefix header's order. A source whose first directive is not an `#include` compiles without it (a
  macro defined for the headers that follow comes too late for one already read), and so does what
  `openssl.withoutPrefixHeader("libraries/openssl/crypto/bio")` names, a file or a directory. A library has a precompiled
  header or a prefix header, not both. It is built, waited for and rebuilt as a precompiled header is. Tests:
  tests/project.ps1's pch section, tests/targets/clibrary's prefixed library.

### Adding a library

**Writing the line adds the library.** `project.use("json")` (or `game.use(...)` for one target)
is the whole act. On the next build kpp does the following:
1. It evaluates build.kpp for every configuration and collects the `use` calls.
2. It finds each library:
   - first in `libraries/<name>` (and the other directories of "Where `use("json")` looks");
   - then the release build.lock pins, or minimal version selection chooses, in kpp's cache;
   - then in the registry, downloading it (a registry over HTTPS) and unpacking it into the cache.
3. It picks the versions (minimal version selection) and checks the libraries' top-level names
   for clashes.
4. It records each library's exact version and hash in `build.lock`, and prints
   `kpp: build.lock: added json 1.4.2#0 (sha256-tree:3f9c...)` ("build.lock and the copies" below).

So no command has to edit a program to add a library. Not built yet: `kpp add json` and an editor's button, which
insert `project.use("json");` after the project's last `use` call (kpp parses kpp code, so it knows where that is).

- **Versions.**
  - `use("json")` takes the newest release the first time, and build.lock pins it from then on.
  - `use("json", "1.4")` states a minimum.
  - `kpp update [json]` moves the lock forward.
  - A build never changes a pinned version on its own.
- **Other sources:** `use("lua", local("../lua"))` gives the library's directory. Not built yet: a git source,
  `use("glm", git(URL, COMMIT))`.
- **Which project gets it.** The build.kpp you write it in. A library's own `use` calls come with
  it. One version of each library per program (the global scope).
- **Copies** ("build.lock and the copies" below). A library's name resolves to
  `libraries/<name>` before the registry, so a project's copy changes no `use` line.
  - `kpp vendor json` copies the locked release there and records in build.lock which release it
    came from. The project changes its copy freely: kpp does not compare it
    with the release when it builds. `kpp diff json` shows the changes, and `kpp update json` carries
    them over to a newer release.
  - Deleting the directory, and its copy in build.lock, goes back to the registry's version.
- **Safety.**
  - Downloading on a build runs nothing: a library's build.kpp is interpreted and declares no
    steps, and its code runs only when the program does.
  - A typo (`use("jsno")`) fails as an unknown name, or downloads the wrong library, which the
    printed line and the lock's diff show in review.
  - `kpp --locked`, for continuous integration, refuses any change to build.lock.
- **Offline.** A build whose releases are in kpp's cache asks no registry anything. A library missing
  from the cache when the registry cannot be reached is an error that names both.

### build.lock and the copies

A project may change a library it uses whenever it needs to, with no fork of the library's repository: it keeps
copies of releases that it owns, and kpp keeps track of where each came from. Tested by tests/project.ps1, sections
registry, copies and update (run on Linux by ci.yml's linux_host job too).

**build.lock**, committed beside build.kpp, has one line per registry library: its name, version and
revision, tree hash, the registry it came from and, when the project keeps one, its copy. kpp writes
it: two lines of comment, then the lines sorted by name, their columns aligned, LF line ends (a CR
before a line's end is read as none, since Git for Windows may check the file out with CRLF):

```
minizip  1.2.0#1  sha256-tree:8a01...  file:///D:/store/
zlib     1.3.2#1  sha256-tree:3f9c...  https://kpp.net/registry/      libraries/zlib
```

A store in a directory is a `file://` URL, each byte of its path that is not a letter, a digit or one
of `- . _ ~ / :` written `%XX`. A library the project owns (its own, in `libraries/`) has no line.

**Which release** (library-registry.md, "Versions, resolution and the lockfile"): the lowest release at
or after the highest minimum that any `use()` of the library gives, build.lock's release counting as
one (minimal version selection), and of that version its last revision. A `use()` with no minimum of a
library build.lock has no line for counts as the newest release, so `use("json")` takes the newest the
first time and build.lock pins it from then on. A yanked or removed release is never chosen;
build.lock's yanked release is still built, and kpp says that it is yanked and why. A release's own
`use()` lines count too: when one needs a later release of a library chosen before it, the resolution
starts again with that minimum, and kpp says nothing of a release it unpacked on the way.

**Where the files come from:**
- A library with a copy is built from `libraries/NAME` as it is, the project's changes included: kpp
  does not compare it with the release. `libraries/NAME` comes first for every library, so a copy
  changes no `use()` line. A directory there that build.lock records no copy for is the project's own
  library, and a line build.lock had for the name goes.
- Otherwise the release comes from kpp's read-only cache of releases, shared by every project of the
  user: `KPP_LIBRARY_CACHE`, else `%LOCALAPPDATA%\kpp\libraries` on Windows,
  `~/Library/Caches/kpp/libraries` on macOS, `$XDG_CACHE_HOME/kpp/libraries` or
  `~/.cache/kpp/libraries` elsewhere. A release is the directory `NAME-VERSION-HASH8` there (the tree
  hash's first 8 digits), and `NAME-VERSION-HASH8.tree` beside it holds the whole tree hash. kpp checks
  a release when it unpacks it (the archive's SHA-256 against the index's `archive_sha256`, the
  unpacked files' tree hash against the release's), writes its files read-only and moves the
  directory into place whole; a build then checks that the directory is there and that its `.tree` is
  the release's, not each file.
- A release missing from the cache comes from the registry `--registry` names, else the one build.lock
  names: a registry over HTTPS (below), or a store in a directory, laid out as kpp.net's
  ([kppnet/registry/layout.md](../kppnet/registry/layout.md); `kpp publish --store` writes one). Its
  archives may be stored or deflated (kpp has RFC 1951's inflate; tree_hash.py packs deflated). A
  release in neither the cache nor the registry is an error naming both. kpp does not check a release's
  signature when it reads it: the registry checks it when the release is published, and build.lock pins
  the tree hash.

**A registry over HTTPS** (`--registry https://kpp.net/registry/`, src/Project/Https.cpp) is a store that
a web server serves, as kpp.net's Apache serves its store. kpp downloads with curl, which Windows 10 and
later, macOS and Linux distributions have (FreeBSD: `pkg install curl`): https:// only, no redirect
followed, the system's certificates and `HTTPS_PROXY`. `CURL_CA_BUNDLE` names other certificates, which
kpp gives curl as `--cacert` (Windows' curl ignores the variable) and whose revocation Windows' curl
checks only where they name a list it can reach (`--ssl-revoke-best-effort`), as a private CA often names
none. A build that needs a release missing from the cache downloads the registry's `index/config.json`
and the library's `index/NAME.json`, once a run, into the cache's `registries/HOST_PATH-HASH8/` (HASH8:
the first 8 digits of the URL's SHA-256), then the release's archive, which kpp checks and unpacks as
above and then deletes. A build whose releases are all in the cache downloads nothing; kpp update reads
the indexes again. A refusal names the URL and what curl or the server said: `.../index/config.json: HTTP
404 (it is no registry: it has no index/config.json)`, `HTTP 301` (kpp follows no redirect), `curl 60:
SSL certificate problem: ...`. Tested by tests/project.ps1, section https, against a local server
(tests/registry_https.py), and end to end by kovarex/kpp-net's registry/e2e/run.sh against kpp.net's
service under Apache.

**When it changes:** a command that builds (`kpp`, `--test`, `--run`, `kpp options`, the project files,
`kpp publish`) writes build.lock when its releases change, and says each change: `kpp: build.lock:
added zlib 1.3.2#1 (sha256-tree:3f9c...)`, `moved zlib from 1.3.1#0 to 1.3.2#1 (...)`, `removed zlib
1.3.2#1 (no longer taken from the registry)`, `zlib 1.3.2#1 is taken from the registry again: its copy
libraries/zlib is gone`. It deletes build.lock when no registry library is left. With `--locked`, for
buildbot and CI, a change is an error that lists it, and nothing is written. The language server reads
build.lock and never writes it. A library's own build.lock pins the libraries of its tests and is no
part of its releases.

| Command | What it does |
|---|---|
| `kpp vendor [NAMES]` | copies locked releases into `libraries/NAME` and records the copies in build.lock; with no names, every library build.lock takes from the registry ("The copies' commands" below) |
| `kpp diff NAME` | the copy's changes against the release it came from, as a patch, to review them or send them to the library's maintainers (below) |
| `kpp update [NAMES]` | moves each library to its newest release within its major that this kpp can build (minimumKpp), skipping yanked ones. A copy's changes are carried over by a three-way merge with the old release as the base; a conflict is marked in the file as git marks one, and the command ends with exit code 1; `--overwrite` drops the changes. It prints every change: version, revision, licence and options (not built yet: exported names, with `kpp --exports`). `--check` only reports, with exit code 1 when something is newer (below) |
| `kpp publish` | in a library's directory: builds and tests it, packs the release, signs it with the maintainer's SSH key and sends it to a registry over HTTPS (`--registry URL`) or writes it into a store in a directory (`--store DIR`) ("Publishing a library" above) |
| `kpp owner`, `kpp yank` | not built yet: add, remove and list a library's maintainers; yank a release with a reason; signed as `kpp publish` is |
| `--registry URL\|DIR` | registry libraries from the registry at the https:// URL, or from the store in the directory DIR: a release missing from kpp's cache is downloaded from it, or unpacked from it |
| `--locked` | for buildbot and CI: any change to build.lock is an error |

`kpp diff` and `kpp update` ignore a CR before LF, since Git for Windows may check a copy out with
CRLF; a release's tree hash is of its files as stored. A project that keeps a copy of every library it
uses builds from a fresh clone without kpp.net, and moves them with `kpp update`: one pull request,
build.lock and the copies' diff, its own changes carried over.

**The copies' commands** (src/Project/Copies.cpp, TextDiff.cpp):
- `kpp vendor [NAMES] [--registry URL|DIR]` first brings build.lock up to date as a build does (the same
  releases, the same messages), then copies each release named, or with no names each one build.lock
  takes from the registry, from kpp's cache (from the registry into it when it is not there, its files
  checked against the tree hash) into `libraries/NAME`: the release's files as they are, writable,
  written beside it and moved there whole. build.lock records each copy as it is made: `kpp: copied zlib
  1.3.2#1 into libraries/zlib (41 files), and build.lock records the copy`. A copy kept already is said and
  left; a name build.lock has no line for is an error (the project's own `libraries/NAME`, or no registry
  library), and so is a `libraries/NAME` in the way that is not an empty directory.
- `kpp diff NAME [--registry URL|DIR]` writes the copy's changes against build.lock's release of it as a
  unified diff with git's headers (`diff --git a/src/zlib.kpp b/src/zlib.kpp`, `new file mode 100644`,
  `deleted file mode 100644`, three lines of context), its paths the library's own, so that `git apply`
  (or `patch -p1`) in the library's repository makes the changes; `kpp diff zlib > zlib.patch` is the
  patch alone, byte for byte (its notes go to stderr). A line differs only in its text: a CR before LF is
  no change; an added line takes the release file's line end (CRLF when each of its lines ends so, else
  LF), a new file's LF. A binary file (a NUL in its first 8000 bytes) is git's `Binary files ... differ`.
  What a copy holds that is no part of the library is not compared, in the copy or the release: a name
  that starts with a dot (.git), and at its top build/, libraries/, build.kpp.user and build.lock. The
  release comes from kpp's cache, or from the registry build.lock names (or `--registry`'s).
  A copy that is the release: `kpp: libraries/zlib is zlib 1.3.2#1 as released`, and no output. The
  lines are compared by Myers' difference (the fewest lines changed), in linear space; past 4096 steps of
  edits in one part it splits at the furthest point reached, as GNU diff does.
- `kpp update [NAMES] [--check] [--overwrite] [--registry URL|DIR]` first brings build.lock up to date as a
  build does. When the build's libraries do not resolve (say a `use()` that needs a later release than a
  copy is, which is what kpp update is for), it says so and moves build.lock's releases as they are. Each
  library named, or with no names each one build.lock has, moves to its newest release within its major
  version (the first number) that this kpp can build (minimumKpp), never a yanked or removed one: `kpp:
  build.lock: moved zlib from 1.3.1#0 to 1.3.2#1 (sha256-tree:3f9c...)`. A later major version is said and
  not taken: `kpp: zlib 2.0.0 is out, a new major version: use("zlib", "2.0.0") in build.kpp moves to it`.
  Each move prints what the new release changes for the project: its licence (`its licence is MIT OR
  Apache-2.0, not MIT`) and its options (`the option loud is new (bool, default false)`, `is ..., not
  ...`, `is gone`); its exported names once `kpp --exports` is built. `--check` writes nothing, build.lock
  included: it lists each release newer than build.lock's (`kpp: zlib 1.3.2#1 is out, and build.lock has
  1.3.1#0`) and ends with exit code 1 when there is one.
  - Nothing is written until every release is fetched (kpp's cache, or the store), described and each
    copy merged. A new release whose `use()` needs a later release of a library than the project's copy
    of it will be is refused, and nothing changes: `shout 1.1.0#0 uses greet 1.2 or later, and the
    project's copy libraries/greet is greet 1.1.0#0: kpp update shout greet moves both`. Then each
    library's copy is written and its build.lock line moved, one library at a time, so that build.lock
    names the release each copy is; last, the resolution of a build moves a library taken from the
    registry as it is when a new release needs a later one.
  - A copy is merged file by file, with the release it came from as the base: a file only one side
    changed takes that side's (a file the project added stays, one the release adds comes), and a file
    both changed is merged line by line as git merges, in git's diff3 style. Changes that overlap or
    touch (on lines next to each other) are a conflict, marked in the file: `<<<<<<< libraries/zlib`, the
    copy's lines, `||||||| zlib 1.3.1#0` and the old release's, `=======` and the new release's, `>>>>>>>
    zlib 1.3.2#1`. The copy's lines keep their line ends, and the releases' lines take the copy file's
    (CRLF when each of its lines ends so), so a copy that Git for Windows checked out stays CRLF; a CR
    before LF is no change. A file the project removed and the new release changed is a conflict, the new
    release's written; one the new release removes and the project changed is a conflict, the project's
    kept; so is a binary file both changed. Each conflict is listed (`kpp: libraries/zlib/src/inflate.kpp:
    1 conflict, marked in the file as git marks one`), build.lock is moved, and the command ends with exit
    code 1: resolve the files, then build. A merge with no conflict: `kpp: libraries/zlib is zlib 1.3.2#1
    now, with the project's changes to 3 files`.
  - `--overwrite` makes each copy the new release, the project's changes dropped, the files it added
    included (`the project's changes to 3 files dropped (--overwrite)`); `kpp diff` of it then says it is as
    released.

### licenses.txt

A program built from a library carries the notices its licence asks for. So each build that succeeds writes
`build/CONFIGURATION/licenses.txt`, beside the configuration's programs, from the kpp libraries that the
configuration's programs use (src/Project/Licenses.cpp; tests/project.ps1, section licenses):
- **Each library whose licence asks for its notices**, sorted by name, under a heading of its name, version and SPDX
  `license` (`curl 8.10.1#1 (curl)`): the text of each licence file in its directory, the files at its top whose
  names start with LICENSE, LICENCE, COPYING or NOTICE (in any letter case) and those of a LICENSES directory there
  (REUSE's), each under its path. A library without a licence file says so, and so does one whose build.kpp declares
  no `license`: its licence is unknown, so it is listed.
- **Those that ask nothing of a program built from them** are named at the end, without their texts: an SPDX
  expression of Zlib, libpng-2.0, Libpng, BSL-1.0 (it exempts machine-executable object code), Unlicense, CC0-1.0,
  0BSD, MIT-0 and Apache-2.0 WITH LLVM-exception (kpp's own, whose exception waives sections 4(a), 4(b) and 4(d) for
  compiled code), where an OR asks nothing when one of its sides asks nothing and an AND when both do (`MIT OR
  Unlicense`, `Zlib AND Apache-2.0 WITH LLVM-exception`). Every other licence, and an expression kpp does not read,
  asks for the notices.
- The standard library and kpp's own libraries are Apache-2.0 WITH LLVM-exception, so a program that uses neither
  a registry library nor a library of its own has nothing to carry: with no kpp library the file is not written,
  and one an earlier build wrote is deleted. A build that changes nothing leaves the file as it is. The C and C++
  libraries a project builds (`cLibrary`) declare no licence, so their notices stay the project's to ship.

### The layout

```
game/
  build.kpp          optional
  build.lock         written by kpp when there are libraries; committed
  build.kpp.user     your own settings (maxConfigurationsInMemory), written by kpp; never committed
  src/               the project's code
  tests/             more source roots, as build.kpp names them
  libraries/         libraries kept in this repository: your own, and copies of releases; committed
    native/
      build.kpp      a library: project.library(...) instead of executable
      src/
  build/             outputs, never committed: build/<configuration>/<target>.exe
```

- **A registry library without a copy is not in the tree.** It sits in a read-only shared cache
  (`%LOCALAPPDATA%\kpp\libraries\<name>-<version>-<hash8>\`), pinned in build.lock, so it is 1:1
  with what the registry serves. Keeping a copy in `libraries/` instead is the project's choice,
  library by library.
- **One-file programs** stay one command: `kpp --run hello.kpp` needs no directory, and means the
  same in a project's directory.

### Targets and configurations

**The rule.** A project is a matrix: its targets (executables) are one axis and its named
configurations the other. One cell, a target in a configuration, is what is built.

```kpp
void build(Project& project)
{
  project.config("space_age", true);                    // every cell
  Configuration& release = project.configuration("release");
  release.config("packaged_build", true);
  Configuration& fast = project.configuration("fastdebug", "debug"); // based on debug
  fast.optimize = true;                                  // asserts in, optimized
  Executable& game = project.executable("game", {"src"});
  Executable& tests = project.executable("game-test", {"src", "tests"});
  tests.config("unit_tests", true);                      // this target, every configuration
}

// Optional: once per cell, after build().
void configure(Cell& cell)
{
  if (cell.configuration.name == "steam-release" && cell.target.name == "game")
    cell.config("steam", true);
}
```

- **build() runs once** and declares the whole matrix as data. Project has no `configuration`
  member: what differs by configuration is in the configuration, or in configure().
- **Named configurations.** `debug` and `release` are built in. `project.configuration(NAME)` returns
  one (made if new, with no base: not optimized, no debug info, `config::debug` true as kpp's
  default), `project.configuration(NAME, BASE)` makes one based on another: the base's
  settings come first, then its own, resolved after build() (a change to debug later in build()
  reaches fastdebug too). A configuration holds:
  - `config(NAME, VALUE)`: a `config::` constant (bool, integer or string);
  - `optimize`: clang -O2 and ThinLTO and a whole link (kpp `--optimize`), or -O0 and an
    incremental link;
  - `debugInfo`: line tables and a PDB (Linux and FreeBSD: DWARF; an optimized build's in NAME.debug beside the
    executable, which keeps a .gnu_debuglink to it);
  - `clangFlag(F)` (kpp `--clang-flags`) and `argument(OPTION)` (any kpp option);
  - `sanitize(NAME)`: a sanitizer, `address`, `thread`, `undefined` or `overflow` (kpp `--sanitize`, "Sanitizers"
    above);
  - `cFlag(F)`: one more flag for its C libraries' compiles, after kpp's own (clang-cl's, or clang's
    for windows-gnu). A configuration with C flags builds its C libraries in a directory of those
    flags' own, `build\clib\flags-HASH`, which configurations with the same flags share: building it
    leaves the others' objects as they are. With `-flto` its C libraries join a full LTO, at one
    partition ("Whole-program optimization" below).

  The built-in two:

  | | debug | release |
  |---|---|---|
  | `config::debug`, so `assert` | true: asserts in | false: `assert` compiles to nothing, `release_assert` stays |
  | `optimize` | false: `-O0`, incremental link | true: `-O2` + ThinLTO, lld, a whole link |
  | `debugInfo` | true | true: line tables in a file beside the executable, the PDB (Linux, FreeBSD: NAME.debug), which it names without its directory; its code unchanged |
  | kpp trivial-function inlining | on | on |
  | its C libraries | unoptimized: `/Od` (`-O0` for clang's GNU driver) after kpp's `/O2`, in `build\clib\flags-HASH`: a debug build is debug throughout | `/O2`, in `build\clib` |

  A third is built in (design.md 28): **coverage**, debug's settings with kpp `--coverage` and `--coverage-file
  PROJECT\kpp-coverage.json`, in `build\coverage`: its run (the tests' runner, or a program at its exit) writes what
  ran into the project's directory, where Visual Studio's and VS Code's extensions find it. A generated solution has
  it beside Debug and Release, so Ctrl+F5 on a test target in Coverage shows its coverage in the editor. A project's
  own configuration named coverage replaces it, as one named debug or release does.
- **config constants** are set for the project (`project.config`), for a configuration, for a
  target (`tests.config`) and for a cell (configure()); each later one overrides: project,
  configuration, target, cell. The command line's `kpp --config NAME=VALUE` overrides them all.
  They reach the program as kpp's `--config NAME=VALUE`, so the program reads `config::NAME`.
- **configure(Cell& cell)** is optional. The interpreter runs it once per cell after build(), on a copy of the cell's
  target and configuration: `cell.target` and `cell.configuration` are readable and changeable for that cell only
  (`cell.target.linkFile(...)`, `cell.target.linkAfterBuild(...)`, `cell.configuration.clangFlag(...)`), and
  `cell.config(NAME, VALUE)` sets a constant for the cell. It still cannot act. `cell.platform` is the platform the
  cell is built for (`Platform::Windows`, `Linux`, `FreeBSD`, `Mac`): the last `--target` of the project's, the
  configuration's and the target's arguments, the command line's over them all (`kpp --target linux`, which kpp gives
  build.kpp in build\kpp\settings.kpp, so the description is computed again when it changes), Windows without one. A
  step only one platform needs is chosen by it: `if (cell.platform == Platform::Windows)
  cell.target.linkAfterBuild(...)`. describe.txt keeps it (`platform linux`), and kpp checks it against the platform
  it builds the cell for: a `--target` that configure(cell) adds itself comes too late for `cell.platform`, and that
  build stops before it starts, never a Linux build that runs Windows' steps. `cell.unavailable(REASON)` says the cell
  does not exist: `kpp TARGET CONFIGURATION` is the error `TARGET has no CONFIGURATION configuration: REASON` (exit
  code 2) instead of a build, a build of every target leaves it out with the notice `kpp: TARGET (CONFIGURATION) left
  out: REASON`, and the target's Visual Studio project has no such configuration (a test target in a final
  configuration whose code leaves the tests out). describe.txt keeps it (`unavailable REASON`). A build.kpp without
  one gets projectlib's, a template that does nothing (a function is chosen over a template). It runs for every cell,
  not lazily for the ones built: the description is computed once and kept (above), the Visual Studio files and the
  language server need every cell, and a cell costs little.
- **The command line.** `kpp TARGET CONFIGURATION`, in either order: `kpp game-test release`.
  A name is a configuration's or a target's, never both (a description naming both is an error).
  No target: every target; no configuration: debug. Several names build every cell they make;
  `--debug` and `--release` still mean `debug` and `release`. `kpp --test [names]` runs the tests
  of those targets and libraries in those configurations. A name that is also an existing file or
  directory is still a plain build of those sources, so a target is best not named like a
  directory (`tests`).
- **Outputs** go to `build/<configuration>/<target>.exe` (`build/<configuration>/<target>` for Linux and
  FreeBSD, whose programs have no extension), with kpp's object cache beside it. A cell's
  kpp arguments differ from every other cell's (its configuration's options and constants, its
  output), so each has its own compile server and its own cache: switching from debug to
  fastdebug and back rebuilds nothing. (The servers of as many configurations as build.kpp.user's
  maxConfigurationsInMemory stay, 2 by default: above.)
- **Visual Studio** gets one project per target and one solution configuration per named
  configuration: the dropdown chooses the configuration, the startup project the target, and
  Build builds that cell (`kpp TARGET CONFIGURATION --msvc-diagnostics`). A configuration's
  Visual Studio name is its own with a capital first letter (Debug, Fastdebug). The language server
  checks the code as the chosen cell compiles it (projectCheckArguments takes the configuration by
  either name, and the target).

### The whole build

A program's build is its C libraries and kpp's work at once, then the link:
- Every library the program links has its changed files (and resources) compiled in **one pool** on all cores, no
  library waiting for another, while kpp builds the program (its front end, code generation and modules need no
  library). Each library is archived once its files are. On Windows the compiles run below kpp's threads until kpp is
  done, then at the normal priority (a job object's priority class, raised for the ones still running);
  KPP_CLIB_PRIORITY=normal keeps them at the normal priority throughout.
- On Linux, a build that compiles more C and C++ files than it starts at once loads clang one time and copies the loaded
  process for each file (`host::LoadedProgram`), as loading clang takes as long as compiling a small file. A small library,
  which clang compiles into the import cache, is preloaded into it (`LD_PRELOAD`) and stops it before its `main`; each copy
  runs `main` with one file's arguments, and the objects are the same. The first files, and all of them with a clang that
  cannot be loaded so (one linked statically, a script), are compiled by a process of their own; `KPP_LOADED_CLANG=0`
  does that for every file, and with `KPP_LOADED_CLANG=1` the first files wait until clang is loaded. `KPP_STEP_TIMES=1`
  prints how many files the copies compiled.
- kpp leaves the link to the project build (`--defer-link`): it writes the link command to `EXE.link.command`, and
  `EXE.link.pending` when its objects are new. The project build links once both are done, also when only a C
  library changed since the program's last link (in a build of another program too, or in one that failed). A compile
  server's build after an edit that changes no object, a comment or a type that nothing uses yet, does not link: the
  executable is as the last link left it (tests/project_links.py).
- kpp's line gives the toolchain the build took, the whole build's time and its split, `kpp: built ...\game.exe
  (debug, msvc toolchain, total 21.2 s: C libraries 18.8 s alongside kpp 18.3 s, link 2.4 s)`, and a command that
  builds several programs ends with `kpp: built 2 programs, total N s`.

### kpp's own steps in an edit build

An edit build is kpp's steps around the program's build and the link: build.kpp's description (kept in
`build\kpp\describe.txt`), each used library's, the C libraries' check, the steps after the build.
`KPP_STEP_TIMES=1` (an environment variable, so that the build keeps its compile server) prints where they went:
`kpp steps: 0.039 s before the build (build.kpp described at 0.001 s, its libraries at 0.039 s), kpp 0.056 s (the C
libraries' check alongside, 0.085 s), link 0.000 s, ...`.
- The C libraries' check (each object against its source and the headers its `.d` names) runs on a thread per
  library alongside kpp, and only the link waits for it.
- The used libraries' config declarations (design.md, "config:: defaults in source") are kept in
  `build\kpp\uses\LIBRARY\config-LIBRARY.txt` with each file's time and size, so an edit build reads only the files
  that changed.

### kpp fix

`kpp fix [--target T] [--configuration C] [--set NAME=VALUE] [--no-server]` in a project's folder, or below it, makes
the fixes the program's diagnostics state. It checks the program as `kpp query check` does (through the cell's
compile server, or in its own process with `--no-server`), and for every error and warning whose message ends with
``write `NEW`, not `OLD` `` or ``remove `OLD` `` ([editors.md](editors.md), "Quick fixes") it replaces or removes OLD in
the file: a bare static member becomes `This::count`, a function argument's braces get their type, `this->` becomes
`this.`. A fix is made only when it is exact: OLD is the source's text where the diagnostic points, or occurs once on
that line as a whole word. Each file is written once per check, its fixes from the last to the first; then the program
is checked again, since a fix can uncover the next one, until a check has no fix left. Only the project's own files
are written, never a library's outside its folder or the standard library's.

It prints what it fixed and then the last check: what is left to fix by hand. A message that one file has on several
lines is printed once, with the count and the lines:

```
fixed 13 places in 2 files:
src/Lamp.kpp: lamps is a static member: write `This::lamps`, not `lamps` (design.md 23c): 4 places, lines 6, 7, 7, 8
src/main.kpp:17:41: the braces of a function argument name their type: write `Color{1, 2, 3}`, not `{1, 2, 3}` (design.md "Explicit by default")
src/main.kpp:25:28: glow is a member function: write `this.glow`, not `glow` (design.md 23c)
checked debug in shop (branch master): 1 error
src/main.kpp:38:102: error: 'missing' is not declared
```

The exit code is 0 when no error is left, 1 when some are, 2 for a command line it does not take.

### kpp measure

`kpp measure [--rounds N] [--compare DIR] [--check]` in a project times its builds on this machine, as a user
runs them, and prints a table to paste: one command, no script. build.kpp says what it edits and compares:

```kpp
Measure& m = project.measure("game", "debug"); // the cell; "": the first executable, debug
m.edit("Edit of one function", "src/Animation.kpp", "text there once", "its replacement");
m.compare("Edit of one function", "cmake --build build-cpp", "src/Animation.hpp");
m.compare("clean", "...");          // the clean build's other build
m.compare("whole game", "...");     // an executable's whole build's
```

- **Rows**, in each round (3 unless `--rounds`), one after another:
  - per `edit`: the file's text replaced, `kpp TARGET CONFIGURATION` (through the compile server, the
    program built before the round, untimed), the file put back, built again (the row ", undone");
  - the clean build: `kpp --stop-server`, `build\CONFIGURATION` deleted, the C and C++ libraries
    (`build\clib`, `build\clib-linux` for Linux, ...: the platform's) and the import cache kept, then the build,
    which starts the server again;
  - per executable, its whole build: the server stopped, `build\CONFIGURATION` and its platform's C and C++
    libraries deleted, `kpp EXECUTABLE CONFIGURATION`.
  Each time is the build command's wall time from start to exit, the link and the after-build step
  included, and every build must write its executable anew (else the measurement stops).
- **`--compare DIR`**: after each row, its `compare` command (by the edit's row, `clean`, or `whole EXECUTABLE`), run
  by cmd in DIR (on Windows only, for now), after its file there, if any, is touched (its time set: what includes it
  is built again, its contents unchanged); a second column.
- **Printed**: kpp's version and commit, the machine (processor, cores, threads, memory), the
  project's commit, the files it edits and how, how busy the machine was in the second before each
  round, each build's time as it goes, and at the end the table: each row's average over the rounds,
  one decimal ("average of N rounds" in its heading: an average, no range), the
  --compare column the same; each round's own time is in the lines above it.
  Each build's own output goes to `build\measure.txt`.
- **Safe for the checkout**: it starts only when each file it edits holds its text exactly once and
  has no changes of its own (`git status`: it needs git); it puts the files back after each build, at
  the end, on an error, and on Ctrl+C or Ctrl+Break (the console's handler). It never edits the
  compared checkout, only sets the time of the files `compare` names. A text a file does not hold
  exactly once is named with its edit's row and how many times the file holds it (0: the source
  changed under build.kpp).
- **`--check`**: only those checks (every edit's text once in its file, no changes of its own, the
  --compare files there), then stops: nothing built or edited. Run it after a change to the sources
  build.kpp's edits name.
- Checked by tests\project.ps1 (a `kpp new` project measured in two rounds: its rows, each the
  average of its rounds' times, the file as committed after; a changed file refused, nothing built;
  `--check`, and an edit whose text the file does not hold, named by its row).

## Project files for an IDE

These build, run and debug. IntelliSense (errors as you type, hover, go to definition, completion) comes from the
language server, `kpp --lsp`: [editors.md](editors.md) has it for VS Code, Visual Studio and other editors.

**kpp generates them**, so no project file is written by hand: in a project, `kpp --generate-visual-studio-files` or
`kpp --generate-vs-code-files` ("The commands" above); for a build of sources,

```
kpp --generate-visual-studio-files --generate-vs-code-files <build options> --exe OUT.exe SOURCES...
```

Such a build goes through the compile server (`--server`); with `--no-server` among the options it starts none, and
`--server-idle MINUTES` is passed on to it.

- **Visual Studio:** `build\visual-studio\<name>.sln`, `.vcxproj` and `.vcxproj.filters`. Every source file is
  listed, in folders by source root and directory, the standard library as *Standard Library*, each used kpp library
  as *Libraries\NAME* (its roots' names below that when it has several), and build.kpp with its `solutionFile()`s in
  the solution folder *Solution Items* (a folder in it per directory). Each configuration's Build, Rebuild and Clean:
  a project's `kpp NAME CONFIGURATION --msvc-diagnostics`, the same with `--rebuild`, and with `--clean`; a build of
  sources (no build.kpp) has Clean stop its compile server (`kpp --stop-server` with the build's arguments) and delete
  the files `--clean` deletes, and Rebuild do that, then build.
- **VS Code:** `.vscode\tasks.json`, `launch.json` and `settings.json`. A `.vscode` file kpp did not write is never
  overwritten. Its debugger is the C/C++ extension's `cppvsdbg` on Windows (the PDB) and CodeLLDB's `lldb`
  (`vadimcn.vscode-lldb`, with an lldb of its own) on Linux, FreeBSD and macOS (the DWARF). A build task starts kpp itself (`"command"`: kpp's path, `"args"`, `"options": { "cwd" }`; the kpp on PATH as PATH
  names it when that is a link to the running kpp, as an unpacked release's versioned folder linked into ~/.local/bin, so
  that the files follow the link to a newer kpp), no cmd
  between, so a kpp under a path with blanks (an installed one, in Program Files) works. Each target in each
  configuration is a launch configuration whose build task builds that one; F5 builds and starts the one the status bar
  shows, and a click there picks another.

Both have debug (`--debug-info`, incremental link) and release (`--release`), each with its executable in
`build\<configuration>\`. They build through the compile server with `--msvc-diagnostics`. Sources are passed as
absolute paths, so errors carry absolute paths: the IDE opens a relative path against the project file's directory,
which is not the build's. A build of sources gives the generator what build.kpp's targets give a project's:
- `--debug-command`, `--debug-arguments`, `--debug-directory`: what the debugger starts, with `{exe}` and
  `{configuration}` in them too;
- `--before-build` and `--after-build`: commands around the build, with `{exe}` and `{configuration}` in them; the VS
  Code task's command is then a `.cmd` file in `.vscode`, which the task hands to cmd as a path alone.

The code is `compiler/src/generate.cpp`; `tests/generate.ps1` (in run_tests.cmd) does the following:
1. Generates both for tests/run/hello.kpp.
2. Builds debug and release with MSBuild and runs each program.
3. Checks Debug's Clean and Rebuild command lines, then runs MSBuild's Clean (no `hello.*` left in build\debug,
   Release's program kept) and Rebuild (the program built again).
4. Checks that an error reaches MSBuild as `<absolute path>(line): error :`.

tests/project.ps1's matrix section checks a project's three command lines in every configuration, that `kpp main
--rebuild` compiles every module (a build after a build compiled none), and that `kpp main --clean` leaves no
`main.*` in build\debug and the other cells' executables in place, and that `kpp main --check` succeeds without
writing the executable. Usage: [tools/vs/README.md](../tools/vs/README.md).

**Why a Makefile `.vcxproj`.** It is Visual Studio's own "external build" project.
- Ctrl+Shift+B runs kpp through its server.
- F5 builds, then starts the program under the debugger.
- The Debug/Release dropdown maps to the configurations.
- `.kpp` files are in Solution Explorer, and no C++ IntelliSense runs on them.

**Visual Studio's Error List.** MSBuild reads errors from a tool's output only in the MSVC form,
`file(line[,col]): error|warning [code]: text`: kpp's `path:line: error:` would give only `MSB3073 exited with code
1`. Hence `--msvc-diagnostics`. Every diagnostic's place comes from one formatter, `sourceLocation` (source.hpp),
which gives `path:line`, or `path(line)` with the option. Every diagnostic carries its label: the code generator's
gaps ("does not support ... yet") print as `error:` too. run_tests.cmd checks both forms on tests/diagnostics: a
parse, a checker, a codegen and a static_assert diagnostic. kpp's messages have no column, so the Error List shows
lines only.

**Debugging.** F5 starts the executable under Visual Studio's debugger. The Debug configuration builds with
`--debug-info` ([debugging.md](debugging.md)).

**Colouring** and IntelliSense in Visual Studio come from kpp's extension, kpp-visualstudio.vsix (editors.md,
"Visual Studio 2022").

## Installing

A release is unpacked or installed anywhere, and `kpp` run in a project's root builds the project or writes its
project files for an editor ("Project files for an IDE" above).
- **The Windows release** is `kpp-<version>-setup.exe`, the installer, and `kpp-<version>.zip`, the same files to
  unpack anywhere: `kpp.exe`, `LICENSE.txt`, `stdlib\`, `projectlib\`, `libraries\`, `docs\`, `sysroots\freebsd-x86_64`, the
  bundled toolchain (below), the TextMate grammar, kpp-vscode.vsix, kpp-visualstudio.vsix, kpp-file.ico and a README,
  and `LICENSE-fadec.txt`, the licence of TPDE's x86-64 encoder, when kpp.exe has TPDE in it (CI's has).
  kpp finds `stdlib\`, `projectlib\`, `bin\` and `sysroots\` next to itself. An installation needs nothing else: no
  Visual Studio, Build Tools or Windows SDK (design.md 17). `--toolchain msvc` takes an installed Visual Studio's
  clang on request ("The toolchain" below).
- **The Linux releases** are `kpp-<version>-linux-x86_64.tar.gz` and `kpp-<version>-linux-arm64.tar.gz`
  (`tools/release/package-linux.sh`, which packages for the processor it runs on): `kpp`, `LICENSE.txt`, `stdlib/`,
  `projectlib/`, `libraries/`, `docs/`, `README.txt` and Linux's ThreadSanitizer and AddressSanitizer runtimes for that
  processor ("Sanitizers" above). They bring no toolchain: the system's clang 19 and lld build and link (KPP_CLANG,
  else the clang on PATH), but for the x86-64 release's debug builds, which kpp compiles itself: its kpp has LLVM's
  back end and TPDE in it (compile-speed.md, "The back end"), and the package `LICENSE-fadec.txt`, the licence of
  TPDE's x86-64 encoder. They need glibc 2.39 or later. The smoke test unpacks the tarball outside the repository
  and runs there `kpp new` and `kpp --run`, a project using json, a `--sanitize thread` program reporting its data
  race, and `kpp --version`, which must name the package's stdlib and libraries.
- **The macOS release** is `kpp-<version>-macos-arm64.tar.xz`, for Apple Silicon: `kpp`, `LICENSE.txt`, `stdlib/`,
  `projectlib/`, `libraries/`, `docs/`, `README.txt`, `NOTICE-toolchain.txt` and the bundled toolchain, LLVM 19.1.7's own
  build for macOS arm64, unchanged: `bin/` (clang-19 and the link clang, lld and its links ld64.lld and ld.lld, which
  clang's Darwin and GNU drivers run, llvm-ar and the link llvm-ranlib) and `lib/clang/19/` (clang's headers, and the
  two runtimes kpp's programs link: compiler-rt's builtins, libclang_rt.osx.a, and AddressSanitizer's dylib). kpp
  takes `bin/clang` beside itself before the clang on PATH, which on a Mac is Apple's: its LLVM is not 19, whose IR
  kpp writes, so kpp refuses it. A Mac then needs nothing else but Apple's SDK, which kpp asks xcrun for: the Command
  Line Tools (`xcode-select --install`) or Xcode. Homebrew's llvm@19 and lld@19 are not needed.
  - **Where it comes from:** `tools/sysroot/llvm-macos-toolchain.sh` streams LLVM's LLVM-19.1.7-macOS-ARM64.tar.xz
    (the archive tools/sysroot/llvm-macos.ps1 pins, by the SHA-256 LLVM attests) through its SHA-256 and tar, writes
    only these files (each checked against its pinned SHA-256, clang's headers by one SHA-256 of their sorted list)
    and keeps them in build/llvm-macos. `tools/release/package-macos.sh` packages a kpp built on a Mac with them as a
    .tar.xz (xz by bsdtar: a Mac has no xz command), named by kpp's own version ("Versions" below), and checks the
    tarball (below). CI's macos_host makes it on every run, and publish uploads it.
  - **The oldest macOS:** kpp itself runs on macOS 13.3 and later (compiler/CMakeLists.txt's
    CMAKE_OSX_DEPLOYMENT_TARGET; without one Apple's clang builds for its SDK's version; 13.3 is the oldest whose
    libc++ has the floating-point std::to_chars kpp uses). LLVM's binaries are built for macOS 14.0 (their
    LC_BUILD_VERSION), so the release needs macOS 14 or later, and its README says so.
  - **Not signed or notarized yet:** a copy a browser downloads is quarantined, and macOS runs none of its programs
    until they are allowed: `xattr -dr com.apple.quarantine kpp-<version>-macos-arm64` once (README.txt). A download
    by curl (or `gh release download`) is not quarantined. Signing and notarization need an Apple Developer ID (a
    Developer ID Application certificate and an App Store Connect API key, as the repository's secrets).
  - **Apple Silicon only:** an Intel release would bundle LLVM's macOS x86-64 build the same way.
  - **Its check**, `tools/release/check-release-macos.sh INSTALL VERSION [COMMIT]`, uses an unpacked release as a Mac
    user does, with PATH cut to the system's (/usr/bin:/bin:/usr/sbin:/sbin: Apple's xcrun, lipo and otool, no
    Homebrew) and no KPP_CLANG or SDKROOT, so that nothing but the release's own toolchain can build. It checks that
    kpp and the toolchain's programs are for arm64 and the oldest macOS each runs on (13.3 and 14.0); `kpp
    --version`'s version and commit, the bundled toolchain (`bundled: builds macos by default`), the stdlib and the
    libraries beside kpp; a single file built (its toolchain line `(bundled, macos: links with lld)`) and run; `kpp
    new hello`, then `kpp hello debug --run` and the same in release through the compile server, each program
    linking only the system's libraries (otool -L: /usr/lib, /System/Library); a project using json; `--sanitize
    address` reporting a heap overflow, its runtime copied beside the program from the release; and `--toolchain
    xcode`, Xcode's clang and Apple's linker for what is not kpp code. Its last line says ALL PASSED, or FAILED with
    the checks that failed (exit 1). package-macos.sh runs it on the tarball it made, unpacked outside the
    repository, and the nightly release check on the published one.
- **FreeBSD as installed:** the Windows release brings FreeBSD 14.3's headers and static libraries in
  `sysroots\freebsd-x86_64`, so `kpp --target freebsd` builds and links with no `--sysroot`. kpp takes
  `sysroots\NAME` beside itself for `--target freebsd`, `linux` and `linux-arm64` (`freebsd-x86_64`, `linux-x86_64`,
  `linux-arm64`; tools\sysroot\freebsd.ps1 also puts it there in a build of kpp); a link with neither that nor
  `--sysroot` is an error naming the path, and `kpp --version` names it.
  kpp for Linux comes without it: there `sh tools/sysroot/freebsd.sh [OUT]` makes the same sysroot from the same
  base.txz (its links kept as links and its debug sections kept, which the system's lld reads), for `--sysroot OUT`.
  package.ps1 copies a cut of freebsd.ps1's sysroot: the headers, the start files and every static library, no
  shared libraries (kpp links FreeBSD programs statically), with FreeBSD's COPYRIGHT, LLVM's licence for libc++,
  libcxxrt and compiler-rt, and a NOTICE naming OpenSSL 3.0.16 (Apache-2.0). The installer has it as a component,
  chosen by default; a later install without it removes it.
- **Linux for glibc 2.31:** on a Linux host a program for that host's processor links against the host's own system
  unless a sysroot sits beside kpp, so it needs the host's glibc or a newer one. One for older systems links against
  Debian 11's sysroot, glibc 2.31 (design.md, Q6), which no release brings: `tools\sysroot\linux.ps1 [-Arch arm64]`
  makes it on Windows, `sh tools/sysroot/linux.sh [--arch x86_64|arm64] [--packages FILE] [OUT]` on Linux (the same
  pinned packages, each checked by its size and SHA-256, with links kept as links), for `--sysroot OUT` or as
  `sysroots/linux-<arch>` beside kpp. A build for the other processor needs one too: an x86-64 host has no arm64
  system to link against.
- **The official libraries as installed:** a release brings `libraries\` (json, sha256, base64, html, markdown, url,
  bcrypt, net, mariadb, http, httpclient: each one's tracked files, its tests and third-party licence texts
  included), and `use("NAME")` finds them there when the project has no copy of its own ("Where `use("json")` looks"
  above). They are the release's versions: a project that needs another keeps its own copy. package.ps1's zip test
  unpacks the zip outside the repository and builds and runs a project using httpclient and mariadb with it; the
  nightly release check does the same with the installer's installation.
- **Over a kpp in use:** the installer stops the compile servers its kpp.exe started, renames the old kpp.exe aside
  (kpp.exe.TIME.old: Windows renames a running executable but does not replace it), copies the new files, and only
  then stops the language servers that ran the old one, which the editors start again from the new kpp.exe (Visual
  Studio's extension starts a stopped server again at once, so one stopped before the copy would hold kpp.exe
  again). The renamed file goes then, or at the next install or the uninstall when a build still ran it. Windows'
  Restart Manager is off (CloseApplications=no), since it would stop the language servers before the copy.
  tools\release\install-test.ps1, in CI's package job, installs the setup twice with an editor's stand-in restarting
  `kpp --lsp` and a compile server running, and checks that files planted between the installs in `stdlib\` and
  `bin\` are gone.
- **Over an older kpp:** the installer deletes each folder the release has (`stdlib\`, `projectlib\`, `libraries\`,
  `docs\`, `bin\`, `include\`, `lib\`, ...) and `sysroots\freebsd-x86_64` before it copies the files, so a file the
  new release no longer has does not stay behind. The files at the top of the folder and other folders stay.
- **`kpp --version`** prints the version and commit kpp was built from ("Versions" below), the compiler's path, the
  toolchain a build takes without `--toolchain` and whether Visual Studio's is here, the back end, the sysroots, the
  standard library, the official libraries beside kpp and the allocator ("The allocator" above). `kpp --help` lists
  the options. Both work only alone; in a project's directory they print and build nothing.
- **`kpp docs`** prints kpp's documentation, which every release has beside the compiler (`docs\`: these pages, as
  the release's kpp is; a build of kpp reads the repository's): `kpp docs` lists the pages, each with its title;
  `kpp docs PAGE` prints one (`kpp docs build`, `kpp docs stdlib/vector`); `kpp docs PAGE WORDS...` prints the
  sections of it whose headings have every word, whatever its case: a heading's to the next heading of its level, or
  a paragraph or list item that begins in bold (`kpp docs build compile server`). No such page, or no such section,
  is an error that lists the pages or the page's headings. The packages' smoke tests run it; tests\project.ps1
  (outside) runs it on the repository's.
- **An unknown option:** an option that is not kpp's (`--run`, `--test`, `--set`, `--no-server`...) is an error with
  a hint at `kpp --help`, and so is one missing its value. It is never passed on or ignored. A project's command line
  passes kpp's options on to each cell's build with their values (the table `compileOptions` in main.cpp, which kpp's
  own parsing must match).
- **The bundled toolchain in the Windows release** is llvm-mingw's x86-64 part at its own relative paths, its
  ld.lld.exe LLVM's own ("The bundled toolchain's lld" below), so clang finds the rest from its `bin\`: `bin\`
  (clang.exe, clang-19.exe, ld.lld.exe, llvm-ar.exe, llvm-rc.exe, llvm-dlltool.exe, llvm-objcopy.exe, llvm-profdata.exe, libLLVM-19.dll,
  libclang-cpp.dll, libc++.dll, libunwind.dll and the two .cfg files; and ld.lld.exe again as ld64.lld.exe, the name
  clang's Darwin driver runs for `-fuse-ld=lld`, from which lld takes its Mach-O driver), `include\`,
  `lib\clang\19\include\`, `lib\clang\19\lib\windows\libclang_rt.builtins-x86_64.a` and
  `libclang_rt.profile-x86_64.a` ("Profile guided optimization" above),
  `lib\clang\19\lib\darwin\libclang_rt.asan_osx_dynamic.dylib` (macOS arm64's AddressSanitizer, LLVM's own, not
  llvm-mingw's), `lib\clang\19\lib\windows\libkpp_tsan-x86_64.a` and `kpp_tsan-x86_64.lib` (Windows'
  ThreadSanitizer, kpp's own build, with `LICENSE-compiler-rt.txt`), `lib\clang\19\lib\x86_64-unknown-linux-gnu\` (Linux's ThreadSanitizer and AddressSanitizer
  runtimes, "Sanitizers" above), `x86_64-w64-mingw32\lib\` and `x86_64-w64-mingw32\share\mingw32\` (MinGW-w64's
  COPYING files). Also included: `LICENSE-llvm-mingw.txt` (the archive's LICENSE.TXT) and `NOTICE-toolchain.txt`,
  which gives each part's licence. The i686, armv7 and aarch64 trees, python, lldb, clangd and clang-tidy are left
  out.
- **`tools\release\package.cmd`** packages a built kpp into `build\release\`, named by kpp's own version ("Versions"
  below; `-Version` is an error). It runs package.ps1 with `-ExecutionPolicy Bypass`, because Windows' default policy
  forbids running scripts; `tools\sysroot\llvm-mingw.cmd` does the same for its script. It takes the toolchain from
  `tools\sysroot\llvm-mingw.ps1` (pinned, SHA-256 checked, unpacked once into build\llvm-mingw). Windows' ThreadSanitizer
  runtimes need Python: msvc's is the one in compiler\build, which build.cmd makes only when it finds Python (without it
  the build warns and packaging stops), and windows-gnu's is built here, with the `python` on the PATH. Its smoke test runs
  `kpp new` and `kpp --no-server --run` with the packaged kpp outside the repository, as on a machine without Visual
  Studio: PATH cut to System32 and the Windows directory, with no INCLUDE, LIB, LIBPATH or KPP_CLANG. It checks three
  things:
  - the link response file has `--target=x86_64-w64-windows-gnu` and `-fuse-ld=lld` (a project build is `--quiet`,
    so it has no toolchain line, and only the bundled toolchain builds windows-gnu);
  - the output;
  - that the program imports only Windows' own DLLs (llvm-objdump from the unpacked llvm-mingw, not shipped).

  Then, with the same environment, the spec's sanitize_thread_data_race_is_reported, built with `--sanitize thread`, must
  report its data race with the function and line and exit with 66, `--target freebsd` builds an ELF FreeBSD program with
  the package's sysroot, and `--target macos` links the spec's macos_stdlib_compiles_to_mach_o_objects into a Mach-O
  arm64 executable with the bundled toolchain's ld64.lld, against the repository's stand-in SDK (a user brings a real
  one), and with `--sanitize address` macos_sanitize_address_takes_its_runtime_along, which must load the package's ASan
  runtime by its @rpath name and find it copied beside itself.

  It then writes the zip, and the installer when Inno Setup 6 is installed (`-IsccPath` names an ISCC elsewhere).
  kpp-vscode.vsix needs Node.js (npm). Without npm, a package made by hand leaves it out, with one line saying so: its
  README says so too, and its installer does not offer it. In CI (`CI=true`) a missing npm is an error.
  kpp-visualstudio.vsix (tools/vs/vsix, its build.cmd) needs the .NET 8 SDK and Visual Studio's MSBuild, and is left
  out likewise without them (an error in CI). It is built from a copy at the repository's paths under `build\vsix`
  whose manifest carries kpp's version (the source keeps its own). Every step's failure stops the script, and its last
  line gives each step's time. `-NoSmokeTest` leaves the smoke test out when iterating by hand; in CI it is an error.
- **`tools/release/kpp.iss`** is the installer. It installs into Program Files\kpp and adds that directory to the
  system PATH (the uninstaller removes it). It checks for nothing else installed. It holds ld.lld.exe once and copies
  it to ld64.lld.exe as it installs. When VS Code is found (`code.cmd`
  on the PATH, else `%LOCALAPPDATA%\Programs\Microsoft VS Code\bin`, else Program Files'), it offers to install
  kpp-vscode.vsix into it; when vswhere finds Visual Studio 2022 17.14 or later, it offers kpp-visualstudio.vsix,
  installed by that Visual Studio's VSIXInstaller (`/quiet`, as the user who started the installer). Each editor's
  extension is named for it, since Windows opens every .vsix in Visual Studio's installer, which refuses a VS Code
  extension. It also asks, as a checkbox, to give .kpp files kpp's icon in File Explorer: `.kpp` becomes a
  `kpp.source` file whose icon is `kpp-file.ico` (tools/vs/vsix/make-icons.ps1), with no program to open it; the
  uninstaller removes both. Visual Studio's Solution Explorer has the icon from kpp-visualstudio.vsix
  ([editors.md](editors.md), "The .kpp file icon").
- **`.github/workflows/release.yml`** is started by hand (Actions > release > Run workflow): it builds kpp on a
  windows-2022 runner, packages it, and publishes the zip, the installer and both editors' extensions as the
  prerelease `build-<run number>`, named by kpp's version. kpp's numbered releases come from ci.yml ("Continuous
  integration" below).

### The toolchain (design.md 17)

A release carries its own back end (design.md 17): it builds and runs a program on a Windows with no Visual Studio,
Build Tools or Windows SDK.
- **The bundled toolchain** is llvm-mingw 20250114 (github.com/mstorsjo/llvm-mingw, the UCRT variant for x86-64):
  clang and lld of LLVM 19.1.7 with MinGW-w64's headers and import libraries, which link the UCRT's ucrtbase.dll that
  every Windows 10 and 11 has. Its `bin\` is next to kpp.exe in an installation. `tools\sysroot\llvm-mingw.ps1`
  downloads the pinned release once (SHA-256 checked) into build\llvm-mingw, for the tests and the package;
  `tools/sysroot/llvm-mingw.sh` the same release's Linux build into build/llvm-mingw-linux, with which kpp on Linux
  builds windows-gnu programs (KPP_CLANG=ROOT/bin/clang; design.md, "Stage 5, kpp on a Linux host"). Licences: LLVM's
  Apache-2.0 WITH LLVM-exception, MinGW-w64's headers and libraries public domain or ZPL (the DirectX headers from
  Wine LGPL-2.1+), llvm-mingw's own scripts ISC.
- **The bundled toolchain's lld** is LLVM's own, not llvm-mingw's: llvm-mingw.ps1 puts the `bin\ld.lld.exe` of LLVM
  19.1.7's Windows release (the clang+llvm archive compiler\llvm.ps1 pins, its SHA-256 and the file's checked; the
  archive deleted once the file is out) in place of llvm-mingw's, so the tests and the package link with it. LLVM's
  Windows release allocates with rpmalloc; llvm-mingw's build of LLVM, which cannot have it (rpmalloc replaces the
  static MSVC C runtime's malloc), allocates from the Windows heap, on which a ThinLTO link's threads wait. One file
  is every lld: ld.lld (the GNU and MinGW drivers), lld-link, and ld64.lld under that name.
- **Windows' GNU dialect** (`--target windows-gnu`, the bundled toolchain's own): the same ABI, data layout and SEH
  exceptions as MSVC's, MinGW-w64's headers in the C import (their `__attribute__`, `__extension__` and
  `__restrict__` taken as MSVC's are), lld's GNU driver (`--gc-sections`, `-municode` for a wmain). A program imports
  only Windows' own DLLs (ucrtbase, the api-ms-win-crt set, kernel32...). `config::mingw` is true for it
  (CWindows.kpp's fpclassify returns MinGW-w64's FP_ codes). Two pieces kpp makes once into the import cache with the
  toolchain's tools: an import library of ucrtbase.dll's functions MinGW-w64's leave out (`__uncaught_exceptions`,
  strtold), and math.h's long double functions on doubles: kpp's long double is a double, as MSVC's, and
  libmingwex's are x87's 80 bits.
- **Which toolchain a build uses:** `--toolchain bundled` or `--toolchain msvc` (Visual Studio's clang and its MSVC
  dialect, `--target windows`), and an error when that one is not there, never the other in its place. Visual
  Studio's clang is that of the newest Visual Studio with its "C++ Clang Compiler for Windows" component (vswhere), a
  prerelease one (Preview, Insiders) only when no other has it; the error names every Visual Studio here and what to
  install. A list in the order preferred, `--toolchain msvc,bundled`, takes the first of them this machine has (every
  name checked first; an error when none is): a build.kpp that prefers Visual Studio's builds where only the bundled
  one is. kpp warns of such a build, why the first one is not taken (`warning: game (debug): --toolchain
  msvc,bundled takes bundled: --toolchain msvc needs Visual Studio's "C++ Clang Compiler for Windows" ...`), in
  Visual Studio's Error List too: a build of the other dialect, whose C imports and libraries differ, is never a
  silent one. `kpp --version` says whether Visual Studio's is here where the default is another (`toolchain msvc:
  ...`). Without it: KPP_CLANG, else the installation's `bin\` when it has one, else Visual Studio's. The bundled
  toolchain with `--target windows` (it has no MSVC headers) and Visual Studio's clang with `--target windows-gnu` are
  errors. kpp's build line names the one taken (`(debug, bundled toolchain, total ...)`). For Linux and FreeBSD it
  names that toolchain's clang, which links with ld.lld and the target's sysroot, whole in debug too (`(debug,
  freebsd: Visual Studio's clang and ld.lld, total ...)`; on a Linux host, whose own clang `msvc` is there, `linux: the
  system's clang and ld.lld`). The build's report says more (`toolchain: ... (bundled,
  windows-gnu: links with lld)`). A compile server takes `bin\` next to its client's kpp.exe. A project's C libraries
  compile with clang's own flags under the bundled toolchain, with clang-cl's (`clang --driver-mode=cl`) under Visual
  Studio's.
- **On a Mac, `--toolchain xcode`** (design.md, "Xcode's tools for what is not kpp code"): Xcode's clang (`xcrun
  --find clang`) preprocesses the C import's headers, compiles the C libraries and links, so the linker is Apple's;
  kpp's own modules are compiled as without it (KPP_CLANG, an installation's clang). It is for a macOS target on a
  Mac: an error on another host or for another target, and `--lto full` and `--via-cpp` are errors with it. A
  release build's ThinLTO is finished by Apple's linker. kpp's lines name it: `toolchain:
  /opt/homebrew/opt/llvm@19/bin/clang (KPP_CLANG, macos: links with Apple's linker through
  /Applications/Xcode.app/.../usr/bin/clang)` and `kpp: built app (debug, mac: Xcode's clang and Apple's linker,
  total ...)`. Without the option a Mac build links with lld. It is given on the command line (`kpp debug
  --toolchain xcode`) or among build.kpp's arguments, as any toolchain is.
- **The link:** the bundled toolchain links with lld, debug builds too. On Windows `--incremental-link` (link.exe
  `/INCREMENTAL`, the debug edit loop's link) is Visual Studio's: with the bundled toolchain it is an error, and a
  project's debug build leaves it out. A program that links C++ libraries built by Visual Studio prefers `--toolchain
  msvc,bundled`: Visual Studio's, with `--incremental-link`, where it is here, else the bundled one, with which it
  links those libraries too and imports only Windows' DLLs.
- **A symbol kept in the link** whatever the toolchain: `--keep-symbol NAME` links in what defines NAME although
  nothing names it, a C library's object that registers itself at startup (kpp-native's crash report,
  `kpp_crash_report_install`): link.exe's and lld-link's `/INCLUDE:NAME`, the GNU driver's `-u NAME`. A build.kpp
  gives it as an argument, never as a linker flag of one toolchain.
- **Checked:** tests\toolchain.ps1 (an installation made of llvm-mingw and this kpp: its default, `--toolchain msvc`,
  a list with and without Visual Studio (KPP_VSWHERE), the errors, a project's debug link, `--keep-symbol` with both
  toolchains, and that its programs import Windows' DLLs alone), tests\windowsgnu.ps1 (the end-to-end programs in the
  GNU dialect), and `run_spec.py --target windows-gnu` (KPP_CLANG naming llvm-mingw's clang), which CI runs on every
  push ("Continuous integration" below).

## Versions

kpp's version is MAJOR.MINOR.PATCH (design.md 18).
- **MAJOR.MINOR** is the file `VERSION` at the root. It changes only by kovarex's decision.
- **PATCH** counts the commits since VERSION last changed: `git rev-list --count --first-parent <base>..HEAD`, where
  the base is `git log -1 --first-parent --format=%H -- VERSION`. The commit that changes VERSION is X.Y.0, and every
  later commit adds 1 with nothing edited.
- **Master is a straight line of commits:** a pull request lands as its commits rebased onto master, or squashed into
  one, and master is fast-forwarded to them: never as a merge commit, and never as a merge of master into the branch
  that master then moves to, which would make the branch's first-parent history master's and could make the number go
  back. So every commit on master adds 1 to the number. GitHub holds master to it: the repository's ruleset "linear
  master" refuses a push to master that holds a merge commit, a force-push and master's deletion, and no one may
  bypass it.
- **The build:** `compiler/version.cmake` runs at every build of kpp (CMake's target `kpp_version`). It rewrites
  `compiler\build\generated\version.hpp` only when something changed, so only version.cpp is compiled again.
  - "+dirty" marks a build in which a tracked file differs from HEAD, or VERSION is not committed yet.
  - Outside a git checkout (a source zip, or no git) the version is "unknown".
  - A shallow clone that lacks VERSION's last change is an error: `git fetch --unshallow`, or `fetch-depth: 0` in CI.
- **`kpp --version`** prints `kpp 0.2.5, commit <hash>`, then the compiler, the toolchain and the standard library
  ("Installing" above).
- **The objects** of a `--debug-info` build name their compiler `kpp 0.2.5` (CodeView's S_COMPILE3, DWARF's
  DW_AT_producer): the version without the commit and "+dirty", so one version's objects are the same. LF_BUILDINFO
  stays empty.
- **A release** is named by it, always. `tools\release\package.cmd` reads it from the kpp it packages (`kpp
  --version`), and it names the files, the README, the installer and the editors' extensions. Nothing takes a version
  by hand: `-Version` is an error, and kpp.iss without one is an error. A local package of uncommitted changes is
  `X.Y.Z+dirty`. CI's release is v<version>, and a "+dirty" or unknown version fails its Version step.
- **A version names one commit:** CI publishes nothing when the tag `v<version>` names another commit already, and
  never moves a release's tag ("Continuous integration" below).

## Continuous integration

`.github/workflows/ci.yml` runs kpp's tests on every push to master, on every pull request, nightly at 03:17 UTC
(outside 06:00 to 09:00 Pacific) and when started by hand (Actions > ci > Run workflow). Every run runs every job,
but a push to master of a commit that a pull request's run already tested (below, **tested**). The
Windows jobs run on windows-2022 runners, or on the runner the repository variable `KPP_CI_RUNNER` names. What only
a developer's machine runs is `programs\factorio\convert.cmd` and the rest of programs/factorio, which need the
game's source.
- **tested:** first, on a Linux runner: on a push to master, the green ci run of a pull request into master of the
  same commit, found through the forge's API. Master moves to a pull request's commits only by a fast-forward, so
  that run tested this tree. If there is one, the run only builds, packages and publishes (build, package,
  linux_build, linux_host, linux_arm64, macos_host, publish), every other job is skipped, and the release's notes and
  the run's summary link the run that tested it. Any other run, a push without such a run, and a failed look-up run
  every job.
- **build:** kpp, once, with `compiler\build.cmd` through ccache (below) and with LLVM's libraries for the back end
  inside kpp, so with TPDE in it too (compile-speed.md, "The back end"), handed to the other Windows jobs as the
  artifact `kpp` (compiler\build\kpp.exe and, beside it, ThreadSanitizer's runtime for msvc; kept 3 days).
- **run_tests:** two jobs, `compiler\tests\run_tests.cmd --full --part 1` and `--part 2`: part 2 is determinism,
  concurrency, generate, project and format ours, part 1 everything else. Each ends with its own line, as
  `run_tests: ALL PASSED (part 2/2: checks 4/4)`; without `--part` it runs both, as by hand. run_tests runs its checks
  side by side, each a process of its own (tests\run_tests.ps1 lists them; `--jobs N` at once, by default a third of
  the logical processors, 4 to 12), and prints each one's output when it ends. `--full` is all of it. Without it,
  run_tests is the quick run of the gate (below): the checks marked Full (concurrency, incremental, windows-gnu, profile
  guided windows-gnu) are left out, the Linux targets are not run under WSL, and the determinism check compares fewer thread counts.
- **Before a push (by hand):** `compiler\tests\gate.cmd`, run_tests' quick run and the spec side by side, ending
  `gate: ALL PASSED (...)` and exit 0. Beside them it builds the `*_release.kpp` snippets for Linux and runs them
  under WSL (skipped with a notice when WSL does not answer). What it leaves out runs here on every push. It needs a kpp
  with LLVM in it, as CI's: `powershell -ExecutionPolicy Bypass -File compiler\llvm.ps1` downloads the pinned release and
  prints its directory; with `KPP_LLVM_DIR` set to it, `compiler\build.cmd` keeps it for that build\. SDL3's headers for
  two interop snippets it downloads itself (tools\sysroot\sdl.ps1) where the game's are not there. It ends with a
  `gate: note:` line for each way the machine still differs from CI's.
- **spec:** `compiler\tests\spec.cmd --no-doc --shard I/N` in debug and `--via-cpp` (2 shards each), `--release`,
  `--debug-info` and windows-gnu (`--target windows-gnu --release`, what an installation's `kpp --release` builds; 4
  shards each), and tpde (the debug build with `KPP_BACKEND=tpde` and `--debug-info`, TPDE's functions and their CodeView beside
  LLVM's in each module's object, [compile-speed.md](compile-speed.md), "The back end"; 2 shards; the snippets
  compiler/tests/spec/tpde-windows-known-failures.txt lists are known): 18 jobs. A shard is every Nth snippet of the sorted list (run_spec.py), so each gets a share of every
  area; each ends with its own `spec: ALL PASSED (...; shard I/N)` line and exit code, and the run is green only when
  all of them are. The `--debug-info` shards read each module the back end inside kpp compiles with kpp's reader of
  its IR and with LLVM's parser, and fail where the two differ (`KPP_IR_READER=check`,
  [compile-speed.md](compile-speed.md), "kpp's reader of its IR"). The first debug shard also checks
  docs/spec-status.md, which is the snippets' headers as a table, and the examples of readme.md,
  docs/differences-from-cpp.md and docs/primer.md against the suite's: a pull request that adds a snippet, renames one
  or edits a header and does not commit the file as `python compiler\tests\spec\run_spec.py --doc` writes it (nothing
  is built) fails there, with the rows that differ and that command. A snippet's program has its build directory's tmp
  as TEMP, on the runner's D:, which is ReFS on some windows-2022 runners. ReFS has no POSIX deletes: a file or
  directory deleted while a handle to it is open keeps its name until the handle closes, and its directory cannot be
  removed until then ("The directory is not empty"). So a snippet closes its streams and ends its iterators before it
  removes what they hold.
- **tsan_runtime:** `compiler/tsan/test.py --starts 10`, the tests of ThreadSanitizer's runtime for Windows ("Sanitizers"
  above), a job for each toolchain's runtime: what its reports say, the functions it wraps, `TSAN_OPTIONS`, and the
  spec's sanitize_thread snippets in debug and `--release`, 10 runs of each. The windows-gnu job also runs those snippets
  as the spec does in debug (`compiler\tests\spec.cmd --no-doc --filter sanitize_thread --target windows-gnu`), as the
  spec's jobs build windows-gnu with `--release` alone, and tests/sanitize_thread_builds.py and tests/profile_guided.py
  with its runtime. The gate leaves all of it out, but for the two scripts with msvc's.
- **differential:** compiler/tests/differential/run.py, in debug and `--release`, 2 shards each: the comparison
  programs and random program generators, each built by kpp and as C++ by clang++ (MSVC's target, and llvm-mingw's
  where the two C++ builds may differ), their outputs compared. A difference not in pending.txt fails, and so does a
  pending one that matches (compiler/tests/differential/README.md). The gate leaves them out.
- **freebsd_build, freebsd_run:** the spec built and linked for FreeBSD 14.3 on Windows (run_spec.py `--target
  freebsd`, against tools\sysroot\freebsd.ps1's sysroot), then run in a FreeBSD 14.3 VM (vmactions/freebsd-vm) on a
  Linux runner, in 2 parts at once (`--shard 1/2` and `2/2`), each part's bundle run by a freebsd_run of its own.
  compiler\tests\spec\freebsd-known-failures.txt lists the known failures: either job fails on a new one, and on a
  known one that works (its line must go). A part holds the list's lines of its own snippets against them, and the
  first part also fails on a line that names no snippet. Both write their counts in the run's summary.
- **macos_build:** every snippet built for macos and macos-x64 on Windows, a job each, against the stand-in SDK beside
  the spec: its modules compiled to Mach-O objects, and linked by ld64.lld where a snippet brings a stub SDK of its
  own. A snippet that imports C headers is skipped (the stand-in has none); compiler\tests\spec\macos-known-failures.txt
  lists those known not to build. It fails on a new failure and on a known one that builds.
- **libraries_freebsd_build, libraries_freebsd_run:** `libraries\target-tests.ps1 -Target freebsd` builds every
  library's tests for FreeBSD 14.3 (`kpp --target freebsd --no-run --test` in each project; a project that does not
  build fails the job unless `libraries\target-known-failures.txt` lists it, and a listed one that builds fails it
  too); the bundle (each test program, `run.sh`) then runs in a FreeBSD 14.3 VM from the checkout, httpclient's TLS
  test included: `libraries/httpclient/tests/with-tls-servers.sh` runs `run.sh` with two HTTPS servers of its own in
  the VM (OpenSSL's `s_server`, certificates made on the spot; `HTTPCLIENT_TEST_TLS`), and a run in which that test
  was skipped fails. No site outside the VM decides the job. Its last line, `libraries freebsd: ALL PASSED (...)`,
  goes to the run's summary. The same scripts run the Linux build in WSL by hand (`-Target linux`, then `sh run.sh
  CHECKOUT` there).
- **linux_build, linux_spec, linux_host:** kpp on a Linux host (ubuntu-24.04, 4 CPUs). linux_build builds kpp with
  clang 19 and Ubuntu's LLVM 19 (llvm-19-dev's static libraries), so with LLVM's back end and TPDE in it, builds hello
  world with TPDE (its report counts no function LLVM compiled) and with `KPP_BACKEND=llvm`, and hands kpp on as the
  artifact `kpp-linux-compiler`; after it, at once, linux_spec runs the spec in debug (2 shards, TPDE's) and in
  `--release` (4 shards), and linux_host its smoke tests (hello world, the compile server, an
  interrupted build, build.kpp.user's limit, a project's lowest kpp, the registry's commands, a port's conversion,
  the language server, code queries, a project with C libraries, windows-gnu, FreeBSD, macOS and Linux arm64 from
  Linux, and a hello world for glibc 2.31, linked against Debian 11's sysroot, run and checked to need no newer glibc)
  and packages kpp's Linux x86-64 release ("Installing" above). Their tools are .github/actions/linux-tools.
- **linux_backends:** after linux_build, with its kpp, the spec with `--debug-info` (the DWARF kpp writes for TPDE's
  functions, which `llvm-dwarfdump --verify` reads in each snippet's objects and program) and `KPP_KIR=check` (TPDE's
  object of each module from kir compared with its object from LLVM's module, and with its object from kir's module of
  the module's pieces),
  and with `KPP_BACKEND=clang` (clang on each module's text, as a kpp built without LLVM compiles), each in 2 shards:
  four jobs at once.
- **linux_arm64, linux_arm64_spec:** kpp on a Linux arm64 host (ubuntu-24.04-arm). linux_arm64 builds kpp natively
  (clang 19, lld, Ninja) and hands it on as the artifact `kpp-linux-arm64-compiler`; it builds and runs hello world
  and the C library project, and a hello world for glibc 2.31, linked against Debian 11's arm64 sysroot
  (tools/sysroot/linux.sh), run and checked to need no newer glibc, and packages kpp's Linux arm64 release
  ("Installing" above). After it, linux_arm64_spec runs the spec natively in debug (1 shard) and in `--release` (2
  shards): run_spec.py takes an AArch64 host as linux-arm64. Their tools are .github/actions/linux-tools, with
  arm64's packages under a key of their own.
- **macos_host, macos_spec:** kpp on a Mac (macos-15, Apple Silicon), built with Apple's clang, its programs with
  Homebrew's llvm@19 and lld@19 (KPP_CLANG) against the Mac's own SDK. macos_host: hello world, the C library
  project, `--toolchain xcode`, Objective-C and frameworks, Apple's framework headers through the C import, a
  universal executable and a bundle's resources, iOS on a device and in the simulator, the compile server and the
  language server (design.md, "Targets and hosts"); its last step packages kpp's macOS release and checks it
  ("Installing" above), handed on as the artifact `kpp-macos` (kept 3 days). macos_spec, at the same time on a Mac of
  its own, builds kpp the same way and runs the spec natively.
- **package:** on master only, after build and beside the tests: the package (below), handed on as the artifact
  `package` (zip, installer, kpp-vscode.vsix, kpp-visualstudio.vsix), and the setup installed twice over a kpp in use
  ("Installing" above). It publishes nothing. A pull request packages nothing.
- **publish:** on master only, and only when the jobs it needs are green (run_tests' halves, every spec shard,
  tsan_runtime, differential, package, linux_spec, linux_backends, linux_host, linux_arm64, linux_arm64_spec,
  macos_host, macos_spec; on a push that **tested** found, only package, linux_host, linux_arm64 and macos_host, the others
  being skipped): the release and kpp.net (below). If one of them is red or cancelled it publishes nothing: no release,
  no tag, no upload, and Latest stays where it was. It does not wait for the FreeBSD jobs or macos_build, so a red one
  of those alone does not stop a release.
  It checks the artifacts it downloads against the SHA-256 their jobs wrote (`tools\release\check-files.ps1`),
  downloads them once more if they differ, and publishes nothing if they differ again.

**The release check** (`.github/workflows/release-check.yml`) tests what was published, not the checkout: daily at
04:17 UTC (an hour after the nightly run publishes), or by hand for any tag (Actions > release check > Run workflow),
on a clean windows-2022 runner.
- It renames Visual Studio's two directories and the Windows SDK's (`Windows Kits`) away first, so nothing can use
  them (kpp finds Visual Studio through vswhere, which is in one of them), and runs no vcvars.
- It downloads the Latest release's `kpp-<version>-setup.exe` and installs it silently (`/VERYSILENT
  /SUPPRESSMSGBOXES`). Program Files\kpp must hold kpp.exe and be on the system PATH.
- `tools/release/check-release.ps1` then uses it with PATH cut to the installation, System32 and the Windows
  directory; VSINSTALLDIR, INCLUDE, LIB, KPP_CLANG and the like set are a failure. It checks:
  - `kpp --version`: its first line is `kpp <version>, commit <the tag's commit>`, and its toolchain is the
    installation's `bin\clang.exe` (bundled);
  - `kpp new hello`, then `kpp hello debug --toolchain bundled --run` and the same in release; `kpp hello
    --verbose`'s toolchain line says `(bundled, windows-gnu: links with lld)`;
  - a project with a C library built from its source, whose define comes from a build.kpp setting: debug with the
    default, release with `--set PLUS=2`, each with `--toolchain bundled --run`;
  - that every program it built imports only Windows' own DLLs (read from the executable's import table: the UCRT,
    kernel32 and the like);
  - `kpp --target freebsd` with the release's sysroot, and a project using httpclient and mariadb from the
    installation's `libraries\`.
- **The macOS release** (the job check_macos), beside it on a clean macos-15 runner: the same release's
  `kpp-<version>-macos-arm64.tar.xz`, downloaded with `gh release download` (as curl would: not quarantined) and
  unpacked, then `tools/release/check-release-macos.sh` with the release's version and its tag's commit ("Installing"
  above: PATH cut to the system's, no Homebrew, no KPP_CLANG).
- A failure is a red run, with each check's line and the failures in the run's summary. It opens no issue and mails
  no one (GitHub mails a failed scheduled run to whoever last changed its cron line, if their notification settings
  say so).

More about the runs:
- **SDL3 headers:** the two interop snippets that import SDL3/SDL.h get upstream SDL 3.4.18's headers through
  `KPP_SDL_INCLUDE` (run_spec.py). The zip is SDL's release on github.com, with the SHA-256 in ci.yml
  (`SDL_SHA256`), or the step fails.
- **Pinned downloads:** the release files CI takes from github.com (SDL3's zip, ccache's) go through
  `.github/actions/pinned-download`: actions/cache keeps each under its SHA-256 (`pinned-<sha256>`), so a job
  downloads it only on a cache miss, four tries 15, 30 and 45 s apart, and saves it at once, before the job's later
  steps can fail. A cached copy is checked against the SHA-256 too.
- **Clang for the snippets' C sources:** clang comes from vswhere through `KPP_CLANG`, because the runner's Visual
  Studio is Enterprise. Node.js must be on the runner, for run_tests' LSP smoke test and the package's VS Code
  extension; the step fails without it.
- **Publishing:** every green run on master (push, nightly or by hand) installs Inno Setup (`choco install
  innosetup`, as release.yml does) and packages kpp with `tools/release/package.ps1`, including the package's own
  smoke test: the zip, the installer `kpp-<version>-setup.exe`, kpp-vscode.vsix and kpp-visualstudio.vsix, with the
  Linux and macOS tarballs their jobs made. The version is kpp's own ("Versions": VERSION and the commits since it
  changed; the checkout fetches the whole history for it). `tools/release/publish.ps1` then publishes the files to
  two places, each only when its credential is there:
  - **kpp.net** ([library-registry.md](library-registry.md), "Hosting on kpp.net"; the store's layout in
    [kppnet/registry/layout.md](../kppnet/registry/layout.md)):
    - The files go to `registry/kpp/releases/<version>/` over SSH. A file already there is kept, which is rsync
      `--ignore-existing`'s rule.
    - `registry/kpp/latest.json` is written last, as a temporary file renamed into place: `{"version", "commit",
      "zip", "sha256"}`, with `zip` relative to `registry/kpp/`.
    - It uses OpenSSH's ssh and scp, because Windows runners have no rsync. Every file is sent under a temporary name
      and renamed, so a reader never sees half of one.
  - **The forge's full release**, made through the forge's REST API with the job's token, titled "kpp <version>",
    with its six files and short notes: the run that built them, then one line per file. A push or hand-started run's
    tag is `v<version>`; the nightly run's is `nightly-<date>` (UTC, as `nightly-20261103`; it builds a commit a push
    run has released, so its version is that one's), titled "kpp <version> (nightly <date>)", one durable release
    per day (a second nightly run on the same day replaces it). On GitHub a release that exists is updated in place
    (its tag moved, the new files uploaded beside the old ones, then the old ones removed), so a failed step leaves
    the old release whole. GitHub refuses the job's token a tag on a commit whose `.github/workflows` differ from
    master's at that moment (403 "Resource not accessible by integration"): a run whose commit predates a workflow
    change pushed while it ran cannot publish, and says so; the next run publishes. A call that fails on GitHub's side
    is tried again, up to 4 times, 10, 30 and 60 s apart: a call that got no answer or a 5xx, and an upload after any
    failure but 401, 403 and 404, the release's half-made file of that name deleted first; a retried release creation
    first takes the release of its tag, which the lost answer may have made. run_tests' publish check runs it against
    a fake GitHub that fails a call of each kind once (`tools/release/publish-test.ps1`).
  - A version names one commit: before anything is published, a push or hand-started run whose tag `v<version>`
    names another commit already fails (the step "The version is this commit's alone"), and nothing is moved or
    replaced. The same commit's release is updated in place (a run started again), and the nightly tag, the day's
    release, is replaced by design.

  `tools/release/settle.ps1` then makes the release of the highest version GitHub's "Latest", which
  https://github.com/kovarex/kpp/releases/latest and the repository's sidebar show, and projects' CI downloads. It
  takes the version from the release's title ("kpp 0.2.5") and compares it as numbers, so 0.2.0 is above 0.1.148 and
  0.2.10 above 0.2.3; of a push and a nightly release of one version, the push one (`v<version>`) is Latest. It goes
  by version, not by which run finished last: push, nightly and hand-started runs have concurrency groups of their
  own, so an older commit's run can finish after a newer one's, and it then leaves the newer one Latest. It also
  deletes the push releases (`v<version>`) beyond the 50 highest versions, each with its tag, but never one
  `tools/release/keep.txt` names: the releases known projects' CI pins (a project that pins a release adds its tag
  there, or pins a nightly one). The nightly ones are never deleted. Releases by hand stay with release.yml. Its calls
  are tried again as the publish step's are (no answer or a 5xx: up to 4 times, 10, 30 and 60 s apart), and an old
  release GitHub's side still has not deleted then is left to the next run, said in a line, without failing this
  one, whose own release is published and Latest by then; any other failure (a 403) fails it. run_tests' settle
  check runs it against the fake GitHub (`tools/release/settle-test.ps1`).
- **kpp.net's credentials:** without them the step says "kpp.net: skipped". Nothing in the repository holds a
  secret.
  - the repository secret `KPP_NET_SSH_KEY`: an Ed25519 private key, its public half added to NFS's keychain for the
    site;
  - the repository variable `KPP_NET_SSH`: the SSH login, `<user>_<site>@ssh.<host>.nearlyfreespeech.net`;
  - the repository variable `KPP_NET_KNOWN_HOSTS`: the server's host key line, from `ssh-keyscan
    ssh.<host>.nearlyfreespeech.net`, checked against what NFS shows. ssh runs with `StrictHostKeyChecking=yes`, so a
    run never trusts a key it has not been given.

  Only the publish step sees the key, not the steps that build and run the pushed code. Each green master run
  uploads its files and latest.json, and runs only as often as the concurrency rule lets them, which stays under
  NFS's limit of one uploaded file per five minutes on average (288 a day).
- **Caches** (actions/cache, each keyed on what it holds):
  - **ccache** (4.10.2, downloaded by the build job and checked against its pinned SHA-256): the compiler's objects,
    keyed on the hash of compiler/src, CMakeLists.txt and the .cmake files, restored from the newest entry when they
    changed. A cached CMake build directory would not do: checkout gives every source a new time, so Ninja rebuilds
    everything. `compiler\build.cmd` takes a launcher from `KPP_CCACHE` when it configures build\. version.cpp is
    compiled again on every commit (its header names the commit).
  - **LLVM** (compiler\llvm.ps1's unpacked libraries and headers of the pinned clang+llvm release, for the back end
    inside kpp, and its clang.exe, which compiles TPDE's encoder templates), keyed on the release's SHA-256, which the
    build job reads from llvm.ps1, and `-clang`, what it unpacks.
  - **LLVM for the macOS release** (build/llvm-macos, macos_host's: the part of LLVM's macOS arm64 release that the
    release bundles), keyed on tools/sysroot/llvm-macos-toolchain.sh, which pins the archive and each file and checks
    them in the cache too.
  - **llvm-mingw** (build\llvm-mingw, for run_tests, the spec's windows-gnu shards, differential and the package),
    keyed on tools/sysroot/llvm-mingw.ps1, which pins the release and its SHA-256 and checks it, and LLVM's own
    ld.lld.exe in it.
  - **The sanitizers' runtimes** the packages carry (macOS arm64's AddressSanitizer, Linux's ThreadSanitizer and
    AddressSanitizer: tools\sysroot\llvm-macos.ps1, llvm-linux.ps1, and llvm-linux.sh in linux_host and
    linux_arm64) and **FreeBSD 14.3's sysroot** (tools\sysroot\freebsd.ps1), each keyed on its script, which pins
    what it takes.
  - **The SDL3 zip and headers**, keyed on `SDL_SHA256`.
  - **Debian 11's Linux sysroot** (compiler\build\sysroots\linux-x86_64, for targets.ps1), keyed on
    tools/sysroot/linux.ps1, which pins its packages' SHA-256, and the ones tools/sysroot/linux.sh makes in
    linux_host (x86-64's and arm64's) and linux_arm64 (arm64's), keyed on linux.sh.
  - **The Linux jobs' apt packages** (the .deb files of clang 19, lld, ninja and cmake): a hit installs them with
    dpkg, no Ubuntu mirror. Files that no longer install go to the mirror, and that run saves its own under a new key
    (the run's id; linux_build alone saves x86-64's, linux_arm64 arm64's, under a key of their own), the newest being
    restored.
- **Concurrency:** one run at a time per trigger and branch (a pull request's: per pull request). A push run on
  master that has started finishes, so a green one publishes; of the pushes meanwhile, only the newest waits (GitHub
  cancels an older waiting run), so at most one run waits. A pull request's newer push cancels its older run, and so
  does its merge or closing: `.github/workflows/ci-closed.yml`'s run, whose one job never runs, joins the pull
  request's group then, and master's push run tests the commits it lands. The nightly and hand-started runs have
  groups of their own, so a push does not cancel them. GitHub runs a limited number of the account's jobs at a time
  (20 on its Free plan, 40 on Pro, 5 macOS on either), and one run has more than 40: the rest wait in GitHub's queue.
  A landed pull request's push takes 7 jobs (**tested** above), not a second full run.

### GitHub Actions and Forgejo Actions

CI runs on GitHub Actions. ci.yml is written so that a Forgejo forge's Actions can run it too:
- every step is a script (Windows PowerShell 5.1 or cmd) except `actions/checkout@v4`, `actions/cache@v4` and
  `actions/upload-artifact@v4` / `download-artifact@v4`;
- it names no repository URL: the forge's API comes from `github.api_url` and the repository from
  `github.repository`;
- publishing is `tools/release/publish.ps1 -ApiUrl URL -Repository owner/name -Tag T -Commit SHA -Title T -Files
  F...`, with the token in `KPP_FORGE_TOKEN`. It speaks GitHub's API, or Forgejo's (Gitea's) when the API URL ends in
  `/api/v1` (`-Forge github|forgejo` overrides). The kpp.net path needs only ssh and scp: it uploads only with the key
  (an error when the key is set but known_hosts is not), keeps a file already there, replaces latest.json, and with
  `-Mirror` puts a third-party file under its SHA-256. run_tests' publish check runs the GitHub path against a fake
  GitHub (publish-test.ps1); the Forgejo and kpp.net paths have no check of their own in CI.

What a Forgejo runner needs, and what is not checked there:
- **`actions/checkout@v4`:** Forgejo fetches it from its own mirror of the actions (its runner's default actions
  URL), not from github.com.
- **The artifacts:** Forgejo's artifact store speaks the protocol of upload-artifact@v3 and download-artifact@v3, not
  v4's; there the two are written @v3. actions/cache works against the runner's own cache server.
- **`runs-on`:** a Forgejo runner is self-hosted, with labels of its own, so the repository variable `KPP_CI_RUNNER`
  must name its label. Whether Forgejo expands `vars` in `runs-on` is not checked; if it does not, the label is
  written in place of the expression.
- **The runner itself:** Forgejo hosts no runners. A Windows machine with Visual Studio 2022 and its Clang
  component, Node.js and Python runs `forgejo-runner` in host mode.
- **`concurrency`:** GitHub's is one run at a time, with one waiting (and a pull request's older run cancelled, as is
  its run when it closes).
  Forgejo Actions may not honour it; there, every push runs, side by side.
- **The SDL3 headers** come from libsdl-org's release on github.com (`SDL_URL`), kept by the cache
  (pinned-download); whether Forgejo's actions/cache keeps them is not checked.
- **The job's token:** `github.token` on both. On Forgejo it must be allowed to write releases.

## Deploying a kpp web app

A kpp web app is a CGI program and its static files, installed on its server by one command. Its CI builds the
program for the server's target with a pinned kpp release, tests it there, and publishes a package as a GitHub
Release asset: a tar.gz holding `public/` (the program and the static files, as the web root has them),
`migrations/` (SQL, run in name order), and `MANIFEST` (`app NAME`, `version`, `migration FILE` lines), with a
`.sha256` file beside it. Nothing in CI connects to the server.

`tools/deploy/kpp-deploy.sh`, run by hand on the server (POSIX sh, FreeBSD's base tools, or Linux's curl, sha256sum
and GNU stat), installs one:
- `kpp-deploy.sh [VERSION]` (the latest release without one), or `--from FILE` for a package file;
- it checks the SHA-256 (integrity: both files come from GitHub) and that the MANIFEST names the app;
- migrations not in the database's `deploy_migration` table stop the install and are listed; `--migrate` runs them in
  order and records each; none runs silently. `--mark-applied NAME...` records ones applied by hand (and makes the
  table). An app without a database has no migrations: a package that lists some is refused;
- the configuration's mode and group are checked (`-rw-r-----`, `web` on NearlyFreeSpeech.NET), never its contents,
  where the app has a configuration file;
- the static files are copied, then the program as `PROGRAM.new` with mode 755, the current one kept as
  `PROGRAM.previous`, and `.new` renamed over it (atomic);
- each smoke path (`SMOKE`) runs through the program as Apache runs it; one that does not answer 200 puts the
  previous program and static files back by itself;
- `--rollback` does the same by hand (the replaced program stays as `PROGRAM.failed`); `--status` names the installed
  version and the migrations applied. The database is never rolled back.
- `--if-new` installs the latest release only when it is neither installed nor tried before, and otherwise does
  nothing and prints nothing: a scheduled task on the server (NearlyFreeSpeech.NET's "Scheduled Tasks", which mail
  what a run prints) deploys each new release by itself, and a release that failed (rolled back) is not tried again.

The app's settings are the script's first lines (gorating.com's: its repository, asset, web root, program,
configuration, the database client's defaults file, the smoke paths), changed by a file that sets them: the one
`DEPLOY_CONF` names, or else `kpp-deploy.conf` beside the script, so that each server's command is the same
(`sh /home/protected/kpp-deploy.sh`). `DATABASE` empty is an app without a database, `CONFIG` empty one without a
configuration file (its smoke paths run without `CONFIG_ENV`). `tools/deploy/test-deploy.sh PACKAGE [DATABASE]` runs
it against a package in a made-up server: a fresh install refused without the migrations' table and with pending
ones, then `--migrate` (without a database: `--mark-applied` and a package with a migration refused, then an
install); the program's mode, the static files, a second install, `kpp-deploy.conf` beside the script, `--rollback`,
a broken program rolled back by itself, a wrong SHA-256. `TEST_DEPLOY_APP` names the app's settings file and
`TEST_DEPLOY_CONFIG` its configuration. gorating's CI runs it in its FreeBSD VM against its package and MariaDB,
kpp-net's against registry.cgi's package, which has no database and no configuration file.
