# Go's race detector and licences

## Is Go's race detector TSan?

Yes. `src/runtime/race/README` in Go says it "is based on ThreadSanitizer race detector, that is currently a part of the
LLVM project". What it is made of:

| Part | Where | Origin | Licence |
|---|---|---|---|
| The detector: clocks, shadow memory, reports | `race_windows.syso`, a prebuilt object | LLVM's compiler-rt at a fixed commit, plus one small patch that is LLVM's own | Apache 2.0 with LLVM exceptions |
| `tsan_go.cpp`, `buildgo.sh`, `build.bat`: Go's entry points and build | LLVM's repository, `compiler-rt/lib/tsan/go` | LLVM | Apache 2.0 with LLVM exceptions |
| The Go runtime's calls into it (`race.go`, `race_amd64.s`) | Go's repository | Go | BSD 3-clause |

Go uses LLVM's runtime only. Its instrumentation is in Go's own compiler, not LLVM's pass.

## May kpp use it?

Yes (a reading of the licences, not legal advice).

- **LLVM's part** has kpp's own licence. Copied files keep their headers and licence text, and changed files say that
  they were changed. Add an entry to the third-party list in `LICENSE`, as TPDE has.
- **Go's part** needs its copyright notice and licence text kept with the copy, in source and binary releases, and Go's
  name not used as an endorsement. The plan copies nothing from it.

Take the sources from LLVM, never the `.syso` from Go: it is a binary with Go's entry points.

## Does it help?

Yes, as proof and as a guide, not as finished code.

| Useful | Why |
|---|---|
| The core runs on Windows | The hardest part to write is known to work there |
| The file list in `build.bat` | The core and `sanitizer_common` files that build on Windows without POSIX parts |
| `__tsan_malloc` and `__tsan_free` | The pattern for tracking blocks of a heap that is not TSan's (step 5) |
| Explicit `acquire`/`release` calls for sync | The pattern for step 4: call the runtime, intercept nothing |
| The carried patch | A bug fix LLVM 19.1.7 lacks |

| Not useful | Why |
|---|---|
| Go's memory layout | It covers addresses below `00e0'0000'0000` only; kpp's globals and heap are above it |
| Go's entry points | They take a thread state argument, which LLVM's pass does not pass |
| Its handling of threads | Goroutines are created and scheduled by Go's runtime, kpp's threads by Windows |
