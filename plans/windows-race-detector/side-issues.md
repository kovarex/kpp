# Side issues

- `tests/query/run_query.py` fails in a checkout reached through a `subst` drive: it takes the standard library's folder
  from `os.path.realpath(kpp)`, the real path, while kpp's answers have the drive's, so `<std>` is not put in. The gate's
  own note proposes `subst` for a checkout at a long path.
- The spec `kpp/server_declared_type_or_evaluation_of_a_call_packed_by_its_walk_follows_an_overload_added_and_removed`
  fails in a checkout whose `compiler\` is 86 characters and passes through a short drive: its name makes too long a path.
- `kpp publish` does not read a key with Git's `ssh-keygen` (first on the PATH in Git Bash), only with Windows' OpenSSH's.
