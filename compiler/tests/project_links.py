#!/usr/bin/env python3
# When a project's build links (docs/build.md, "The whole build"): a compile server's builds, each after one change, of two
# programs that share a C library. A build links when an object, a library or the link itself changed since the program's
# last link, whichever build changed it, and else leaves the executable as it is:
# - a file written again as it was, a type and a function template that nothing uses, a comment below the code: no link;
# - an edit, one undone, the executable gone, a link that failed last time: a link;
# - a library that a build of the program made before it failed, or a build of the other program: a link;
# - another server's build of the same program with another link in between: a link.
# usage: python3 compiler/tests/project_links.py [KPP]   (a POSIX host; KPP: compiler/build/kpp without one)
import os
import subprocess
import sys
import tempfile

BUILD = """void build(Project& project)
{
  CLibrary& numbers = project.cLibrary("numbers");
  numbers.source("c");
  Executable& one = project.executable("one", {"sources/one"});
  Executable& two = project.executable("two", {"sources/two"});
  for (Executable* program : {&one, &two})
  {
    program->link("numbers");
    program->cInclude("c");
  }
}
"""
MAIN = """extern "C" import "numbers.h";

i32 main()
{
  std::println(number() + part());
  return 0;
}
"""
PART = """i32 part()
{
  return %s;
}
"""
UNUSED = """
struct Unused
{
  i32 a;
};

template<typename T>
T twice(T t) { return t + t; }
"""


def main():
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build', 'kpp'))
    failures = []
    with tempfile.TemporaryDirectory() as folder:
        work, temporary = os.path.join(folder, 'project'), os.path.join(folder, 'tmp')
        for directory in ('project/c', 'project/sources/one', 'project/sources/two', 'tmp'):
            os.makedirs(os.path.join(folder, directory))
        environment = dict(os.environ, TMPDIR=temporary)

        def write(name, text):
            with open(os.path.join(work, name), 'w') as out:
                out.write(text)

        def executable(program):
            return os.path.join(work, 'build', 'debug', program)

        # Which file the executable is: a link writes another one.
        def file(program):
            path = executable(program)
            return (os.stat(path).st_ino, os.stat(path).st_mtime_ns) if os.path.exists(path) else None

        # Builds one program; links: whether the build must link (None: it fails); prints: what the program says then.
        def build(what, links, prints='', program='one', *more):
            before = file(program)
            built = subprocess.run([kpp, program, 'debug', *more], cwd=work, env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, text=True)
            if (built.returncode != 0) != (links is None):
                failures.append('%s: exit code %d\n%s' % (what, built.returncode, built.stdout))
            if links is not None and (file(program) != before) != links:
                failures.append('%s: %s\n%s' % (what, 'no link' if links else 'a link that nothing asked for', built.stdout))
            said = subprocess.run([executable(program)], capture_output=True, text=True).stdout.strip() if links is not None and file(program) else ''
            if links is not None and said != prints:
                failures.append('%s: the program prints %r, not %r' % (what, said, prints))

        write('build.kpp', BUILD)
        write('c/numbers.h', 'int number(void);\nint missing(void);\n')
        write('c/numbers.c', '#include "numbers.h"\nint number(void) { return 100; }\n')
        for program in ('one', 'two'):
            write('sources/%s/main.kpp' % program, MAIN)
            write('sources/%s/part.kpp' % program, PART % '1')
        try:
            build('the first build', True, '101')
            build('the other program', True, '101', 'two')
            build('nothing changed', False, '101')
            write('sources/one/part.kpp', PART % '1')
            build('a file written again as it was', False, '101')
            write('sources/one/part.kpp', PART % '2') # (its file's functions get an object of their own)
            build('an edit', True, '102')
            write('sources/one/part.kpp', PART % '1')
            build('the edit undone', True, '101')
            write('sources/one/part.kpp', PART % '1' + UNUSED)
            build('a type and a template that nothing uses', False, '101')
            write('sources/one/part.kpp', PART % '1' + UNUSED + '// a comment\n')
            build('a comment below the code', False, '101')
            write('sources/one/part.kpp', PART % '1')
            build('the three gone again', False, '101')
            os.remove(executable('one'))
            build('the executable gone', True, '101')

            write('sources/one/part.kpp', PART % 'missing()')
            build('a link that fails', None)
            write('sources/one/part.kpp', PART % 'missing()' + '// a comment\n')
            build('the failed link again', None)
            write('sources/one/part.kpp', PART % '1')
            build('its error gone', True, '101')

            write('c/numbers.c', '#include "numbers.h"\nint number(void) { return 200; }\n')
            write('sources/one/part.kpp', PART % 'nothing')
            build('an edit of the library, and an error in the program', None)
            write('sources/one/part.kpp', PART % '1')
            build('the error gone: the library is new', True, '201')
            build('the other program, whose library that build made', True, '201', 'two')
            build('the other program again', False, '201', 'two')

            build('another link in between', True, '201', 'one', '--keep-symbol', 'number')
            write('sources/one/part.kpp', PART % '1')
            build('its own link again', True, '201')
            write('sources/one/part.kpp', PART % '1')
            build('and that one stays', False, '201')
        finally:
            subprocess.run([kpp, '--stop-all-servers'], cwd=work, env=environment, stdin=subprocess.DEVNULL, capture_output=True)
    for failure in failures:
        print('FAIL ' + failure)
    if not failures:
        print("project links: a build links when what its last link took changed, and else leaves the executable as it is")
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
