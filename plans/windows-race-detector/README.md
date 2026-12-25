# Race detector for Windows: plan

Goal: `--sanitize thread` works for Windows targets, by linking LLVM's ThreadSanitizer (TSan) core with a new Windows
layer. It is a subset of Linux's TSan: it covers kpp's code, not what C libraries and system DLLs do inside.

- [findings.md](findings.md): what was checked, with the evidence, and what was not.
- [licensing.md](licensing.md): Go's race detector, LLVM, and what may be copied.
- `steps/`: one file per step. Status is kept in the table below only.

## Steps

| # | Step | Needs | Status |
|---|---|---|---|
| 0 | [Linux baseline](steps/00-linux-baseline.md) (optional) | | not started |
| 1 | [Instrument Windows builds](steps/01-instrumentation.md) | | done |
| 2 | [Build the runtime](steps/02-runtime.md) | | done for windows-gnu |
| 3 | [Shadow memory](steps/03-shadow-memory.md) | 2 | done for windows-gnu on Windows 10; programs of one thread run |
| 4 | [Threads and locks](steps/04-threads-and-locks.md) | 1, 2, 3 | done for windows-gnu on Windows 10 |
| 5 | [Heap](steps/05-heap.md) | 4 | done for windows-gnu on Windows 10 |
| 6 | [Exceptions](steps/06-exceptions.md) | 4 | done for windows-gnu on Windows 10 |
| 7 | [Reports and the test runner](steps/07-reports.md) | 5, 6 | done for windows-gnu on Windows 10; not compared with a Linux run |
| 8 | [Ship it](steps/08-ship.md) | 7 | built with the recommended name, which kovarex has not decided (item 1, below); CI and a machine without Visual Studio have not run it |
| 9 | [Wider coverage](steps/09-wider-coverage.md) | 8 | items 2 to 6 done; item 1: the game's tests run with no report, its `build.kpp` still has to allow Windows |
| | Review of steps 1 to 9 | 9 | its 43 findings are fixed or documented |

**Milestone 1** (steps 1 to 5): `sanitize_thread_data_race_is_reported.kpp` reports its race on Windows, and
`sanitize_thread_synchronized_is_clean.kpp` has no report. Decide there whether to go on. The largest risks are in
steps 2 and 3, so a dead end shows early.

## Choices made in this plan

1. **Reuse LLVM's TSan core; do not write a detector.** Its clocks, shadow encoding, traces, reports and suppressions
   are what make TSan reliable, and Go already runs them on Windows.
2. **Use the C++ side of TSan's runtime, not Go's.** The pass emits C++ TSan's calls (`__tsan_read4(ptr)`); Go's take a
   thread state argument. Go shows which files build on Windows.
3. **Replace calls at compile time; patch nothing at run time.** The compiler sees every call kpp code makes, so in a
   sanitized build it names a wrapper instead (`AcquireSRWLockExclusive`, `malloc`). Linux's TSan intercepts them in the
   running process, and that is the largest part it has no Windows version of.
4. **Keep the system's heap** and tell the runtime about blocks, as Go does, instead of porting TSan's allocator.

## Open decisions

| Decision | Recommendation | Decided |
|---|---|---|
| Does a partial detector go by `--sanitize thread`? A sanitizer kpp cannot give for a target is an error (`docs/design.md`), and this one sees less than Linux's | Yes, with its limits documented | **undecided, kovarex's**. Built as recommended; also among `docs/design.md`'s open questions. Another answer changes the lines listed below |
| Vendor TSan's sources, or download them when building a release? | Vendor, as rpmalloc and TPDE are | vendored: compiler/third_party/tsan |
| Which toolchain first? | windows-gnu, the bundled default; msvc in step 8 | as recommended |
| Do step 0 first? | Yes, if a Linux machine or WSL is at hand: it shows how many races there are to find | |

What depends on the answer to the first:
- `docs/build.md`, "Sanitizers": "for Linux and Windows x86-64 (on Windows it sees less, below)", and the list "What it does not see".
- `docs/design.md`, "Sanitizers and debug checks": `--sanitize thread` "Linux and Windows x86-64", the sentences on Windows'
  ThreadSanitizer, and the open question "The name of Windows' race detector".
- The help text of `--sanitize` (`compiler/src/Driver/Options.cpp`) and the refusal's text in `compiler/src/Driver/Compile.cpp`,
  which `sanitize_thread_without_a_runtime_is_error.kpp` has too.
- The `kpp:` line of the `sanitize_thread_*` snippets, their `target:` line and `docs/spec-status.md`, if the name changes.
