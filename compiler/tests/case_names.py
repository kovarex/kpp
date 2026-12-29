#!/usr/bin/env python3
"""case_names.py [KPP]: two C++ files whose paths differ only in the case of letters are an error of a conversion, which names both and
writes nothing. The converter finds a file by its path in lower case, as Windows does, and left one of the two out without a word. No
checkout on Windows holds both, so they are no case of cppinput's: this makes them."""
import os, subprocess, sys, tempfile

TESTS = os.path.dirname(os.path.abspath(__file__))
KPP = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.join(TESTS, '..', 'build', 'kpp.exe' if os.name == 'nt' else 'kpp')
failed = 0


def convert(what, files, links, *wanted):
    """Converts files (path: text) and links (path: the file that it names); the errors that it gives name wanted, or it gives none."""
    global failed
    with tempfile.TemporaryDirectory(prefix='kpp-case-') as work:
        for path, text in files.items():
            os.makedirs(os.path.dirname(os.path.join(work, 'in', path)), exist_ok=True)
            with open(os.path.join(work, 'in', path), 'w', newline='\n') as f:
                f.write(text)
        for path, target in links.items():
            os.symlink(target, os.path.join(work, 'in', path))
        run = subprocess.run([KPP, '--no-std', '--quiet', '--convert', os.path.join(work, 'out'), os.path.join(work, 'in')], capture_output=True, text=True)
        told = [line for line in run.stderr.splitlines() if 'error:' in line]
        written = sorted(f for _, _, names in os.walk(os.path.join(work, 'out')) for f in names if f.endswith('.kpp'))
    right = len(told) == 1 and all(name in told[0] for name in wanted) and run.returncode != 0 and not written if wanted else not told and run.returncode == 0 and written
    if not right:
        failed += 1
        print(f'FAIL case names: {what}: exit {run.returncode}, it wrote {written} and said {run.stderr.strip()[:600]!r}')


one, two = 'int one()\n{\n  return 1;\n}\n', 'int two()\n{\n  return 2;\n}\n'
convert('two files', {'Same.cpp': one, 'same.cpp': two}, {}, 'in/Same.cpp', 'in/same.cpp', 'rename one')
convert('two directories', {'Util/a.cpp': one, 'util/a.cpp': two}, {}, 'in/Util/a.cpp', 'in/util/a.cpp', 'rename one')
convert('a link to the file of the other name', {'same.cpp': one}, {'Same.cpp': 'same.cpp'})
convert('two names', {'same.cpp': one, 'other.cpp': two}, {})
if not failed:
    print('ok   case names: two files whose paths differ only in the case of letters')
sys.exit(failed != 0)
