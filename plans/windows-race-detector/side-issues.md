# Side issues

- `tests/query/run_query.py` fails in a checkout reached through a `subst` drive: it takes the standard library's folder
  from `os.path.realpath(kpp)`, the real path, while kpp's answers have the drive's, so `<std>` is not put in. The gate's
  own note proposes `subst` for a checkout at a long path.
- The spec `kpp/server_declared_type_or_evaluation_of_a_call_packed_by_its_walk_follows_an_overload_added_and_removed`
  fails in a checkout whose `compiler\` is 86 characters and passes through a short drive: its name makes too long a path.
- `kpp publish` does not read a key with Git's `ssh-keygen` (first on the PATH in Git Bash), only with Windows' OpenSSH's.
- When a test worker (`--jobs`) ends with ThreadSanitizer's exit code 66 after all its tests, the runner also prints `--jobs: the workers
  did not run every test`, which is not so, and a small program's run then exits with 2, not 66 (seen on Windows; the code
  is not Windows' own).
- A release build of a program that defines `strdup` itself (`extern "C"`) goes wrong without any sanitizer: LLVM knows C's `strdup` by its
  name and drops or changes calls of it, so calls that should count in the program's own do not. Debug builds are right. Probably so for
  each name of LLVM's library functions; clang's `-fno-builtin` is what C has for it.
