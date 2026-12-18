# The compile server's edit fuzzer

The fuzzer checks that a compile server's incremental build after an edit is what a build from scratch gives. It takes
the spec suite's one-file programs, makes random edits to them (several, one on another, then all undone), and builds
each step through one compile server with `--verify-incremental`, which builds the program again from scratch beside the
incremental build and fails when the two differ. A difference is a finding: a stale incremental build (silent when the
program still builds) or a decline the server should not need.

These are working tools from cloud sessions on Linux (clang 19, a kpp built with LLVM), kept as they were used. Several
scripts still name the directories they ran in (`/tmp/icx/...`, `/home/user/wt-qc`): set the variables below, or edit
the default at the top of the script.

## Running it

```
cp -r compiler/tests/spec /tmp/spec-copy      # a fixed copy: the snippets read while the tree changes
cd compiler/tests/fuzz
KBIN=/path/to/kpp SPEC=/tmp/spec-copy OUT=/tmp/fuzz-out SEED=305 COUNT=848 MUTS=6 JOBS=3 \
  CLASSMUTS=1 NEWMUTS=1 OVERRIDEMUTS=1 VIRTUALMUTS=1 TEMPLATEMUTS=1 ENUMMUTS=1 python3 fuzzm.py > /tmp/fuzz-out/run.log
```

- `fuzz.py` edits one-file programs; `fuzzm.py` (the one used for the latest seeds) splits each program into `FILES` files (3),
  so that code in one file reads declarations of another, and edits one file at a time.
- Env: `KBIN` (the kpp binary), `SPEC`, `OUT`, `SEED`, `COUNT` (snippets), `MUTS` (edits per snippet), `JOBS`, `FILTER`
  (a substring of the snippet path), `KARGS` (extra compiler arguments: `--debug-info`, `--release`), `KBIN_LL` (a kpp
  without LLVM, for the dead-definitions check). The edit families beside the default ones: `NEWMUTS` (functions and
  classes added), `LAYOUTMUTS`, `CLASSMUTS`, `OVERRIDEMUTS`, `VIRTUALMUTS`, `TEMPLATEMUTS`, `ENUMMUTS` (enumerators added,
  taken out, revalued, swapped). `FOCUS=enum|virtual|template|override` takes only the snippets those edits apply to.
- `run.log` ends with `done: N finding(s)`; each finding is `OUT/w/NAME/stepN/*.kpp`, and `results-SEED.jsonl` has a line
  per case.
- `examples/run-enum-seeds.sh` is one such run (enum-focused, four seeds).

## Replaying and reducing a finding

- `replaym.py DIR [N]` (`replay.py` for `fuzz.py`'s cases): the finding's steps through one server of `KBIN`, verified.
- `tools/mksteps.py SEED SNIPPET MUTS OUTDIR` writes a case's steps again from its seed (same env as the run), for a case
  whose work directory is gone; `dumpsteps.py` the same for one snippet.
- `tools/stepper.sh DIR N "KARGS" "1,2,..,N" [REVERIFY]`: steps `DIR/stepK/*.kpp` through one server, verified at the
  listed steps; `snapK` holds what the server wrote, and with `REVERIFY=1` `snapKv` what its build from scratch wrote
  (compare the `.hash` per module, then the `.ll`). `NO_VERSIONS=1` in the env.
- `tools/refind.sh SEED category/name KARGS KBIN` replays one case verified at every step.
- `tools/snipsteps.py SNIPPET DIR` splits a step snippet into `DIR/stepN/`, for `stepper.sh`.
- `tools/run1.sh SNIPPET KBIN` replays a step snippet for `--target windows --debug-info` (Windows CI runs the server
  snippets so); `tools/winsteps.sh` does every step snippet.
- `ddmin.py` reduces a program's lines while a difference stays; `tools/modiff.sh`, `tools/vcmp.py`, `cmprun.sh`,
  `scratchrun.sh`, `tools/irdefs.py`, `tools/irnorm.py` and `tools/defdiff.py` compare the server's output with a build
  from scratch, module by module or definition by definition.
- `tools/retriage.sh OUT KBIN [KARGS]` replays every finding of a run with another binary (is it fixed?).
- `tools/syncqc.py SRC [DST]` makes a build tree's tracked files a worktree's (one build directory for many worktrees).
- `tools/adddump.py FILE` puts a token-map dump into BodyGraft.cpp for local debugging: never commit what it adds.

## Known noise (not findings)

- `dead definitions left: v @FUZZ_CONSTn`: a constant (or its last use) taken out leaves its weak_odr global in its home
  module. Adding it back declines, so it is not silent.
- A failing build's stderr differs (the server shows one more real error): codegen's emission of a failing function
  stops at the first error, so a build from scratch never emits a later instance and hides its error, where the server
  kept it emitted from before.
- `--debug-info`: a class that no definition names any more keeps its debug definition.
- A generic lambda's operator instance stays in the module it was emitted in when its file gets an edit piece (the same
  definitions, another module).

## Open cases

`examples/enum-cases/` are the enumerator-edit cases (`check.sh NAME` with `KBIN`: each step from scratch, then the
server verified). With branch `claude/project-thread-65lw8w-enumcodegen` (enumerator edits incremental in codegen, work
in progress) `table` differs from a build from scratch (a class template instance laid out by `E::count` keeps its old
layout), and so do `twoenums` and `dup` (not analyzed yet); `forward` and `member` decline by design.
