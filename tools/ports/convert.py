"""Converts a port of a C library to kpp: its src/ made from upstream's C (upstream/) by its recipe (convert/), as
programs/factorio/convert.cmd converts the game's C libraries (docs/library-registry.md, decision 6; tools/ports/README.md).
The library is converted by C's rules (kpp --convert --c-sources) for each platform its build.kpp's targets() names,
Windows, Linux and FreeBSD, the conversions made one text by config::platform (--convert-merge-platform, then
--convert-merge), which must be each platform's own conversion there (check-merge.py); then the passes: each literal 0
that is a pointer written nullptr (fix-null.py) and each name the unused checks report kept with [[maybe_unused]]
(tools/unused/fix.py), from builds for each target; and the result checked, debug and release, for each target.

    python tools/ports/convert.py PORT [--kpp KPP] [--target TARGET[=CLANG]]... [--use NAME=DIR]... [--check | --out DIR]
                                  [--work DIR]

PORT is the port's directory:
  build.kpp            the library's name, its targets() and its converter (the kpp version that made src/); a root()
                       besides src/ holds kpp code of the port's own, built with src/ by the passes and the checks
  upstream/upstream.json
                       "directory", the directory below upstream/ that holds upstream's files, and "files", their
                       SHA-256s: every file there must be listed and unchanged (the port's edits are the recipe's)
  convert/             the recipe, the files programs/factorio/c-libraries/NAME/ holds for one of the game's libraries
                       (tools/ports/README.md, "The recipe"): defines.txt, undefined.txt,
                       interface.txt, includes.txt, inputs.txt, uses.txt, sources.txt, source-edits.txt...; a
                       defines-PLATFORM.txt adds that platform's defines (their names leave undefined.txt there)
  convert/generated/   the files upstream's C build makes before it compiles (a configure step's headers, a script's
                       tables), at their paths below upstream's directory: the conversion reads them beside upstream's
                       files; convert/generated-PLATFORM/ holds one platform's (each file in one of the two, and
                       never one of upstream's: a change to upstream's file is source-edits.txt's), which may differ
                       from another platform's only in the macros #if lines test, as the merge makes the conversions
                       one text where their #if branches differ
  convert/tests/       upstream's tests, converted with the library's sources into PORT/tests/converted/: its files are
                       read after convert/'s of their names, as their lines added (sources.txt the tests' files, the
                       library's sources.txt needed then; source-edits.txt, private-names.txt... the tests' own), its
                       generated/ and generated-PLATFORM/ beside convert/'s; tests/converted/ takes the files that the
                       library's conversion does not write (each in a folder of the tests' own), and its passes and
                       checks build src/ and them as one program, as kpp --test builds a port and its tests
The recipe's paths name the files where convert.cmd finds them: upstream's below libraries/NAME/, and each library
uses.txt names below libraries/USED/, the C headers of its port's include/. That port is --use USED=DIR, else
PORT/../kpp-USED: its src/ gives the names the conversion writes qualified (USED::name) and joins the passes' builds,
with the ports its build.kpp use()s.

Writes PORT/src/ (its .kpp files replaced: src/ is the conversion's, never edited by hand), with convert/tests/ also
PORT/tests/converted/, and this kpp's version into build.kpp's converter. --check writes nothing and ends with exit code 1
when src/ (or tests/converted/) is not, byte for byte, what the recipe gives; --out DIR writes the result into DIR
instead (with converted tests, into DIR/src/ and DIR/tests/converted/).

--target TARGET[=CLANG], again for each: the kpp targets the passes and the checks build for, KPP_CLANG=CLANG for that
target's builds when given (windows-gnu on a host that is not Windows: llvm-mingw's clang). Without it, each platform of
build.kpp's targets() as this host builds for it: windows (windows-gnu elsewhere, with llvm-mingw's clang from MINGW, its
root, or kpp's build/llvm-mingw-linux), linux and freebsd (on another host, kpp's sysroots beside it). Each platform's
own code is checked only by a build for it, so a conversion whose passes left one out may differ from one with it: a
port's README says which targets made its src/.

--work DIR keeps the conversion's files there (each platform's conversion and log, CONVERSION.md, the passes' outputs);
without it they go in a temporary directory, kept only when the conversion fails.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPOSITORY = os.path.dirname(os.path.dirname(HERE))
PLATFORMS = ('windows', 'linux', 'freebsd')  # the converter's platforms, in convert.cmd's order
NAMES = {'windows': 'Windows', 'linux': 'Linux', 'freebsd': 'FreeBSD'}
# The recipe's generated files (generated()): every platform's, and one platform's.
GENERATED = re.compile(r'generated(-(%s))?' % '|'.join(PLATFORMS))
# The unused checks' errors, which the unused pass keeps (tools/unused/fix.py's): a build before it fails with them alone.
UNUSED = re.compile(r': error: the (?:local \S+ is (?:never used|assigned but never read)|parameter \S+ of .* is never used|'
                    r'private field \S+ of .* is never used|lambda captures \S+ and never uses it)')


class Failure(Exception):
    pass


def fail(message):
    raise Failure(message)


def listed(path):
    """A recipe list's lines, without comments (#) and empty lines; none when the file does not exist."""
    if not os.path.isfile(path):
        return []
    with open(path, encoding='utf-8', errors='surrogateescape') as f:
        return [l.strip() for l in f if l.strip() and not l.strip().startswith('#')]


def counted(n, what):
    return '%d %s%s' % (n, what, '' if n == 1 else 's')


def sha256(path):
    with open(path, 'rb') as f:
        return hashlib.sha256(f.read()).hexdigest()


def files_below(root, extension=None):
    """{relative path with /: full path} of the files below root (those ending with extension, when given)."""
    found = {}
    for directory, _, names in os.walk(root):
        for name in names:
            if extension is None or name.endswith(extension):
                full = os.path.join(directory, name)
                found[os.path.relpath(full, root).replace(os.sep, '/')] = full
    return found


class Port:
    """A port's directory as its build.kpp describes it (a regular expression's reading: a build.kpp that computes
    these is not read)."""

    def __init__(self, directory):
        self.directory = os.path.abspath(directory)
        self.build = os.path.join(self.directory, 'build.kpp')
        if not os.path.isfile(self.build):
            fail('%s: no build.kpp (a port is a library project)' % self.directory)
        with open(self.build, encoding='utf-8') as f:
            text = f.read()
        names = re.findall(r'\.library\(\s*"([^"]*)"\s*\)', text)
        if len(names) != 1:
            fail('%s: %s project.library("NAME") (a port describes one library)' % (self.build, 'no' if not names else 'more than one'))
        self.name = names[0]
        targets = re.search(r'\.targets\(\s*\{([^}]*)\}\s*\)', text)
        platforms = [p.lower() for p in re.findall(r'Platform::(\w+)', targets.group(1))] if targets else list(PLATFORMS)
        for p in platforms:
            if p not in PLATFORMS:
                fail('%s: targets() names Platform::%s, which kpp\'s converter has no conversion for (Windows, Linux, FreeBSD)' % (self.build, p))
        self.platforms = [p for p in PLATFORMS if p in platforms]
        self.uses = re.findall(r'\.use\(\s*"([^"]+)"', text)
        converter = re.search(r'\.converter\s*=\s*"([^"]*)"\s*;', text)
        self.converter = converter.group(1) if converter else None
        self.src = os.path.join(self.directory, 'src')
        # (kpp code of the port's own, which the conversion calls: the folders of build.kpp's other root()s)
        self.own = [os.path.join(self.directory, r) for r in re.findall(r'\.root\(\s*"([^"]*)"\s*\)', text) if r != 'src']
        self.include = os.path.join(self.directory, 'include')
        # (the library's tests converted from upstream's C: convert/tests/'s recipe writes tests/converted/)
        self.tests_recipe = os.path.join(self.directory, 'convert', 'tests')
        self.has_tests = os.path.isdir(self.tests_recipe)
        self.tests = os.path.join(self.directory, 'tests', 'converted')


def upstream(port):
    """The directory of upstream's files, each checked against upstream.json's SHA-256s."""
    path = os.path.join(port.directory, 'upstream', 'upstream.json')
    if not os.path.isfile(path):
        fail('%s: no upstream/upstream.json (upstream\'s release: its directory below upstream/ and its files\' SHA-256s)' % port.directory)
    with open(path, encoding='utf-8') as f:
        meta = json.load(f)
    if not meta.get('directory'):
        fail('%s: no "directory" (the directory below upstream/ that holds upstream\'s files)' % path)
    root = os.path.join(port.directory, 'upstream', meta['directory'])
    if not os.path.isdir(root):
        fail('%s: its "directory" %s is not there' % (path, root))
    files = meta.get('files')
    if not isinstance(files, dict) or not files:
        fail('%s: no "files" (each of upstream\'s files there and its SHA-256)' % path)
    present = files_below(root)
    for name in sorted(set(present) | set(files)):
        if name not in files:
            fail('%s: %s is not upstream\'s (upstream.json does not list it): the port\'s changes are its recipe\'s '
                 '(convert/source-edits.txt)' % (root, name))
        if name not in present:
            fail('%s: upstream.json lists %s, which is not there' % (root, name))
        if not isinstance(files[name], str) or sha256(present[name]) != files[name].lower():
            fail('%s/%s is not upstream\'s file (its SHA-256 is not upstream.json\'s): the port\'s changes are its recipe\'s '
                 '(convert/source-edits.txt)' % (root, name))
    return root


def used_ports(port, given):
    """The ports the conversion and its builds need: uses.txt's, and those their build.kpp use()s, each from --use or
    beside PORT (kpp-NAME), in the order found."""
    found = []

    def find(name, by):
        if any(p.name == name for p in found):
            return
        directory = given.get(name, os.path.join(os.path.dirname(port.directory), 'kpp-' + name))
        if not os.path.isdir(directory):
            fail('%s uses %s, whose port is not at %s: give it with --use %s=DIR' % (by, name, directory, name))
        used = Port(directory)
        if used.name != name:
            fail('%s: its build.kpp describes %s, not %s' % (directory, used.name, name))
        if not os.path.isdir(used.src):
            fail('%s: no src/ (its converted kpp)' % directory)
        found.append(used)
        for further in used.uses:
            find(further, used.build)

    for name in listed(os.path.join(port.directory, 'convert', 'uses.txt')):
        find(name, os.path.join(port.directory, 'convert', 'uses.txt'))
    for name in port.uses:
        find(name, port.build)
    return found


def recipe(port, work, platform, tests=False):
    """The recipe as one platform's conversion reads it, in WORK/cfg-PLATFORM: defines-PLATFORM.txt's defines added
    and their names taken out of undefined.txt, the other platforms' left out, and on a host that is not Windows the
    path lists' backslashes written / (not the texts of source-edits.txt and of system-macros-PLATFORM.txt's macros,
    nor the defines' values). The generated files are not the converter's recipe (generated()). With tests, the tests'
    conversion's, in WORK/cfg-tests-PLATFORM: each file of convert/tests/ added after convert/'s of its name."""
    convert = os.path.join(port.directory, 'convert')
    cfg = os.path.join(work, ('cfg-tests-' if tests else 'cfg-') + platform)
    shutil.copytree(convert, cfg, ignore=lambda directory, names:
                    [n for n in names if directory == convert and (GENERATED.fullmatch(n) or n == 'tests')])
    if tests:
        for name in sorted(os.listdir(port.tests_recipe)):
            added = os.path.join(port.tests_recipe, name)
            if GENERATED.fullmatch(name) or not os.path.isfile(added):
                continue
            path = os.path.join(cfg, name)
            text = b''
            if os.path.isfile(path):
                with open(path, 'rb') as f:
                    text = f.read()
            if text and not text.endswith(b'\n'):
                text += b'\n'
            with open(added, 'rb') as f:
                text += f.read()
            with open(path, 'wb') as f:
                f.write(text)
    if os.sep != '\\':
        for name in os.listdir(cfg):
            path = os.path.join(cfg, name)
            if name.endswith('.txt') and name != 'source-edits.txt' and not name.startswith(('defines', 'system-macros-')):
                with open(path, 'rb') as f:
                    text = f.read()
                with open(path, 'wb') as f:
                    f.write(text.replace(b'\\', b'/'))
    own = os.path.join(cfg, 'defines-%s.txt' % platform)
    if os.path.isfile(own):
        defines = os.path.join(cfg, 'defines.txt')
        text = b''
        if os.path.isfile(defines):
            with open(defines, 'rb') as f:
                text = f.read()
        if text and not text.endswith(b'\n'):
            text += b'\n'
        with open(own, 'rb') as f:
            text += f.read()
        with open(defines, 'wb') as f:
            f.write(text)
        names = {l.split('=')[0].strip() for l in listed(own)}
        undefined = os.path.join(cfg, 'undefined.txt')
        if os.path.isfile(undefined):
            with open(undefined, 'rb') as f:
                lines = f.read().split(b'\n')
            with open(undefined, 'wb') as f:
                f.write(b'\n'.join(l for l in lines if l.rstrip(b'\r').strip().decode('utf-8', 'replace') not in names))
    for name in os.listdir(cfg):
        if re.fullmatch(r'defines-.+\.txt', name):
            os.remove(os.path.join(cfg, name))
    return cfg


def generated(port, platform=None, tests=False):
    """The files convert/generated/ holds, every platform's, or with platform convert/generated-PLATFORM/'s (with tests,
    convert/tests/generated/'s and generated-PLATFORM/'s, which the tests' conversion reads besides those): {path below
    upstream's directory, with /: full path}."""
    directory = os.path.join(port.tests_recipe if tests else os.path.join(port.directory, 'convert'),
                             'generated' + ('-' + platform if platform else ''))
    return files_below(directory) if os.path.isdir(directory) else {}


def place(files, library, what):
    """Files (generated()'s) into library, the conversion's copy of upstream's directory, at their paths: none of them
    a file that is there already, upstream's or, for one platform's, generated/'s."""
    for name, full in sorted(files.items()):
        target = os.path.join(library, *name.split('/'))
        if os.path.exists(target):
            fail('%s: the conversion has %s already (%s): a generated file is one that upstream\'s files do not hold '
                 '(a change to one of them is convert/source-edits.txt\'s), in generated/ or in one platform\'s '
                 'generated-PLATFORM/' % (full, name, what))
        os.makedirs(os.path.dirname(target), exist_ok=True)
        shutil.copyfile(full, target)


def run(command, log, env=None):
    """Runs command in the work directory (where no build.kpp makes kpp build a project: the passes' builds name their
    sources with --library-root alone), its output into log; its exit code."""
    with open(log, 'wb') as f:
        return subprocess.run(command, stdout=f, stderr=subprocess.STDOUT, env=env, cwd=os.path.dirname(log)).returncode


def project_around(directory):
    """The directory of the build.kpp at or above directory, which kpp would build: None when there is none."""
    while True:
        if os.path.isfile(os.path.join(directory, 'build.kpp')):
            return directory
        parent = os.path.dirname(directory)
        if parent == directory:
            return None
        directory = parent


def other_errors(log):
    """The errors in a build's output that are not the unused checks' (nor the count of errors that ends a build)."""
    with open(log, encoding='utf-8', errors='replace') as f:
        lines = [l.rstrip('\r\n') for l in f]
    return [l for l in lines if re.search(r'(^|: )error: ', l) and not UNUSED.search(l) and not re.match(r'error: \d+ error\(s\) ', l)]


def tail(log, lines=30, match=None):
    with open(log, encoding='utf-8', errors='replace') as f:
        text = [l.rstrip('\r\n') for l in f]
    if match:
        text = [l for l in text if match in l]
        return '\n'.join(text[:lines])
    return '\n'.join(text[-lines:])


class Target:
    def __init__(self, name, clang=None):
        self.name = name
        # (a path made absolute: kpp runs in the work directory; a bare name is found on PATH)
        self.clang = os.path.abspath(clang) if clang and (os.sep in clang or '/' in clang) else clang

    def __str__(self):
        return self.name

    def env(self):
        if not self.clang:
            return None
        env = dict(os.environ)
        env['KPP_CLANG'] = self.clang
        return env


def default_targets(port):
    host = 'windows' if sys.platform.startswith('win') else 'freebsd' if sys.platform.startswith('freebsd') else \
           'linux' if sys.platform.startswith('linux') else sys.platform
    targets = []
    for platform in port.platforms:
        if platform != 'windows' or host == 'windows':
            targets.append(Target(platform))
            continue
        exe = '.exe' if os.sep == '\\' else ''
        candidates = []
        if os.environ.get('MINGW'):
            candidates.append(os.path.join(os.environ['MINGW'], 'bin', 'clang' + exe))
        candidates.append(os.path.join(REPOSITORY, 'build', 'llvm-mingw-linux', 'bin', 'clang' + exe))
        clang = next((c for c in candidates if os.path.isfile(c)), None)
        if not clang:
            fail('the passes build for Windows with windows-gnu here, which needs llvm-mingw (%s): set MINGW to its root, '
                 'give --target windows-gnu=CLANG, or give the targets with --target (a platform left out is unchecked)'
                 % ' or '.join(candidates))
        targets.append(Target('windows-gnu', clang))
    return targets


def kpp_version(kpp, work):
    out = subprocess.run([kpp, '--version'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=work).stdout.decode('utf-8', 'replace')
    m = re.match(r'kpp (\S+?),', out)
    if not m:
        fail('%s --version: not kpp (%s)' % (kpp, out.strip()[:200]))
    return m.group(1)


def convert(kpp, port, used, work, base, tests=False):
    """Each platform's conversion and their merges: WORK/final/libraries/NAME. A platform with generated files of its
    own (convert/generated-PLATFORM/) converts from a copy of base with them, WORK/base-PLATFORM. With tests, the
    tests' conversion, the library's sources and the tests' (recipe(), generated()) converted together, in the same
    places with tests- before their names: WORK/tests-final/libraries/NAME."""
    uses = []
    for u in used:
        uses += ['--convert-library', u.name, u.src]
    prefix = 'tests-' if tests else ''
    what = ' of its tests' if tests else ''
    errors = {}
    for platform in port.platforms:
        cfg = recipe(port, work, platform, tests)
        own = generated(port, platform)
        own_tests = generated(port, platform, True) if tests else {}
        platform_base = base
        if own or own_tests:
            platform_base = os.path.join(work, prefix + 'base-' + platform)
            shutil.copytree(base, platform_base)
            place(own, os.path.join(platform_base, 'libraries', port.name), 'upstream\'s, or generated/\'s')
            place(own_tests, os.path.join(platform_base, 'libraries', port.name), 'upstream\'s, or the library\'s generated files')
        libraries = os.path.join(platform_base, 'libraries')
        sources = [os.path.join(libraries, port.name)]
        if os.path.isfile(os.path.join(cfg, 'sources.txt')):
            sources = [os.path.join(libraries, port.name, s) for s in listed(os.path.join(cfg, 'sources.txt'))]
        inputs = [os.path.join(libraries, i) for i in listed(os.path.join(cfg, 'inputs.txt'))]
        command = [kpp, '--no-std', '--quiet', '--c-sources', '--convert-marks'] + uses + ['--overrides', cfg]
        # (clang's predefines for the platform and the game's defines beside them, as convert.cmd converts the game's C
        # libraries: --convert-game-defines)
        if platform != 'windows':
            command += ['--convert-platform', platform, '--convert-predefines', os.path.join(HERE, platform + '-predefines.txt'),
                        '--convert-game-defines']
        command += ['--convert', os.path.join(work, prefix + platform), '--convert-base', platform_base, '--ext', '.c,.h,.hpp'] + sources + inputs
        log = os.path.join(work, prefix + platform + '.txt')
        code = run(command, log)
        errors[platform] = tail(log, 10, 'error:')
        if code != 0 or errors[platform]:
            fail('%s: the %s conversion%s failed (exit code %d; %s):\n%s' % (port.name, NAMES[platform], what, code, log, errors[platform] or tail(log)))
    merged = os.path.join(work, prefix + port.platforms[0])
    posix = [p for p in ('linux', 'freebsd') if p in port.platforms]
    if len(posix) == 2:
        merged = os.path.join(work, prefix + 'linux-freebsd')
        log = os.path.join(work, prefix + 'linux-freebsd.log')
        if run([kpp, '--convert-merge-platform', os.path.join(work, prefix + 'linux'), os.path.join(work, prefix + 'freebsd'), merged, 'Linux', 'FreeBSD'], log):
            fail('%s: Linux\'s and FreeBSD\'s conversions%s not merged (%s):\n%s' % (port.name, what, log, tail(log)))
    elif posix:
        merged = os.path.join(work, prefix + posix[0])
    if 'windows' in port.platforms and posix:
        both = os.path.join(work, prefix + 'platforms')
        log = os.path.join(work, prefix + 'platforms.log')
        if run([kpp, '--convert-merge-platform', os.path.join(work, prefix + 'windows'), merged, both, 'Windows', ','.join(NAMES[p] for p in posix)], log):
            fail('%s: Windows\' conversion%s not merged with the others (%s):\n%s' % (port.name, what, log, tail(log)))
        merged = both
    final = os.path.join(work, prefix + 'final')
    log = os.path.join(work, prefix + 'final.log')
    if run([kpp, '--convert-merge', merged, merged, final], log):
        fail('%s: the conversion\'s marks not taken out%s (--convert-merge, %s):\n%s' % (port.name, what, log, tail(log)))
    result = os.path.join(final, 'libraries', port.name)
    if not files_below(result, '.kpp'):
        fail('%s: the conversion%s wrote no .kpp file (%s)' % (port.name, what, result))
    checks = {p: subprocess.Popen([sys.executable, '-I', os.path.join(HERE, 'check-merge.py'), final, os.path.join(work, prefix + p), NAMES[p]],
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT) for p in port.platforms}
    wrong = []
    for check in checks.values():
        differences = check.communicate()[0].decode('utf-8', 'replace').strip()
        if check.returncode:
            wrong.append(differences)
    if wrong:
        fail('%s: the conversions%s made one text are not each platform\'s own, a fault of kpp\'s merge (check-merge.py):\n%s' % (
            port.name, what, '\n'.join(wrong)))
    return result


def tests_of(port, library, both):
    """The tests' files of the tests' conversion both: those the library's conversion (library) does not write, each
    in a directory of the tests' own (a directory's c-imports.kpp is one file, its C imports)."""
    made, own = files_below(both, '.kpp'), files_below(library, '.kpp')
    directories = {os.path.dirname(name) for name in own}
    tests = {}
    for name, full in made.items():
        if name in own:
            continue
        if os.path.dirname(name) in directories:
            fail('%s: the tests\' file %s is in a directory of the library\'s (%s), which converted tests do not share: a '
                 'directory\'s c-imports.kpp is its C imports' % (port.name, name, os.path.dirname(name) or '.'))
        tests[name] = full
    if not tests:
        fail('%s: the conversion of its tests wrote no file the library\'s does not (convert/tests/sources.txt lists the '
             'tests\' files)' % port.name)
    return tests


def library_roots(port, src):
    """kpp's arguments for the port's library: src (its src/, or the conversion's copy) and the port's own kpp code."""
    return [argument for root in [src] + port.own for argument in ('--library-root', port.name, root)]


def passes(kpp, port, used, work, targets, roots, fixed, tests=False):
    """The nullptr and unused passes over fixed (WORK/src, the conversion's copy, or with tests WORK/tests, its tests'),
    from builds of roots (kpp's arguments: the library's root, or with tests its root and its tests' as one program, as
    `kpp --test` builds them), then their checks; with tests, their logs have tests- before their names. Their
    reports."""
    prefix = 'tests-' if tests else ''
    what = ' of its tests' if tests else ''
    roots = list(roots)
    for u in used:
        roots += library_roots(u, u.src)

    def build(target, options, log):
        return run([kpp, '--target', target.name, '--ext', '.kpp'] + options + roots, log, target.env())

    def before_unused(target, options, log, purpose):
        # (a build before the unused pass fails with the names it keeps: any other error, or a failure with no error
        # line, ends the conversion)
        if build(target, options, log) and (other_errors(log) or not tail(log, 1, ': error: the ')):
            fail('%s: the %s build%s for %s failed (%s):\n%s' % (port.name, target, what, purpose, log, '\n'.join(other_errors(log)[:20]) or tail(log)))

    null = os.path.join(work, prefix + 'null.txt')
    with open(null, 'wb') as out:
        for t in targets:
            log = os.path.join(work, prefix + 'null-%s.txt' % t)
            before_unused(t, ['--zero-null-warnings', '--diagnostic-columns', '--errors', '0', '--emit-llvm', os.path.join(work, prefix + 'null-%s.ll' % t)], log,
                          'the nullptr pass')
            with open(log, 'rb') as f:
                out.write(f.read())
    nulls = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'fix-null.py'), null, fixed], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    report = [nulls.stdout.decode('utf-8', 'replace').strip()]
    if nulls.returncode:
        fail('%s: the nullptr pass%s failed:\n%s' % (port.name, what, report[0]))
    logs = []
    for config in ('debug', 'release'):
        for t in targets:
            logs.append(os.path.join(work, prefix + 'unused-%s-%s.txt' % (t, config)))
            before_unused(t, ['--unused-checks', '--diagnostic-columns', '--errors', '0', '--check'] + (['--release'] if config == 'release' else []),
                          logs[-1], 'the unused pass (%s)' % config)
    kept = subprocess.run([sys.executable, '-I', os.path.join(REPOSITORY, 'tools', 'unused', 'fix.py'), fixed] + logs, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT)
    text = kept.stdout.decode('utf-8', 'replace').strip()
    report.append(text.splitlines()[-1] if text else '')
    if kept.returncode:
        fail('%s: the unused pass%s failed:\n%s' % (port.name, what, text))
    for config in ('debug', 'release'):
        for t in targets:
            log = os.path.join(work, prefix + 'check-%s-%s.txt' % (t, config))
            if build(t, ['--unused-checks', '--errors', '0', '--check'] + (['--release'] if config == 'release' else []), log):
                fail('%s: the %s %s check%s fails (%s):\n%s' % (port.name, t, config, what, log, tail(log, 20, 'error') or tail(log)))
    return report


def convert_tests(kpp, port, used, work, base, library, src, targets):
    """The tests' conversion (convert/tests/'s recipe, convert()), with the library's sources: the files it writes
    that the library's conversion (library) does not, into WORK/tests; then the passes over them, from builds of src
    and them as one program. The passes' reports."""
    tests_base = base
    common = generated(port, None, True)
    if common:
        tests_base = os.path.join(work, 'tests-base')
        shutil.copytree(base, tests_base)
        place(common, os.path.join(tests_base, 'libraries', port.name), 'upstream\'s, or the library\'s generated files')
    both = convert(kpp, port, used, work, tests_base, True)
    tests = os.path.join(work, 'tests')
    for name, full in tests_of(port, library, both).items():
        target = os.path.join(tests, *name.split('/'))
        os.makedirs(os.path.dirname(target), exist_ok=True)
        shutil.copyfile(full, target)
    return passes(kpp, port, used, work, targets, [src] + port.own + [tests], tests, True)


def compare(made, src, label='src/'):
    """The differences between the conversion's .kpp files and src/'s (or, with label, another directory's), one line
    each."""
    a, b = files_below(made, '.kpp'), files_below(src, '.kpp') if os.path.isdir(src) else {}
    out = []
    for name in sorted(set(a) | set(b)):
        if name not in b:
            out.append('the conversion writes %s, which %s has not' % (name, label))
        elif name not in a:
            out.append('%s%s is not the conversion\'s' % (label, name))
        else:
            with open(a[name], 'rb') as f:
                x = f.read().split(b'\n')
            with open(b[name], 'rb') as f:
                y = f.read().split(b'\n')
            if x != y:
                line = next((i for i, (p, q) in enumerate(zip(x, y)) if p != q), min(len(x), len(y)))
                out.append('%s%s differs from the conversion from its line %d' % (label, name, line + 1))
    return out


def write(made, destination):
    """made's .kpp files into destination, its .kpp files replaced."""
    for old in files_below(destination, '.kpp').values() if os.path.isdir(destination) else []:
        os.remove(old)
    for name, full in files_below(made, '.kpp').items():
        target = os.path.join(destination, *name.split('/'))
        os.makedirs(os.path.dirname(target), exist_ok=True)
        shutil.copyfile(full, target)


def main():
    parser = argparse.ArgumentParser(description='Converts a kpp port of a C library: its src/ from upstream/ by convert/ (tools/ports/README.md).')
    parser.add_argument('port', help='the port\'s directory')
    parser.add_argument('--kpp', help='the kpp that converts (default: KPP, else this repository\'s compiler/build/kpp, else kpp on PATH)')
    parser.add_argument('--target', action='append', default=[], metavar='TARGET[=CLANG]', help='a target the passes and checks build for')
    parser.add_argument('--use', action='append', default=[], metavar='NAME=DIR', help='the port of a library the recipe uses')
    parser.add_argument('--check', action='store_true', help='write nothing: exit code 1 when src/ (or tests/converted/) is not the recipe\'s output')
    parser.add_argument('--out', help='write the result into this directory instead of src/ (a port with converted tests: into its src/ and tests/converted/)')
    parser.add_argument('--work', help='keep the conversion\'s files in this directory')
    args = parser.parse_args()
    if args.check and args.out:
        parser.error('--check and --out: one or the other')
    if args.out and os.path.exists(args.out) and (not os.path.isdir(args.out) or os.listdir(args.out)):
        parser.error('--out %s: give a new directory, or an empty one' % args.out)
    exe = '.exe' if os.sep == '\\' else ''
    kpp = args.kpp or os.environ.get('KPP') or next((k for k in [os.path.join(REPOSITORY, 'compiler', 'build', 'kpp' + exe)] if os.path.isfile(k)), None) \
          or shutil.which('kpp')
    if not kpp:
        parser.error('no kpp: give --kpp')
    kpp = os.path.abspath(kpp)
    given = {}
    for u in args.use:
        name, _, directory = u.partition('=')
        if not name or not directory:
            parser.error('--use %s: NAME=DIR' % u)
        given[name] = os.path.abspath(directory)
    work = os.path.abspath(args.work) if args.work else tempfile.mkdtemp(prefix='kpp-port-')
    try:
        port = Port(args.port)
        targets = [Target(*(t.split('=', 1))) for t in args.target] if args.target else default_targets(port)
        if port.has_tests and not os.path.isfile(os.path.join(port.directory, 'convert', 'sources.txt')):
            fail('%s: its tests\' conversion (convert/tests/) needs convert/sources.txt, the library\'s sources: without it the '
                 'library\'s conversion converts every file of upstream\'s, the tests\' among them' % port.name)
        root = upstream(port)
        used = used_ports(port, given)
        project = project_around(work)
        if project:
            fail('the work directory %s is in the kpp project %s, which kpp would build: give --work a directory outside it' % (work, project))
        if args.work:
            # (a directory of this script's: one that holds anything else is not emptied)
            if os.path.isdir(work) and os.listdir(work) and not os.path.isfile(os.path.join(work, '.kpp-port-work')):
                fail('--work %s holds files of its own: give an empty directory, or a new one' % work)
            shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work, exist_ok=True)
        open(os.path.join(work, '.kpp-port-work'), 'w').close()
        version = kpp_version(kpp, work)
        base = os.path.join(work, 'base')
        shutil.copytree(root, os.path.join(base, 'libraries', port.name))
        place(generated(port), os.path.join(base, 'libraries', port.name), 'upstream\'s')
        for u in used:
            if os.path.isdir(u.include):
                shutil.copytree(u.include, os.path.join(base, 'libraries', u.name))
        result = convert(kpp, port, used, work, base)
        src = os.path.join(work, 'src')
        write(result, src)
        report = passes(kpp, port, used, work, targets, library_roots(port, src), src)
        count = len(files_below(src, '.kpp'))
        platforms = ', '.join(NAMES[p] for p in port.platforms)
        print('%s: %s, converted for %s by kpp %s; %s; %s; checked for %s, debug and release' % (
            port.name, counted(count, 'file'), platforms, version, report[0], report[1], ', '.join(map(str, targets))))
        tests = None
        if port.has_tests:
            report = convert_tests(kpp, port, used, work, base, result, src, targets)
            tests = os.path.join(work, 'tests')
            print('%s: its tests, %s, converted for %s with the library\'s sources; %s; %s; checked with src/ for %s, debug and release' % (
                port.name, counted(len(files_below(tests, '.kpp')), 'file'), platforms, report[0], report[1], ', '.join(map(str, targets))))
        made = 'src/ and tests/converted/ are' if tests else 'src/ is'
        if args.check:
            differences = compare(src, port.src) + (compare(tests, port.tests, 'tests/converted/') if tests else [])
            converter = ' (build.kpp\'s converter: kpp %s)' % port.converter if port.converter and port.converter != version else ''
            if differences:
                print('%s: %s not the conversion of its recipe%s:\n  %s' % (port.name, made, converter, '\n  '.join(differences)))
                return 1
            print('%s: %s the conversion of its recipe, byte for byte' % (port.name, made))
            return 0
        if args.out:
            out = os.path.abspath(args.out)
            write(src, os.path.join(out, 'src') if tests else out)
            if tests:
                write(tests, os.path.join(out, 'tests', 'converted'))
            print('%s: written into %s' % (port.name, out))
            return 0
        differences = compare(src, port.src) + (compare(tests, port.tests, 'tests/converted/') if tests else [])
        write(src, port.src)
        if tests:
            write(tests, port.tests)
        if port.converter is None:
            print('%s: build.kpp names no converter: add `%s.converter = "%s";`' % (port.name, port.name, version))
        elif port.converter != version:
            with open(port.build, encoding='utf-8', newline='') as f:
                text = f.read()
            text = re.sub(r'(\.converter\s*=\s*")[^"]*(")', lambda m: m.group(1) + version + m.group(2), text, count=1)
            with open(port.build, 'w', encoding='utf-8', newline='') as f:
                f.write(text)
        print('%s: %s written, %s' % (port.name, 'src/ and tests/converted/' if tests else 'src/', counted(len(differences), 'file') + ' changed' if differences else 'as it was'))
        return 0
    except Failure as e:
        print('error: %s' % e)
        if not args.work and os.path.isdir(work) and set(os.listdir(work)) - {'.kpp-port-work'}:
            print('(the conversion\'s files are in %s)' % work)
            work = None
        return 1
    finally:
        if work and not args.work and os.path.isdir(work):
            shutil.rmtree(work, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
