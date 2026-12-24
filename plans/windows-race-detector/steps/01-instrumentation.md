# Step 1: instrument Windows builds

Make kpp emit instrumented Windows objects. Linking fails until step 2 gives a runtime.

## Do

1. `compiler/src/Driver/Compile.cpp`: let the "Linux only" check accept Windows x86-64. Keep the error for every other
   target. Until step 8, accept Windows only behind an environment variable, so no release offers half a detector.
2. Same file: on Windows pass `-Xclang -fsanitize=thread -mllvm -tsan-handle-cxx-exceptions=0` to clang's compile, and
   not `-fsanitize=thread` to the link. Link the runtime by its path.
3. Add a table of C functions whose calls get a wrapper's name in a sanitized Windows build (steps 4 and 5 fill it).
   Decide where the renaming happens: in codegen where a C function is declared, or in `forTarget`
   (`Driver/ModuleCompile.cpp`). A function's address taken must be renamed too.

## Check

- How the names appear in the IR: dllimport declarations refer to `__imp_` symbols.
- The table is part of the module cache key (`--sanitize` already is).
- A program with virtual functions gets `__tsan_vptr_read` and `__tsan_vptr_update` on Windows.

## Done when

The two programs of findings.md compile through kpp itself for windows-gnu, with no script editing the IR.
