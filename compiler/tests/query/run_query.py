"""Code queries (docs/ide.md, "Code queries"): queries.txt is a session of `kpp query` command lines on a copy of
project/, each answer as queries.expected has it. It runs twice: through the project's compile servers (the first
query starts one and checks the program, the next answer from what it kept, checked again where a file changed), then
with --no-server, each query checking the program in its own process: both must answer alike. At the end the servers
are stopped; they run in a temporary folder of their own (TMP, TEMP, TMPDIR), so no other server is touched.

A line of queries.txt is the arguments after `kpp query`, or:
  edit FILE: OLD => NEW   replaces the one OLD in the copy's FILE (\\n in NEW is a line break)
  cd DIR                  the next queries run in the copy's DIR (`cd .` its folder again)
  # ...                   a comment
The standard library's folder is written <std> in the answers.
    python compiler/tests/query/run_query.py [--kpp path/to/kpp] [--update]
--update writes queries.expected from this run (read the difference before committing).
"""
import argparse, concurrent.futures, difflib, os, re, shlex, shutil, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))


def std_folder(kpp):
    # (source.cpp's: stdlib next to kpp, else two folders up)
    folder = os.path.dirname(os.path.realpath(kpp))
    beside = os.path.join(folder, "stdlib")
    return beside if os.path.isdir(beside) else os.path.normpath(os.path.join(folder, "..", "..", "stdlib"))


def make_edits(project, edits):
    """The edits (FILE, OLD, NEW) made in a copy of project/: each OLD is in its FILE once."""
    for path, old, new in edits:
        full = os.path.join(project, path)
        with open(full, encoding="utf-8", newline="") as f:
            text = f.read()
        if text.count(old) != 1:
            sys.exit(f"run_query: `{old}` is in {path} {text.count(old)} times, not once")
        with open(full, "w", encoding="utf-8", newline="") as f:
            f.write(text.replace(old, new.replace("\\n", "\n")))


def copy_project(project, edits):
    """A new copy of project/ at project, with the edits made."""
    if os.path.exists(project):
        shutil.rmtree(project)
    shutil.copytree(os.path.join(HERE, "project"), project)
    make_edits(project, edits)


def ask(kpp, line, cwd, env, no_server, std_pattern):
    """A query's lines in the transcript: `> QUERY`, its answer (and what it wrote to stderr), its exit code unless 0."""
    command = [kpp, "query"] + (["--no-server"] if no_server else []) + shlex.split(line)
    done = subprocess.run(command, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=600)
    answer = done.stdout.decode("utf-8", "replace") + done.stderr.decode("utf-8", "replace")
    answer = std_pattern.sub("<std>/", answer.replace("\r\n", "\n"))
    return ["> " + line] + answer.rstrip("\n").split("\n") + ([f"[exit {done.returncode}]"] if done.returncode != 0 else [])


def run_session(kpp, lines, work, env, no_server, std):
    """The transcript of the session. Through the compile servers the queries run one after another in one copy of
    project/, edited as the session goes; with --no-server each runs in a copy of its own, all at once."""
    std_pattern = re.compile(re.escape(std.replace("\\", "/")) + "/", re.IGNORECASE if os.name == "nt" else 0)
    steps, edits, directory = [], [], "."
    for line in lines:
        if line.startswith("edit "):
            path, change = line[5:].split(": ", 1)
            edits.append((path,) + tuple(change.split(" => ", 1)))
            steps.append((line, None, None))
        elif line.startswith("cd "):
            directory = line[3:]
            steps.append((line, None, None))
        else:
            steps.append((line, list(edits), directory))
    answers = {}
    if not no_server:
        project = os.path.join(work, "served")
        copy_project(project, [])
        made = 0
        for i, (line, done_edits, directory) in enumerate(steps):
            if done_edits is None:
                continue
            # (the session's edits made in the copy the servers check, as they come)
            make_edits(project, done_edits[made:])
            made = len(done_edits)
            answers[i] = ask(kpp, line, os.path.normpath(os.path.join(project, directory)), env, False, std_pattern)
    else:
        def one(i):
            line, done_edits, directory = steps[i]
            project = os.path.join(work, "alone", str(i))
            copy_project(project, done_edits)
            return i, ask(kpp, line, os.path.normpath(os.path.join(project, directory)), env, True, std_pattern)
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, min(16, os.cpu_count() or 1))) as pool:
            for i, answer in pool.map(one, [i for i, step in enumerate(steps) if step[1] is not None]):
                answers[i] = answer
    out = []
    for i, (line, done_edits, directory) in enumerate(steps):
        out.extend(answers[i] if i in answers else [line])
        out.append("")
    return "\n".join(out).rstrip("\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--kpp", default=os.path.join(ROOT, "compiler", "build", "kpp.exe" if os.name == "nt" else "kpp"))
    ap.add_argument("--update", action="store_true", help="write queries.expected from this run")
    options = ap.parse_args()
    kpp = os.path.abspath(options.kpp)
    with open(os.path.join(HERE, "queries.txt"), encoding="utf-8") as f:
        lines = [l.rstrip("\r\n") for l in f if l.strip() and not l.startswith("#")]
    work = os.path.join(ROOT, "compiler", "build", "tests", "query")
    os.makedirs(work, exist_ok=True)
    # (short: a server's Unix socket is in it, and a socket's path has at most 107 bytes)
    temp = tempfile.mkdtemp(prefix="kq")
    env = dict(os.environ, TMP=temp, TEMP=temp, TMPDIR=temp)
    std = std_folder(kpp)
    started = time.monotonic()
    try:
        served = run_session(kpp, lines, work, env, False, std)
    finally:
        subprocess.run([kpp, "--stop-all-servers"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    served_seconds = time.monotonic() - started
    started = time.monotonic()
    alone = run_session(kpp, lines, work, env, True, std)
    alone_seconds = time.monotonic() - started
    shutil.rmtree(temp, ignore_errors=True)
    expected_path = os.path.join(HERE, "queries.expected")
    if options.update:
        with open(expected_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(served + "\n")
        print(f"run_query: wrote {expected_path}")
    with open(expected_path, encoding="utf-8") as f:
        expected = f.read().rstrip("\n")
    failed = False
    for name, got in (("through the compile server", served), ("with --no-server", alone)):
        if got != expected:
            failed = True
            print(f"FAIL code queries {name}: the answers differ from queries.expected")
            for diff in difflib.unified_diff(expected.split("\n"), got.split("\n"), "queries.expected", name, lineterm="", n=2):
                print(diff)
    if failed:
        print("run_query: python compiler/tests/query/run_query.py --update writes queries.expected from this run")
        return 1
    print(f"code queries: {sum(1 for l in lines if not l.startswith(('edit ', 'cd ')))} queries answered alike through the compile servers "
          f"({served_seconds:.1f} s) and in their own processes ({alone_seconds:.1f} s), as queries.expected has them: ALL PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
