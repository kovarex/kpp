#!/usr/bin/env python3
# Profile guided optimization (docs/build.md, "Profile guided optimization"): --profile-generate and --profile-use.
# - a program prints the same built plainly, counting what it runs, and optimized for the counts; its runs' counts are one file;
# - a ThinLTO build's counts serve a full LTO build; what ran is in the hot section, what never ran is not;
# - the same counts compile nothing again, other counts in the same directory do, through a compile server too;
# - functions that changed since the counts were made are reported, with the share of the counts they lose;
# - counts that are missing or broken, and builds that have none, are errors;
# - in a project the paths are the command line's or, in build.kpp, the project's;
# - on Windows a program with --sanitize thread, whose modules with handlers clang compiles in two steps, counts and uses the
#   counts as one without it.
# usage: python3 compiler/tests/profile_guided.py [KPP [TARGET CLANG]]   (KPP: compiler/build/kpp without one; TARGET is this
#        machine's, built with that clang: windows-gnu with llvm-mingw's)
import os
import re
import subprocess
import sys
import tempfile

SUFFIX = '.exe' if os.name == 'nt' else ''
MAIN = """i32 main(i32 argc, char** argv)
{
  u64 total = 0;
  for (u64 i = 0; i < 100000; ++i)
    total += often(i);
  if (argc > 1)
    total += seldom(total);
  std::println(total);
  return argc > 1 && std::StringView(argv[1]) == "fail" ? 3 : 0;
}
"""
OFTEN = """[[noinline]] u64 often(u64 n) { return n % 3 == 0 ? n / 3 : n * 5; }
"""
SELDOM = """[[noinline]] u64 seldom(u64 n) { return n % 7 == 0 ? n / 7 : n * 11; }
"""
GUARDED = """class Guard
{
  u64& total;

public:
  Guard(u64& total) : total(total) {}
  ~Guard() { ++this.total; }
};

i32 main(i32 argc, char** argv)
{
  u64 total = 0;
  for (u64 i = 0; i < 100000; ++i)
  {
    Guard guard(total);
    total += often(i);
  }
  try
  {
    if (argc > 1)
      total += seldom(total);
  }
  catch (const std::RuntimeError& error)
  {
    std::println(error.what());
  }
  std::println(total);
  return 0;
}
"""
BUILD = """void build(Project& project)
{
  Executable& program = project.executable("program", {"main.kpp", "often.kpp", "seldom.kpp"});
  program.config("counted", true);
  %s
}
"""


def main():
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build', 'kpp' + SUFFIX))
    target = ['--target', sys.argv[2]] if len(sys.argv) > 3 else []
    failures = []
    with tempfile.TemporaryDirectory() as folder:
        environment = dict(os.environ, TMPDIR=folder)
        environment.pop('LLVM_PROFILE_FILE', None)
        if target:
            environment['KPP_CLANG'] = os.path.abspath(sys.argv[3])

        def path(name):
            return os.path.join(folder, name)

        def write(name, text):
            os.makedirs(os.path.dirname(path(name)), exist_ok=True)
            with open(path(name), 'w') as out:
                out.write(text)

        def check(what, holds, said=''):
            if not holds:
                failures.append('%s\n%s' % (what, said))

        # What kpp says, which has each of the texts; its exit code is 0, but not where it fails.
        def run(what, arguments, *texts, directory='.', fails=False):
            done = subprocess.run([kpp, *arguments], cwd=path(directory), env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True)
            check('%s: exit code %d' % (what, done.returncode), (done.returncode != 0) == fails, done.stdout)
            for text in texts:
                check('%s: it does not say %r' % (what, text), text in done.stdout, done.stdout)
            return done.stdout

        def build(what, *options, says=(), fails=False):
            return run(what, ['--release', '--modules', '3', *target, *options, 'sources'], *says, fails=fails)

        def prints(what, program, expected, *arguments):
            if not os.path.exists(path(program + SUFFIX)):
                failures.append('%s: there is no program' % what)
                return
            done = subprocess.run([path(program + SUFFIX), *arguments], cwd=folder, env=environment, capture_output=True, text=True)
            check('%s: exit code %d, printing %r, not %r' % (what, done.returncode, done.stdout.strip(), expected),
                  done.returncode == 0 and done.stdout.strip() == expected, done.stderr)

        write('sources/main.kpp', MAIN)
        write('sources/often.kpp', OFTEN)
        write('sources/seldom.kpp', SELDOM)
        numbers = [n // 3 if n % 3 == 0 else n * 5 for n in range(100000)]
        less = sum(numbers)
        more = less + (less // 7 if less % 7 == 0 else less * 11 % 2 ** 64)
        less, more = str(less), str(more % 2 ** 64)

        def sections(program):
            found, section = {}, ''
            if not os.path.exists(path(program + '.s')):
                return found
            with open(path(program + '.s')) as text:
                for line in text:
                    if named := re.match(r'\s+\.section\s+(\S+)', line):
                        section = named[1]
                    elif named := re.match(r'"?_?(often|seldom)\b.*:', line):
                        found[named[1]] = section
            return found

        build('plain', '--exe', 'plain' + SUFFIX, '--emit-asm', 'plain.s')
        prints('plain', 'plain', less)
        prints('plain, doing more', 'plain', more, 'more')

        build('counting', '--exe', 'counting' + SUFFIX, '--profile-generate', 'the counts')
        check('the build itself counts nothing', not os.path.exists(path('the counts')))
        prints('counting', 'counting', less)
        prints('counting again', 'counting', less)
        check('the counts of two runs are one file', len(os.listdir(path('the counts'))) == 1, os.listdir(path('the counts')))

        use = ['--exe', 'used' + SUFFIX, '--profile-use', 'the counts']
        said = build('with the counts', *use, '--emit-asm', 'used.s')
        check('counts of the same code: nothing changed since', 'since the profile was made' not in said, said)
        prints('with the counts', 'used', less)
        prints('with the counts, doing more', 'used', more, 'more')
        plain, used = sections('plain'), sections('used')
        check('the assembly has both functions', len(plain) == 2 and len(used) == 2, (plain, used))
        if sys.platform != 'darwin': # (Mach-O has no hot section)
            check('the counts say what is hot', ['hot' in s for s in (plain['often'], plain['seldom'], used['often'], used['seldom'])] == [False, False, True, False],
                  (plain, used))

        # The same counts compile no module again, other counts in the same directory compile them all.
        def again(how, *options):
            build(how, *use, *options)
            objects = [os.stat(path('used%s.%d.o' % (SUFFIX, k))).st_mtime_ns for k in range(3)]
            build(how + ', the same counts', *use, *options)
            same = [os.stat(path('used%s.%d.o' % (SUFFIX, k))).st_mtime_ns for k in range(3)]
            check(how + ': the same counts compile nothing again', same == objects, (objects, same))
            prints('counting more', 'counting', more, 'more')
            build(how + ', other counts', *use, *options)
            other = [os.stat(path('used%s.%d.o' % (SUFFIX, k))).st_mtime_ns for k in range(3)]
            check(how + ': other counts compile every module again', not set(other) & set(objects), (objects, other))
            prints(how + ', other counts', 'used', less)

        again('a build of its own')
        try:
            again('through a compile server', '--server')
        finally:
            build('its server stopped', *use, '--stop-server', says=['compile server stopped'])
        said = build("a ThinLTO build's counts in a full LTO build", *use, '--lto', 'full')
        check('they fit', 'since the profile was made' not in said, said)
        prints('with full LTO', 'used', less)

        # (one module is compiled and linked by one command of clang's)
        build('one module, counting', '--modules', '1', '--exe', 'one' + SUFFIX, '--profile-generate', 'one-counts')
        prints('one module, counting', 'one', less)
        one = ['--modules', '1', '--exe', 'one' + SUFFIX, '--profile-use', 'one-counts']
        said = build('one module with its counts', *one)
        check('nothing changed since in one module', 'since the profile was made' not in said, said)
        prints('one module with its counts', 'one', less)

        write('sources/often.kpp', OFTEN.replace('n / 3 :', '(n > 6 ? n / 3 : n) :'))
        def ages(how, changed, gone, *options):
            said = build(how, *options, says=['note: since the profile was made %d function(s) changed and %d are gone: ' % (changed, gone)])
            share = re.search(r': ([0-9.]+)% of its counts are not used', said)
            check(how + ': the share of the counts it had is said', share and 30 < float(share[1]) < 100, said)
            check(how + ": clang's own words are not", 'hash mismatch' not in said and 'warning' not in said, said)

        for how, options in ('a function that changed since', use), ('a function that changed since in one module', one):
            ages(how, 1, 0, *options)
            ages(how + ', nothing compiled again', 1, 0, *options)
        write('sources/often.kpp', OFTEN.replace('often', 'frequently'))
        write('sources/main.kpp', MAIN.replace('often', 'frequently'))
        ages('a function that is gone', 0, 1, *use)
        ages('a function that is gone in one module', 0, 1, *one)
        write('sources/often.kpp', OFTEN)
        write('sources/main.kpp', MAIN)

        # (for windows-gnu the runtime is there once compiler/tsan/build.py made it)
        runtime = 'libkpp_tsan-x86_64.a' if target else 'kpp_tsan-x86_64.lib'
        if os.name == 'nt' and not os.path.exists(os.path.join(os.path.dirname(kpp), 'lib', 'clang', '19', 'lib', 'windows', runtime)):
            print('note: --sanitize thread is not tried: no %s beside kpp' % runtime)
        elif os.name == 'nt':
            write('sources/main.kpp', GUARDED)
            guarded = str(int(less) + 100000)
            for how, modules in ('sanitized', '3'), ('sanitized in one module', '1'):
                name = 'sanitized' + modules
                options = ['--sanitize', 'thread', '--modules', modules, '--exe', name + SUFFIX]
                build(how + ', counting', *options, '--profile-generate', name + '-counts')
                prints(how + ', counting', name, guarded)
                uses = [*options, '--profile-use', name + '-counts']
                said = build(how + ' with its counts', *uses, '--emit-asm', name + '.s')
                check(how + ': nothing changed since', 'since the profile was made' not in said, said)
                prints(how + ' with its counts', name, guarded)
                found = sections(name)
                check(how + ': the counts say what is hot', ['hot' in found.get(s, '') for s in ('often', 'seldom')] == [True, False], found)
                write('sources/often.kpp', OFTEN.replace('n / 3 :', '(n > 6 ? n / 3 : n) :'))
                ages(how + ', a function that changed since', 1, 0, *uses)
                ages(how + ', nothing compiled again', 1, 0, *uses)
                write('sources/often.kpp', OFTEN)
            write('sources/main.kpp', MAIN)

        # (what is wrong with the command line alone: tests/spec/kpp/profile_*)
        write('broken', 'no counts')
        os.mkdir(path('empty'))
        for counts, why in ('nothing', 'no counts there'), ('empty', 'no counts there'), ('broken', 'the counts were not merged'):
            build(counts, '--quiet', '--exe', 'none' + SUFFIX, '--profile-use', counts, says=[why], fails=True)

        # A project: the paths of the command line are relative to where it was typed, build.kpp's to the project.
        write('project/build.kpp', BUILD % '')
        write('project/main.kpp', MAIN)
        write('project/often.kpp', OFTEN)
        write('project/seldom.kpp', SELDOM)
        os.mkdir(path('project/below'))
        project = ['--no-server', 'program', 'release', *target]
        said = run('a project counting', [*project, '--profile-generate', 'counts', '--run'], less, directory='project/below')
        check('its counts are where the command line says', len(os.listdir(path('project/below/counts'))) == 1, said)
        run('a project with its counts', [*project, '--profile-use', 'counts', '--run', 'more'], more, directory='project/below')
        write('project/build.kpp', BUILD % 'program.argument("--profile-use"); program.argument("below/counts");')
        run('counts named by build.kpp', [*project, '--run'], less, directory='project/below')
        run('an unoptimized program', ['--no-server', 'program', 'debug', *target], '--profile-use goes with an optimized build', directory='project', fails=True)
    for failure in failures:
        print('FAIL ' + failure)
    if not failures:
        print('profile guided: programs count what they run, are optimized for the counts, and say what changed since')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
