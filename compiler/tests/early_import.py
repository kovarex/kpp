#!/usr/bin/env python3
"""early_import.py [KPP]: a large program's C import is made beside the lexing and the parsing of its own files (EarlyImport,
compiler/src/Driver/CImport.hpp): the one that its last build took, which a note in the import cache names. Whatever the note says, the
build has the import that the program and its headers ask for now. The program here is large by its comments."""
import os, re, shutil, subprocess, sys, tempfile

TESTS = os.path.dirname(os.path.abspath(__file__))
KPP = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.join(TESTS, '..', 'build', 'kpp.exe' if os.name == 'nt' else 'kpp')
EARLY, CACHED, READ = 'cached, parsed beside the program', 'cached', 'read'
work = tempfile.mkdtemp(prefix='kpp-early-')
temp, sources, include = (os.path.join(work, name) for name in ('tmp', 'src', 'inc'))
env = {**os.environ, 'TMPDIR': temp, 'TMP': temp, 'TEMP': temp}
failed = 0


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', newline='\n') as f:
        f.write(text)


def header(name, value):
    write(os.path.join(include, name + '.h'), f'#define {name.upper()} {value}\nstatic inline int {name}(int x) {{ return x + {name.upper()}; }}\n')


def program(*headers):
    text = ''.join(f'extern "C" import "{h}.h";\n' for h in headers) + 'extern "C" i32 puts(const char* text);\n'
    text += 'i32 main()\n{\n  char out[2] = {char(65 + ' + ' + '.join([f'{h}(0)' for h in headers] or ['0']) + '), 0};\n  puts(out);\n  return 0;\n}\n'
    write(os.path.join(sources, 'main.kpp'), text)


def notes():
    cache = os.path.join(temp, 'kpp-imports')
    return [os.path.join(cache, name) for name in (os.listdir(cache) if os.path.isdir(cache) else []) if name.endswith('.last')]


def step(what, how, prints, *options):
    """Builds and runs the program: how its import was made (None: it has none) and what it prints."""
    global failed
    exe = os.path.join(work, 'app.exe')
    built = subprocess.run([KPP, sources, '--no-std', '--modules', '2', '--cinclude', include, '--exe', exe, *options], env=env, capture_output=True, text=True)
    line = re.search(r'^imports: .* s(?: \((.*)\))?$', built.stdout, re.M)
    was = None if not line else line.group(1) or READ
    out = subprocess.run([exe], capture_output=True, text=True).stdout.strip() if built.returncode == 0 else built.stderr.strip()[:300]
    if (was, out) != (how, prints):
        failed += 1
        print(f'FAIL early import: {what}: the import was {was}, not {how}; the program printed {out!r}, not {prints!r}')


try:
    os.makedirs(temp)
    write(os.path.join(sources, 'large.kpp'), '// a line of a comment that makes the program a large one\n' * 160_000)
    header('one', 1)
    header('two', 2)
    program('one')
    step('the first build', READ, 'B')
    step('the second build', EARLY, 'B')
    header('one', 10)
    step('a header edited', READ, 'K')
    step('the build after a header edited', EARLY, 'K')
    program('one', 'two')
    step('one header more', READ, 'M')
    step('the build after one header more', EARLY, 'M')
    program('one')
    step('a header less, the note the last build\'s', CACHED, 'K')
    step('the build after a header less', EARLY, 'K')
    step('one thread', CACHED, 'K', '-j', '1')
    for text in ('', 'no such import', '../kpp-imports/', '0' * 16):
        for note in notes():
            write(note, text)
        step(f'a note that says {text!r}', CACHED, 'K')
        step(f'the build after a note that said {text!r}', EARLY, 'K')
    program()
    step('no import any more', None, 'A')
    program('one')
    step('the import again', EARLY, 'K')
    if len(notes()) != 1:
        failed += 1
        print(f'FAIL early import: {len(notes())} notes, not 1 for one program')
    write(os.path.join(sources, 'broken.kpp'), 'i32 broken( { return 1; }\n')
    built = subprocess.run([KPP, sources, '--no-std', '--cinclude', include, '--exe', os.path.join(work, 'app.exe')], env=env, capture_output=True, text=True)
    if built.returncode != 1 or 'broken.kpp:1' not in built.stderr:
        failed += 1
        print(f'FAIL early import: a file that does not parse: exit {built.returncode}, {built.stderr[:300]}')
    os.remove(os.path.join(sources, 'broken.kpp'))
    os.remove(os.path.join(sources, 'large.kpp'))
    for note in notes():
        os.remove(note)
    step('a small program', CACHED, 'K')
    if notes():
        failed += 1
        print('FAIL early import: a small program left a note')
finally:
    shutil.rmtree(work, ignore_errors=True)
if not failed:
    print('ok   early import: a large program\'s C headers, whatever its last build imported')
sys.exit(1 if failed else 0)
