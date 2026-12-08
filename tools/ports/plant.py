"""Plants bugs in a port's src/, one at a time, and counts those its differential harness catches (tools/ports/README.md,
"Planted bugs"): how much of the conversion the harness checks.

    python tools/ports/plant.py PORT COUNT SEED [--only N,...] [--timeout SECONDS] [--work DIR]

PORT is the port's directory; its harness is tests/harness/run.sh [OUT], which builds a C driver with upstream's C and
converted with the port, runs both and ends with exit code 0 when their outputs are the same bytes. run.sh reads KPP,
CC and its own variables from the environment (minizip's ZLIB, ...), as when run by hand; llvm-profdata and llvm-cov
are those beside CC's clang (KPP_CLANG's, else clang on PATH).

A bug changes one operator (< and <=, > and >=, == and !=, && and ||, + 1 into + 2, - 1 into - 2, ++ into --) on a line
of src/ that is the only line of its file with that text and whose text is that of a line of upstream's C that the
harness runs: run.sh is run once with CC building with clang's coverage, and llvm-cov counts each line of upstream's
.c files (upstream's DIR/NAME.c converted is src/DIR/NAME.kpp where src/ keeps upstream's directories, OpenSSL's
crypto/aes/aes_core.c, else src/NAME.kpp: zlib's, minizip's). SEED picks COUNT of those changes; the same SEED
picks the same ones while src/ and what the harness runs stay the same. The port is copied, and each bug planted in the
copy's src/ before its run.sh is run (the copy sits beside links to the port's neighbours, so that a path such as
PORT/../kpp-zlib resolves): a bug is caught when run.sh fails (outputs or exit codes differ) or runs past TIMEOUT
seconds (default: five times the first run's time, at least 60), it survives when run.sh passes, and it is counted
apart when kpp does not build the copy. --only N,... runs only those of the chosen bugs again (their numbers in the
output). It runs where run.sh does: Linux and FreeBSD.

Prints a line for each bug (its number, the result, FILE:LINE, the change and the line), then the counts. A bug that
survives is either one the harness does not reach or a change that cannot change what the library does (a test that
gives the same result either way, a bound that is never reached); a port's README says which.
"""
import argparse
import os
import random
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

OPERATORS = [(' < ', ' <= '), (' <= ', ' < '), (' > ', ' >= '), (' >= ', ' > '), (' == ', ' != '), (' != ', ' == '),
             (' + 1', ' + 2'), (' - 1', ' - 2'), (' && ', ' || '), (' || ', ' && '), ('++', '--')]


def fail(message):
    print('plant.py: ' + message, file=sys.stderr)
    sys.exit(2)


def normalized(line):
    return re.sub(r'\s+', ' ', line.strip())


def run_harness(script, out, cwd, env, timeout):
    """run.sh's exit code (None when it ran past timeout: its processes are killed) and its output."""
    process = subprocess.Popen(['bash', script, out], cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               start_new_session=True)
    try:
        output, _ = process.communicate(timeout=timeout)
        return process.returncode, output.decode('utf-8', 'replace')
    except subprocess.TimeoutExpired:
        os.killpg(process.pid, signal.SIGKILL)
        process.communicate()
        return None, ''


def converted(port, upstream, path):
    """The file of src/ that upstream's C file (a real path) is converted into, relative to src/: src/DIR/NAME.kpp for
    upstream's TOP/DIR/NAME.c (TOP the release's directory, openssl-3.5.10) where src/ keeps upstream's directories,
    else src/NAME.kpp; None where src/ has neither, or the file is not upstream's."""
    if not path.startswith(upstream):
        return None
    below = path[len(upstream):].split(os.sep)[1:]
    for relative in ([os.path.join(*below)] if below else []) + [os.path.basename(path)]:
        kpp = os.path.splitext(relative)[0] + '.kpp'
        if os.path.isfile(os.path.join(port, 'src', kpp)):
            return kpp
    return None


def executed_lines(port, work, env, timeout):
    """For each src/ file named after one of upstream's .c files, the text of that C file's lines: how many of the
    lines with that text ran in the harness."""
    clang = shutil.which(env.get('CC') or env.get('KPP_CLANG') or 'clang')
    if not clang:
        fail('no clang: give CC')
    llvm = os.path.dirname(os.path.realpath(clang))
    tools = [os.path.join(llvm, t) for t in ('llvm-profdata', 'llvm-cov')]
    for t in tools:
        if not os.path.isfile(t):
            fail('%s is not there: CC names a clang with llvm-profdata and llvm-cov beside it' % t)
    wrapper = os.path.join(work, 'clang-coverage')
    with open(wrapper, 'w') as f:
        f.write('#!/bin/sh\nexec "%s" -fprofile-instr-generate -fcoverage-mapping "$@"\n' % clang)
    os.chmod(wrapper, 0o755)
    profiles = os.path.join(work, 'profiles')
    os.makedirs(profiles)
    coverage = os.path.join(work, 'coverage')
    started = time.monotonic()
    code, output = run_harness(os.path.join(port, 'tests', 'harness', 'run.sh'), coverage, work,
                               dict(env, CC=wrapper, LLVM_PROFILE_FILE=os.path.join(profiles, '%p.profraw')), timeout or 3600)
    if code != 0:
        fail('the harness fails before any bug is planted (exit code %s):\n%s' % (code, output[-2000:]))
    seconds = time.monotonic() - started
    raw = [os.path.join(profiles, p) for p in sorted(os.listdir(profiles))]
    merged = os.path.join(work, 'coverage.profdata')
    subprocess.run([tools[0], 'merge', '-o', merged] + raw, check=True)
    harness = os.path.join(coverage, 'c-harness')
    if not os.path.isfile(harness):
        fail('%s is not there: run.sh names its C build OUT/c-harness' % harness)
    shown = subprocess.run([tools[1], 'show', harness, '-instr-profile=' + merged], capture_output=True, text=True,
                           errors='replace', check=True).stdout
    upstream = os.path.realpath(os.path.join(port, 'upstream')) + os.sep
    files = {}
    counts = None
    for line in shown.splitlines():
        header = re.match(r'^(/.*\.c):$', line)
        if header:
            kpp = converted(port, upstream, os.path.realpath(header.group(1)))
            counts = files.setdefault(kpp, {}) if kpp else None
            continue
        m = re.match(r'\s*\d+\|\s*([0-9.kKMG]*)\|(.*)$', line)
        if m and counts is not None:
            text = normalized(m.group(2))
            ran = m.group(1) and m.group(1) != '0'
            counts[text] = counts.get(text, 0) + (1 if ran else 0)
    if not files:
        fail('llvm-cov shows none of upstream\'s .c files (below %s) with a src/ file of their name' % upstream)
    return files, seconds


def candidates(port, executed):
    sites = []
    for rel, counts in sorted(executed.items()):
        lines = open(os.path.join(port, 'src', rel), encoding='utf-8', errors='surrogateescape').read().split('\n')
        texts = [normalized(line) for line in lines]
        for i, line in enumerate(lines):
            text = texts[i]
            if not text or text.startswith(('//', '/*', '*')) or '"' in text:
                continue
            if counts.get(text, 0) < 1 or texts.count(text) != 1:
                continue
            comment = min([c for c in (line.find('//'), line.find('/*')) if c >= 0] or [len(line)])
            for old, new in OPERATORS:
                if line.count(old) == 1 and line.find(old) < comment:
                    sites.append((rel, i, old, new))
    return sites


def main():
    parser = argparse.ArgumentParser(description='Plants bugs in a port\'s src/ and counts those its harness catches (tools/ports/README.md).')
    parser.add_argument('port', help='the port\'s directory')
    parser.add_argument('count', type=int, help='how many bugs')
    parser.add_argument('seed', type=int, help='which: the same seed plants the same bugs')
    parser.add_argument('--only', help='only these of the chosen bugs, by number: N,N,...')
    parser.add_argument('--timeout', type=int, help='a run of the harness longer than this many seconds catches its bug (default: five times the first run, at least 60)')
    parser.add_argument('--work', help='keep the work files in this new directory')
    args = parser.parse_args()
    port = os.path.abspath(args.port)
    if not os.path.isfile(os.path.join(port, 'tests', 'harness', 'run.sh')):
        fail('%s has no tests/harness/run.sh' % port)
    built = open(os.path.join(port, 'build.kpp'), encoding='utf-8').read() if os.path.isfile(os.path.join(port, 'build.kpp')) else ''
    library = re.search(r'\.library\("([^"]+)"\)', built)
    name = library.group(1) if library else os.path.basename(port)
    only = set(int(n) for n in args.only.split(',')) if args.only else None
    if args.work and os.path.exists(args.work):
        fail('--work %s: give a new directory' % args.work)
    work = os.path.abspath(args.work) if args.work else tempfile.mkdtemp(prefix='kpp-plant-')
    os.makedirs(work, exist_ok=True)
    env = dict(os.environ)

    executed, seconds = executed_lines(port, work, env, args.timeout)
    timeout = args.timeout or max(60, int(5 * seconds))
    sites = candidates(port, executed)
    random.seed(args.seed)
    chosen = random.sample(sites, min(args.count, len(sites)))
    print('%s: %d candidate sites; %d chosen (seed %d)' % (name, len(sites), len(chosen), args.seed), flush=True)

    # The copy, beside links to the port's neighbours.
    tree = os.path.join(work, 'tree')
    os.makedirs(tree)
    parent = os.path.dirname(port)
    for neighbour in os.listdir(parent):
        if neighbour != os.path.basename(port):
            os.symlink(os.path.join(parent, neighbour), os.path.join(tree, neighbour))
    copy = os.path.join(tree, os.path.basename(port))
    shutil.copytree(port, copy, symlinks=True, ignore=shutil.ignore_patterns('.git', 'build'))
    script = os.path.join(copy, 'tests', 'harness', 'run.sh')
    results = {'caught': 0, 'survived': 0, 'no build': 0}
    for number, (rel, i, old, new) in enumerate(chosen, 1):
        if only is not None and number not in only:
            continue
        path = os.path.join(copy, 'src', rel)
        original = open(path, encoding='utf-8', errors='surrogateescape').read()
        lines = original.split('\n')
        before = lines[i]
        lines[i] = before.replace(old, new, 1)
        open(path, 'w', encoding='utf-8', errors='surrogateescape').write('\n'.join(lines))
        code, output = run_harness(script, os.path.join(work, 'out'), work, env, timeout)
        if code == 0:
            result = 'survived'
        elif code is not None and re.search(r'kpp build failed|conversion failed', output):
            result = 'no build'
        else:
            result = 'caught'
        results[result] += 1
        print('%2d %-8s %s:%d  %r -> %r   %s' % (number, result, rel, i + 1, old.strip(), new.strip(), before.strip()[:100]), flush=True)
        open(path, 'w', encoding='utf-8', errors='surrogateescape').write(original)
    print('%s: %d caught, %d survived, %d did not build (of %d)' % (name, results['caught'], results['survived'], results['no build'],
                                                                   sum(results.values())))
    if not args.work:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == '__main__':
    main()
