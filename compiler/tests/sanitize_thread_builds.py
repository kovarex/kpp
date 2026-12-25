#!/usr/bin/env python3
# How kpp builds `--sanitize thread` for Windows (docs/build.md, "Sanitizers"): what a snippet of the spec, built once at
# one kind of path, does not show.
# - a program with a C library builds and runs at a path with a letter outside ASCII and one with a `%`, at a relative one without a
#   folder, and where cmd does not look into the current folder, its link run by kpp or left to a project's build;
# - a program of one module leaves no file of its two compiles behind (but for a deferred link, which reads it each time it runs);
# - what clang says while it instruments a module is shown.
# usage: python compiler/tests/sanitize_thread_builds.py [KPP [TARGET CLANG]]   (KPP: compiler/build/kpp.exe without one;
#        TARGET: windows-gnu, with llvm-mingw's clang)
import os
import subprocess
import sys
import tempfile

LIBRARY = """__declspec(dllimport) void AcquireSRWLockExclusive(void** lock);
__declspec(dllimport) void ReleaseSRWLockExclusive(void** lock);
static void* lock;
void lockIt(void) { AcquireSRWLockExclusive(&lock); }
void unlockIt(void) { ReleaseSRWLockExclusive(&lock); }
"""
# (the threads are ordered by the library's lock alone: the program is silent only when the link took the library's copy)
MAIN = """extern "C" void lockIt();
extern "C" void unlockIt();
i32 counter = 0;

class Locked
{
public:
  Locked() { lockIt(); }
  ~Locked() { unlockIt(); }
};

[[noinline]] void count()
{
  for (i32 i = 0; i < 100; ++i)
  {
    Locked locked;
    ++counter;
    if (counter < 0)
      throw std::RuntimeError("counted too far");
  }
}

i32 main()
{
  {
    std::Thread first(count);
    std::Thread second(count);
    first.join();
    second.join();
  }
  try
  {
    count();
  }
  catch (const std::RuntimeError& error)
  {
    ++counter;
  }
  std::println(counter);
  return 0;
}
"""


def clang_of_kpp():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'spec'))
    sys.dont_write_bytecode = True # (no __pycache__ among the snippets)
    import run_spec
    return run_spec.find_clang()


def main():
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build', 'kpp.exe'))
    target = ['--target', sys.argv[2]] if len(sys.argv) > 3 else []
    clang = os.path.abspath(sys.argv[3]) if target else clang_of_kpp()
    failures = []
    with tempfile.TemporaryDirectory() as folder:
        # (as a careful shell sets it: cmd then runs nothing of the current folder by its bare name)
        environment = dict(os.environ, NoDefaultCurrentDirectoryInExePath='1')
        if target:
            environment['KPP_CLANG'] = clang

        def run(command, directory):
            done = subprocess.run(command, cwd=directory, env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True, encoding='utf-8', errors='replace')
            return done.returncode, done.stdout

        def build(what, name, exe, *options):
            directory = os.path.join(folder, name)
            os.makedirs(directory, exist_ok=True)
            with open(os.path.join(directory, 'main.kpp'), 'w') as out:
                out.write(MAIN)
            with open(os.path.join(directory, 'locks.c'), 'w') as out:
                out.write(LIBRARY)
            code, said = run([clang, '-c', '-O1', '-o', 'locks.obj', 'locks.c'], directory)
            if code != 0:
                failures.append('%s: the C library did not compile\n%s' % (what, said))
                return directory, said
            code, said = run([kpp, '--quiet', *target, '--sanitize', 'thread', '--modules', '2', '--lib', 'locks.obj', *options, '--exe', exe, 'main.kpp'],
                             directory)
            if code != 0:
                failures.append('%s: kpp exited with %d\n%s' % (what, code, said))
            elif '--defer-link' in options:
                # (as a project's build runs it, the whole line in quotes)
                with open(os.path.join(directory, exe + '.link.command'), encoding='mbcs') as command:
                    code, linked = run('cmd /s /c "%s"' % command.read(), directory)
                if code != 0:
                    failures.append('%s: the link exited with %d\n%s' % (what, code, linked))
            return directory, said

        def check(what, name, exe, *options):
            before = len(failures)
            directory, said = build(what, name, exe, *options)
            if len(failures) > before:
                return directory, said
            code, printed = run([os.path.join(directory, exe)], directory)
            if code != 0 or printed.strip() != '300':
                failures.append('%s: the program exited with %d, printing\n%s' % (what, code, printed))
            return directory, said

        # (kpp itself takes only the letters of Windows' ANSI code page)
        outside = 'caf\u00e9'
        check('a letter outside ASCII in a relative path', outside, 'r.exe')
        if not target: # (clang takes no response file of kpp's with such a path, --sanitize or not; Visual C++'s link does without it)
            check('a letter outside ASCII in a full path', outside, os.path.join(folder, outside, 'full.exe'))
        check('a letter outside ASCII, the link deferred', outside, 'deferred.exe', '--defer-link')
        # (relative: LLVM's tools write no file whose own path has a `%`, which their temporary file's name replaces)
        check('a percent sign in the path', '100%', 'r.exe')
        check('a percent sign in the path, the link deferred', '100%', 'deferred.exe', '--defer-link')
        check('no folder', 'plain', 'r.exe')
        check('no folder, the link deferred', 'plain', 'deferred.exe', '--defer-link')

        for options in [], ['--release'], ['--defer-link']:
            what = 'one module ' + ' '.join(options)
            directory, said = check(what, 'one' + ''.join(options), 'r.exe', '--modules', '1', *options)
            left = [name for name in os.listdir(directory) if '.tsan.ll' in name or '.tsan.txt' in name]
            if left and '--defer-link' not in options:
                failures.append('%s: left behind %s' % (what, left))
        directory, said = check('a remark of clang\'s', 'remark', 'r.exe', '--modules', '1', '--release', '--clang-flags', '-Rpass=inline')
        if 'inlined into' not in said:
            failures.append('a remark of clang\'s about the only module is not shown\n%s' % said)
    for failure in failures:
        print('FAIL ' + failure)
    if not failures:
        print('--sanitize thread: a program with a C library builds at any path, and its two compiles leave nothing behind')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.stdout.reconfigure(encoding='utf-8')
    sys.exit(main())
