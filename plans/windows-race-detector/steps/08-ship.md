# Step 8: ship it

## Do

1. Get the decision on the name and the limits (README.md, "Open decisions").
2. Remove step 1's environment variable. Change `sanitize_thread_on_windows_is_error.kpp` to a target that still has no
   runtime, and the `target:` lines of the others.
3. msvc: link and run the same snippets with Visual Studio's toolchain.
4. The runtime in the Windows package and in CI's build; its entry in `LICENSE`.
5. Docs: `docs/build.md` ("Sanitizers", with what Windows' does not see), `docs/design.md` ("Sanitizers and debug
   checks"), `docs/spec-status.md` by its script, and kpp's help text.
6. Measure time and memory against a plain debug build, and against Linux's TSan if step 0 was done.

## Done when

`compiler\tests\gate.cmd` and CI pass, and a release's kpp builds and runs a sanitized program on a machine without
Visual Studio.
