#!/usr/bin/env python3
# Several kpp at once in one project (docs/build.md, "How build.kpp runs"), as an editor that builds two targets starts them:
# each describes the project with its own settings and builds what these say, whatever the others write meanwhile.
# - one round after the other, some kpp with a setting each, which names the target: each finds its own;
# - the last description made is kept for the settings it was made with alone.
# usage: python3 compiler/tests/projects_at_once.py [KPP]   (a POSIX host; KPP: compiler/build/kpp without one)
import os
import subprocess
import sys
import tempfile

BUILD = """void build(Project& project)
{
  project.executable("made" + project.setting("which", "none"), {"sources"});
}
"""
MAIN = """i32 main() { return 0; }
"""
AT_ONCE, ROUNDS = 6, 4


def main():
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build', 'kpp'))
    failures = []
    with tempfile.TemporaryDirectory() as folder:
        project, temporary = os.path.join(folder, 'project'), os.path.join(folder, 'tmp')
        for directory in ('project/sources', 'tmp'):
            os.makedirs(os.path.join(folder, directory))
        environment = dict(os.environ, TMPDIR=temporary)
        for name, text in (('build.kpp', BUILD), ('sources/main.kpp', MAIN)):
            with open(os.path.join(project, name), 'w') as file:
                file.write(text)

        def start(which):
            return subprocess.Popen([kpp, '--no-server', '--check', '--set', 'which=' + which, 'made' + which], cwd=project,
                                    env=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

        def ended(which, process, when):
            said = process.communicate(timeout=300)[0]
            if process.returncode != 0 or 'checked made' + which not in said:
                failures.append(f'{when}, which={which}: exit {process.returncode}: {said.strip()}')

        ended('first', start('first'), 'alone')
        for number in range(ROUNDS):
            # (settings that no round had before: each kpp makes a description)
            names = [f'{number}x{i}' for i in range(AT_ONCE)]
            for which, process in [(which, start(which)) for which in names]:
                ended(which, process, f'round {number}')
            for which in names:
                ended(which, start(which), f'after round {number}')
        left = [name for name in os.listdir(os.path.join(project, 'build', 'kpp')) if name.endswith(('.tmp', '.lock'))]
        if left:
            failures.append(f'left in build/kpp: {left}')
    for failure in failures:
        print('FAIL ' + failure)
    print(f'{len(failures)} failures' if failures else f'{ROUNDS} rounds of {AT_ONCE} kpp at once: each built what its settings say')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
