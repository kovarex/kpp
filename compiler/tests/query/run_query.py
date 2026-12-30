"""Code queries (docs/code-queries.md): queries.txt is a session of `kpp query` command lines on a copy of
project/, each answer as queries.expected has it. It runs twice: through the project's compile servers (the first
query starts one and checks the program, the next answer from what it kept, checked again where a file changed), then
with --no-server, each query checking the program in its own process: both must answer alike. At the end the servers
are stopped; they run in a temporary folder of their own (TMP, TEMP, TMPDIR), so no other server is touched.

mcp.jsonl is a session of `kpp --mcp` (the same tools for an agent that speaks the Model Context Protocol): its lines
are sent one at a time as they are, each followed by a ping whose answer ends what the server wrote back to it, and
each line the server writes must be one JSON-RPC message. mcp.expected has each line sent (`>`) and those messages
(`<`, with their id when it is not the line's: a tool's text as its lines, tools/list's one tool a line, the server's
version as <version>). It runs through the compile servers and with --no-server too, both alike.

A line of queries.txt is the arguments after `kpp query`, or:
  edit FILE: OLD => NEW   replaces the one OLD in the copy's FILE (\\n in NEW is a line break)
  commit TAG              the copy's files as they are now committed and tagged TAG (the copy a git repository of its own
                          from the first one on), for the queries of a revision
  cd DIR                  the next queries run in the copy's DIR (`cd .` its folder again)
  env NAME=VALUE          the next queries run with that variable too (`env NAME=` without it again): another client's
                          environment, which a compile server's check counts
  # ...                   a comment
A query that writes the copy's files (rename, replace, insertAfter, edit NAME): with --no-server each later query's copy has those
before it made again (after the session's edits and commits, so such a query comes after the last of them), in the
copy's folder.
The standard library's folder is written <std> in the answers, the copy's folder <project>; the copy is a git checkout
on the branch query-tests as far as an answer tells (a .git/HEAD of its own). kpp --mcp is started beside the copy, with
--project naming it. Last, two dozen queries start at once in a project that is not described yet (started_together).
    python compiler/tests/query/run_query.py [--kpp path/to/kpp] [--update]
--update writes queries.expected and mcp.expected from this run (read the difference before committing).
"""
import argparse, concurrent.futures, difflib, json, os, re, shlex, shutil, stat, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
# (the session's own edit of a file, `edit FILE: OLD => NEW`: not the query `edit NAME --old ...`)
EDIT = re.compile(r"edit [^ ]+: ")
INSTRUCTIONS_LIMIT = 2000    # characters of kpp --mcp's instructions: a client may cut what is longer
FIRST_SENTENCE_LIMIT = 160   # of a tool's description: when to ask it, which is what a tool search shows
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))


def std_folder(kpp):
    # (source.cpp's: stdlib next to kpp, else two folders up)
    folder = os.path.dirname(os.path.realpath(kpp))
    beside = os.path.join(folder, "stdlib")
    return beside if os.path.isdir(beside) else os.path.normpath(os.path.join(folder, "..", "..", "stdlib"))


def commit(project, tag):
    """The copy's files committed and tagged, in a git repository of its own (made at the first commit)."""
    def git(*arguments):
        subprocess.run(["git", "-C", project, "-c", "user.name=kpp", "-c", "user.email=kpp@example.invalid", "-c", "commit.gpgsign=false",
                        "-c", "core.autocrlf=false", "-c", "core.hooksPath=", *arguments], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not os.path.isdir(os.path.join(project, ".git", "objects")):
        shutil.rmtree(os.path.join(project, ".git"))
        git("init", "-q", "-b", "query-tests")
        # (settings of a user's own that change what git diff writes: the answers do not depend on them)
        git("config", "diff.mnemonicPrefix", "true")
        git("config", "diff.interHunkContext", "20")
    git("add", "-A")
    git("commit", "-q", "--allow-empty", "-m", tag)
    git("tag", tag)


def make_edits(project, edits):
    """The edits (FILE, OLD, NEW) made in a copy of project/, each OLD in its FILE once, and the commits (None, TAG) between."""
    for path, old, new in edits:
        if path is None:
            commit(project, old)
            continue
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
        def writable(function, path, _):
            # (git's objects are read-only, which Windows does not delete)
            os.chmod(path, stat.S_IWRITE)
            function(path)
        shutil.rmtree(project, onerror=writable)
    shutil.copytree(os.path.join(HERE, "project"), project)
    # (the branch an answer names: the copy's own, not that of the checkout the tests run in)
    os.makedirs(os.path.join(project, ".git"))
    with open(os.path.join(project, ".git", "HEAD"), "w", encoding="utf-8", newline="\n") as f:
        f.write("ref: refs/heads/query-tests\n")
    # (other/ as a git worktree of it named other-tree, as `git worktree add` records one, for a project named so)
    os.makedirs(os.path.join(project, ".git", "worktrees", "other-tree"))
    with open(os.path.join(project, ".git", "worktrees", "other-tree", "gitdir"), "w", encoding="utf-8", newline="\n") as f:
        f.write(os.path.join(project, "other", ".git").replace("\\", "/") + "\n")
    make_edits(project, edits)


def project_pattern(project):
    """What matches the copy's folder as an answer writes it."""
    return re.compile(re.escape(os.path.normpath(project).replace("\\", "/")), re.IGNORECASE if os.name == "nt" else 0)


def shown_project(text, project):
    """An answer with the copy's folder written <project>: its path, and its name where check's first line names it."""
    text = project_pattern(project).sub("<project>", text)
    name = re.escape(os.path.basename(os.path.normpath(project)))
    return re.sub(r"^(\s*checked [^\n]*? in )" + name + r"(?= \(branch |: )", r"\1<project>", text, flags=re.MULTILINE)


def ask(kpp, line, cwd, env, no_server, std_pattern, project):
    """A query's lines in the transcript: `> QUERY`, its answer (and what it wrote to stderr), its exit code unless 0."""
    command = [kpp, "query"] + (["--no-server"] if no_server else []) + shlex.split(line)
    done = subprocess.run(command, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=600)
    answer = done.stdout.decode("utf-8", "replace") + done.stderr.decode("utf-8", "replace")
    answer = shown_project(std_pattern.sub("<std>/", answer.replace("\r\n", "\n")), project)
    return ["> " + line] + answer.rstrip("\n").split("\n") + ([f"[exit {done.returncode}]"] if done.returncode != 0 else [])


def run_session(kpp, lines, work, env, no_server, std):
    """The transcript of the session. Through the compile servers the queries run one after another in one copy of
    project/, edited as the session goes; with --no-server each runs in a copy of its own, all at once."""
    std_pattern = re.compile(re.escape(std.replace("\\", "/")) + "/", re.IGNORECASE if os.name == "nt" else 0)
    steps, edits, directory, renames, renamed, extra = [], [], ".", [], {}, {}
    for line in lines:
        if EDIT.match(line):
            if renames:
                sys.exit("run_query: an edit after a rename: the renames are made again after the edits")
            path, change = line[5:].split(": ", 1)
            edits.append((path,) + tuple(change.split(" => ", 1)))
            steps.append((line, None, None, None))
        elif line.startswith("commit "):
            if renames:
                sys.exit("run_query: a commit after a query that writes: those are made again after the edits and commits")
            edits.append((None, line[7:], None))
            steps.append((line, None, None, None))
        elif line.startswith("cd "):
            directory = line[3:]
            steps.append((line, None, None, None))
        elif line.startswith("env "):
            name, value = line[4:].split("=", 1)
            extra[name] = value
            steps.append((line, None, None, None))
        else:
            renamed[len(steps)] = list(renames)
            environment = dict(env)
            for name, value in extra.items():
                if value:
                    environment[name] = value
                else:
                    environment.pop(name, None)
            steps.append((line, list(edits), directory, environment))
            if line.startswith(("rename ", "replace ", "insertAfter ", "edit ")):
                renames.append(line)
    answers = {}
    if not no_server:
        project = os.path.join(work, "served")
        copy_project(project, [])
        made = 0
        for i, (line, done_edits, directory, environment) in enumerate(steps):
            if done_edits is None:
                continue
            # (the session's edits made in the copy the servers check, as they come)
            make_edits(project, done_edits[made:])
            made = len(done_edits)
            answers[i] = ask(kpp, line, os.path.normpath(os.path.join(project, directory)), environment, False, std_pattern, project)
    else:
        def one(i):
            line, done_edits, directory, environment = steps[i]
            project = os.path.join(work, "alone", str(i))
            copy_project(project, done_edits)
            for rename in renamed[i]:
                subprocess.run([kpp, "query", "--no-server"] + shlex.split(rename), cwd=project, env=env, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, timeout=600)
            return i, ask(kpp, line, os.path.normpath(os.path.join(project, directory)), environment, True, std_pattern, project)
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, min(16, os.cpu_count() or 1))) as pool:
            for i, answer in pool.map(one, [i for i, step in enumerate(steps) if step[1] is not None]):
                answers[i] = answer
    out = []
    for i, (line, done_edits, directory, environment) in enumerate(steps):
        out.extend(answers[i] if i in answers else [line])
        out.append("")
    return "\n".join(out).rstrip("\n")


def stamp_session(kpp, work, env, no_server, std):
    """The transcript of `changed` against a stamp, in a new copy of project/: nothing changed, then comments and lines
    moved, a function's text changed, one whose text is the same and whose call runs another function, a member added."""
    std_pattern = re.compile(re.escape(std.replace("\\", "/")) + "/", re.IGNORECASE if os.name == "nt" else 0)
    project = os.path.join(work, "stamp-alone" if no_server else "stamp-served")
    copy_project(project, [])
    out = []
    for line, edits in (("changed --stamp stamp.txt", []),
                        ("changed --since stamp.txt", []),
                        ("changed --since stamp.txt", [("src/Passes.kpp", "  void work() {", "  // (moved)\\n  void work() {")]),
                        ("changed --since stamp.txt", [("src/Passes.kpp", "this.sent += value;", "this.sent -= value;"),
                                                       ("src/Passes.kpp", "  i32 sent = 0;", "  i32 sent = 0;\\n  void work() { this.sent = 0; }\\n  i32 handed = 0;")])):
        make_edits(project, edits)
        out += ["edit " + ": ".join((path, old + " => " + new)) for path, old, new in edits]
        out += ask(kpp, line, project, env, no_server, std_pattern, project) + [""]
    return "\n\n" + "\n".join(out).rstrip("\n")


def started_together(kpp, work, env):
    """Queries started at once in a project that no kpp described yet, every second one with another --set, so that each
    has to describe it: a line for each that fails or answers with the other's setting. (Until 2026-12-30 they wrote and
    read build/kpp/settings.kpp, describe.txt and describe.key at the same time.)"""
    project = os.path.join(work, "together")
    shutil.rmtree(project, ignore_errors=True)
    for path, text in (("build.kpp", "void build(Project& project)\n{\n  project.executable(\"shop\", {project.setting(\"root\", \"\")});\n}\n"),
                       ("one/Shop.kpp", "i32 main() { return 1; }\n"), ("two/Shop.kpp", "i32 main() { return 2; }\n")):
        os.makedirs(os.path.dirname(os.path.join(project, path)), exist_ok=True)
        with open(os.path.join(project, path), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def one(i):
        root = ("one", "two")[i % 2]
        done = subprocess.run([kpp, "query", "--set", "root=" + root, "--no-server", "find", "main"], cwd=project, env=env,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=600)
        answer = done.stdout.decode("utf-8", "replace").strip()
        return "" if done.returncode == 0 and root + "/Shop.kpp" in answer else f"--set root={root}: exit {done.returncode}: {answer}"
    with concurrent.futures.ThreadPoolExecutor(max_workers=24) as pool:
        return [failure for failure in pool.map(one, range(24)) if failure]


def server_logs(temp):
    """The compile servers' logs in temp (TMP), each as its lines: shown when an answer through them differs (a server that
    crashed wrote its stack there)."""
    found = []
    for folder, _, files in os.walk(temp):
        for name in sorted(files):
            if name.endswith(".log"):
                with open(os.path.join(folder, name), encoding="utf-8", errors="replace") as f:
                    found.append((name, f.read().splitlines()))
    return found


def run_mcp(kpp, work, env, no_server, std):
    """The transcript of mcp.jsonl's session with `kpp --mcp` in a new copy of project/: each line sent, then what the
    server wrote back to it (a ping sent after each line marks where its answers end, as the server answers in order)."""
    std_pattern = re.compile(re.escape(std.replace("\\", "/")) + "/", re.IGNORECASE if os.name == "nt" else 0)
    project = os.path.join(work, "mcp-alone" if no_server else "mcp-served")
    copy_project(project, [])
    with open(os.path.join(HERE, "mcp.jsonl"), encoding="utf-8") as f:
        requests = [l.rstrip("\r\n") for l in f if l.strip()]
    process = subprocess.Popen([kpp, "--mcp", "--project", project] + (["--no-server"] if no_server else []), cwd=work, env=env,
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    watchdog = threading.Timer(600, process.kill)
    watchdog.start()
    log = []
    reader = threading.Thread(target=lambda: log.extend(process.stderr.read().decode("utf-8", "replace").splitlines()))
    reader.start()

    instructions = [""]  # initialize's, for the check of tools/list's answer

    def shown(message, id):
        """A message's lines in the transcript (its id when it is not the request's)."""
        if not isinstance(message, dict):
            return ["! no JSON object: " + json.dumps(message)]
        head = "< " if message.get("id") == id else f"< (id {json.dumps(message.get('id'))}) "
        if "error" in message:
            return [f"{head}error {message['error'].get('code')}: {message['error'].get('message')}"]
        result = message.get("result", {})
        if "content" in result:
            lines = [f"{head}isError {json.dumps(result.get('isError'))}"]
            for item in result["content"]:
                lines += ["  " + l for l in shown_project(std_pattern.sub("<std>/", item.get("text", "")), project).split("\n")]
            return lines
        if "tools" in result:
            lines = [head + "tool " + json.dumps(tool) for tool in result["tools"]]
            # (an agent picks a tool by the start of its description, and learns of it from the instructions)
            for tool in result["tools"]:
                first = tool.get("description", "").split(". ")[0]
                if len(first) > FIRST_SENTENCE_LIMIT:
                    lines.append(f"! {tool['name']}'s description starts with a sentence of {len(first)} characters "
                                 f"(over {FIRST_SENTENCE_LIMIT}): say first when to ask it")
                if not re.search(r"\b" + re.escape(tool["name"]) + r"\b", instructions[0]):
                    lines.append(f"! the server's instructions do not name the tool {tool['name']}")
            return lines
        if "serverInfo" in result:
            result = dict(result, serverInfo=dict(result["serverInfo"], version="<version>"))
            instructions[0] = result.get("instructions", "")
            if len(instructions[0]) > INSTRUCTIONS_LIMIT:
                return [head + json.dumps(result),
                        f"! the server's instructions are {len(instructions[0])} characters (over {INSTRUCTIONS_LIMIT})"]
        return [head + json.dumps(result)]

    out = []
    for n, request in enumerate(requests):
        out.append("> " + request)
        try:
            sent = json.loads(request)
        except ValueError:
            sent = None
        id = sent.get("id") if isinstance(sent, dict) else None
        fence = f"after line {n + 1}"
        process.stdin.write((request + "\n" + json.dumps({"jsonrpc": "2.0", "id": fence, "method": "ping"}) + "\n").encode("utf-8"))
        process.stdin.flush()
        while True:
            line = process.stdout.readline().decode("utf-8", "replace")
            if not line:
                out.append("! the server ended")
                break
            try:
                message = json.loads(line)
            except ValueError:
                out.append("! a line that is no JSON: " + line.rstrip("\r\n")[:200])
                continue
            if isinstance(message, dict) and message.get("id") == fence:
                break
            out.extend(shown(message, id))
        out.append("")
        if not line:
            break
    process.stdin.close()
    left = process.stdout.read().decode("utf-8", "replace")
    if left.strip():
        out.append("! after the last line: " + left.strip()[:200])
    code = process.wait()
    watchdog.cancel()
    reader.join()
    out.append(f"[exit {code}]")
    return "\n".join(out).rstrip("\n"), log


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--kpp", default=os.path.join(ROOT, "compiler", "build", "kpp.exe" if os.name == "nt" else "kpp"))
    ap.add_argument("--update", action="store_true", help="write queries.expected and mcp.expected from this run")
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
        served = run_session(kpp, lines, work, env, False, std) + stamp_session(kpp, work, env, False, std)
        served_seconds = time.monotonic() - started
        mcp_served, mcp_served_log = run_mcp(kpp, work, env, False, std)
    finally:
        subprocess.run([kpp, "--stop-all-servers"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    logs = server_logs(temp)
    started = time.monotonic()
    alone = run_session(kpp, lines, work, env, True, std) + stamp_session(kpp, work, env, True, std)
    alone_seconds = time.monotonic() - started
    mcp_alone, mcp_alone_log = run_mcp(kpp, work, env, True, std)
    together = started_together(kpp, work, env)
    shutil.rmtree(temp, ignore_errors=True)
    failed = served_failed = False
    if together:
        failed = True
        print(f"FAIL {len(together)} of 24 queries started at once in a project not described yet:")
        for failure in together:
            print("  " + failure.replace("\n", "\n    "))
    for file, runs in (("queries.expected", (("through the compile server", served, []), ("with --no-server", alone, []))),
                       ("mcp.expected", (("kpp --mcp through the compile server", mcp_served, mcp_served_log),
                                         ("kpp --mcp --no-server", mcp_alone, mcp_alone_log)))):
        expected_path = os.path.join(HERE, file)
        if options.update:
            with open(expected_path, "w", encoding="utf-8", newline="\n") as f:
                f.write(runs[0][1] + "\n")
            print(f"run_query: wrote {expected_path}")
        with open(expected_path, encoding="utf-8") as f:
            expected = f.read().rstrip("\n")
        for name, got, log in runs:
            # (kpp --mcp answers in its own process when no server answers, and says so on stderr alone)
            unserved = "through the compile server" in name and any("no compile server answered" in l for l in log)
            if got != expected or unserved:
                failed = True
                why = f"the answers differ from {file}" if got != expected else "no compile server answered"
                print(f"FAIL code queries {name}: {why}")
                for diff in difflib.unified_diff(expected.split("\n"), got.split("\n"), file, name, lineterm="", n=2):
                    print(diff)
                for line in log:
                    print(f"  (its stderr) {line}")
                if "through the compile server" in name:
                    served_failed = True
    if served_failed:
        for name, lines in logs:
            print(f"the compile server's log {name}, its last 80 lines:")
            for line in lines[-80:]:
                print(f"  {line}")
    if failed:
        print("run_query: python compiler/tests/query/run_query.py --update writes queries.expected and mcp.expected from this run")
        return 1
    with open(os.path.join(HERE, "mcp.jsonl"), encoding="utf-8") as f:
        messages = sum(1 for l in f if l.strip())
    print(f"code queries: {sum(1 for l in lines if not EDIT.match(l) and not l.startswith(('cd ', 'env ', 'commit ')))} queries answered alike through the compile servers "
          f"({served_seconds:.1f} s) and in their own processes ({alone_seconds:.1f} s), and {messages} messages to kpp --mcp, with and "
          f"without them, as queries.expected and mcp.expected have them: ALL PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
