# Step 7: reports and the test runner

## Do

1. Names and lines in stacks. LLVM's Windows symbolizer uses DbgHelp and PDBs, else `llvm-symbolizer`. Check that a
   windows-gnu debug build has a PDB it can read, and that kpp's names read well.
2. `TSAN_OPTIONS` with `suppressions=FILE`, and exit code 66, as on Linux.
3. The test runner: `__tsan_on_report` (`compiler/src/tests.cpp`) relies on a weak definition in the runtime. Find what
   takes its place in a COFF static library.
4. Compare each report with Linux's for the same snippet: same kind of race, same two functions.
5. Turn on lock order reports (`detect_deadlocks`) and see whether they are useful on the game.

## Done when

All `sanitize_thread_*` snippets but `sanitize_thread_on_windows_is_error.kpp` pass on Windows, the two vtable ones and
`sanitize_thread_names_the_test_that_raced.kpp` included. The vtable ones have C files beside them: check those first.
