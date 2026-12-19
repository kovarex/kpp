#!/usr/bin/env python3
"""What an edit costs the language server, counted in work and not in seconds, so that it says the same on any machine
(docs/editors.md, "How it checks"; issue #523).

`kpp --lsp --stdio --check-each-change` on a program generated in the shape of a game's tests: functions that pass their
lambda to a member function template of a polymorphic class (`scenario.updateUntil([&]() { ... })`), with FEW and with MANY
such neighbours in one file. One function is edited as a person types it, a check after each key, half-typed names
included; the server's log of each check must say that it followed the edit:
  - the front end incremental, one file walked again at most;
  - no codegen in full and no rebuildLLVM declined;
  - at most MAX_EMITTED functions emitted again, and no more with MANY neighbours than with FEW;
  - at most MAX_CHECKED class instances checked (an edit that drops the old closure's instances checks those made since);
and after each edit that leaves the program right, a hover answers of the new text.

A step marked with a known fault (named by what it is, with the thread fixing it) must still show it: its lines are printed
as `pending`, and one that follows its edit alone fails the run as `FIXED`, so that the change fixing it takes the mark out,
as a pending spec snippet's does.
    python3 lsp_edit_work.py [path/to/kpp]      (exit 1 on a FAIL or a FIXED line; the last line says ALL PASSED or not)
"""
import json, os, queue, re, shutil, subprocess, sys, tempfile, threading

HERE = os.path.dirname(os.path.abspath(__file__))
KPP = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "build", "kpp.exe" if os.name == "nt" else "kpp"))
FEW, MANY = 5, 100
MAX_EMITTED = 10
MAX_CHECKED = 10
# A check with a checker error drops codegen's kept session ("rebuildLLVM declined (an error: ...)"), so the program is
# generated in full at the first key and again at the first check that is right again (thread "Keep codegen state through
# typing errors").
ERROR_KEEPS_NO_SESSION = "a checker error drops codegen's kept session"

SCENARIO = """class Scenario
{
public:
  virtual ~Scenario() {}
  virtual void tick() { this.ticks += 1; }

  template<typename F>
  i32 updateUntil(F done)
  {
    while (!done())
      this.tick();
    return this.ticks;
  }

  i32 ticks = 0;
};
"""


def test_function(i):
    return f"i32 run{i}()\n{{\n  Scenario scenario;\n  return scenario.updateUntil([&]() {{ return scenario.ticks == {i + 1}; }});\n}}\n"


def file_uri(path):
    path = path.replace("\\", "/")
    return "file://" + ("/" if not path.startswith("/") else "") + path


class Server:
    def __init__(self, neighbours):
        self.work = os.path.realpath(tempfile.mkdtemp(prefix="kpp-lsp-work-")) # (Windows: the long name the server lists)
        self.log = os.path.join(self.work, "server.log")
        os.mkdir(os.path.join(self.work, "src"))
        self.path = os.path.join(self.work, "src", "tests.kpp")
        calls = "".join(f"  total += run{i}();\n" for i in range(neighbours + 1))
        self.text = "".join(test_function(i) for i in range(neighbours + 1))
        main = f"i32 main()\n{{\n  i32 total = 0;\n{calls}  std::println(total);\n  return 0;\n}}\n"
        for name, text in (("scenario.kpp", SCENARIO), ("tests.kpp", self.text), ("main.kpp", main)):
            with open(os.path.join(self.work, "src", name), "w", newline="\n") as f:
                f.write(text)
        self.uri = file_uri(self.path)
        self.process = subprocess.Popen([KPP, "--lsp", "--stdio", "--check-each-change", "--lsp-log", self.log], cwd=self.work,
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.messages, self.id, self.version, self.read = queue.Queue(), 0, 1, 0
        threading.Thread(target=self.reader, daemon=True).start()
        self.ask("initialize", {"processId": None, "rootUri": file_uri(self.work), "capabilities": {}})
        self.send("initialized", {})
        self.send("textDocument/didOpen", {"textDocument": {"uri": self.uri, "languageId": "kpp", "version": 1, "text": self.text}})
        self.hover(0, 5) # (answered after the first check: the program from scratch)

    def reader(self):
        out = self.process.stdout
        while True:
            length = None
            while True:
                line = out.readline()
                if not line:
                    self.messages.put(None)
                    return
                if not line.strip():
                    break
                if line.lower().startswith(b"content-length:"):
                    length = int(line.split(b":")[1])
            self.messages.put(json.loads(out.read(length)))

    def post(self, message):
        body = json.dumps({"jsonrpc": "2.0", **message}).encode()
        self.process.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        self.process.stdin.flush()

    def send(self, method, params):
        self.post({"method": method, "params": params})

    def ask(self, method, params):
        self.id += 1
        self.post({"id": self.id, "method": method, "params": params})
        while True:
            m = self.messages.get(timeout=120)
            if m is None:
                raise RuntimeError("the server ended before it answered " + method)
            if m.get("id") == self.id and "method" not in m:
                return m.get("result")
            if "id" in m and "method" in m:
                self.post({"id": m["id"], "result": None})

    def hover(self, line, character):
        r = self.ask("textDocument/hover", {"textDocument": {"uri": self.uri}, "position": {"line": line, "character": character}})
        contents = (r or {}).get("contents", "")
        return contents.get("value", "") if isinstance(contents, dict) else str(contents)

    def new_log(self):
        with open(self.log, encoding="utf-8", errors="replace") as f:
            lines = f.read().split("\n")
        new, self.read = lines[self.read:-1], len(lines) - 1
        return new

    def edit(self, line, start, end, text):
        """One change (end None: to the start of the next line); the log lines of the check it made (a hover is answered after
        it)."""
        self.version += 1
        end_position = {"line": line + 1, "character": 0} if end is None else {"line": line, "character": end}
        self.send("textDocument/didChange", {"textDocument": {"uri": self.uri, "version": self.version}, "contentChanges": [
            {"range": {"start": {"line": line, "character": start}, "end": end_position}, "text": text}]})
        self.hover(0, 5)
        return self.new_log()

    def close(self):
        try:
            self.ask("shutdown", None)
            self.send("exit", None)
            self.process.wait(timeout=30)
        finally:
            self.process.kill()
            shutil.rmtree(self.work, ignore_errors=True)


def problems(log):
    """What the check did that an edit of one function needs not, and the functions it emitted again."""
    found, emitted = [], 0
    if not any(re.match(r"check \d+:", l) for l in log):
        found.append("no check ran")
    for l in log:
        if m := re.search(r"not incremental: .*|codegen in full: .*|rebuildLLVM declined .*", l):
            found.append(m.group(0))
        if (m := re.search(r"(\d+) file\(s\) walked again", l)) and int(m.group(1)) > 1:
            found.append(m.group(0))
        if m := re.search(r"(\d+) function\(s\) emitted again", l):
            emitted = int(m.group(1))
        if (m := re.search(r"(\d+) class instance\(s\) checked", l)) and int(m.group(1)) > MAX_CHECKED:
            found.append(f"{m.group(1)} class instances checked (at most {MAX_CHECKED})")
    if emitted > MAX_EMITTED:
        found.append(f"{emitted} functions emitted again (at most {MAX_EMITTED})")
    return found, emitted


def session(neighbours):
    """The edits on a program with this many neighbours of the edited function: (failures, pending, fixed, counts)."""
    s, failures, pending, fixed, counts = Server(neighbours), [], [], [], []
    try:
        s.new_log()

        def step(name, *change, hover=None, known=None):
            found, emitted = problems(s.edit(*change))
            counts.append((name, emitted))
            if hover:
                line, character, want = hover
                got = s.hover(line, character)
                if want not in got:
                    found.append(f"hover says {got!r}, not {want!r}")
            where = f"{neighbours} neighbours, {name}"
            if known and found:
                pending.extend(f"{where}: {p} ({known})" for p in found)
            elif known:
                fixed.append(f"{where}: follows the edit now, pending mark ({known}) to take out")
            else:
                failures.extend(f"{where}: {p}" for p in found)

        # run0's body: line 2 (from 0) is "  Scenario scenario;", line 3 "  return scenario.updateUntil(...);"
        step("a local added in the line", 2, 2, 2, "i32 local = 1; ", hover=(2, 7, "i32 local"))
        step("its type changed", 2, 2, 5, "i64", hover=(2, 7, "i64 local"))
        step("taken out again", 2, 2, 17, "")
        typed = "scenario.tick(); "
        for k, key in enumerate(typed):
            step(f"typing {typed[:k + 1]!r}", 2, 20 + k, 20 + k, key)
        step("the typed call taken out", 2, 20, 20 + len(typed), "")
        # In front of the type's name: `iScenario`, undeclared, whose errors follow into the rest of the body.
        typed = "i32 c = 1; "
        for k, key in enumerate(typed):
            step(f"typing {typed[:k + 1]!r} before the type", 2, 2 + k, 2 + k, key, known=ERROR_KEEPS_NO_SESSION)
        step("that taken out", 2, 2, 2 + len(typed), "", known=ERROR_KEEPS_NO_SESSION)
        step("a line added above the others", 2, 0, 0, "  i32 added = 2;\n", hover=(2, 7, "i32 added"))
        step("the line taken out", 2, 0, None, "")
    finally:
        s.close()
    return failures, pending, fixed, counts


def main():
    few, many = session(FEW), session(MANY)
    failures, pending, fixed = few[0] + many[0], few[1] + many[1], few[2] + many[2]
    for (name, a), (_, b) in zip(few[3], many[3]):
        if b > a:
            failures.append(f"{name}: {a} functions emitted again with {FEW} neighbours in the file, {b} with {MANY}")
    for line in pending:
        print("pending lsp_edit_work:", line[:300])
    for line in failures:
        print("FAIL    lsp_edit_work:", line[:300])
    for line in fixed:
        print("FIXED   lsp_edit_work:", line[:300])
    edits = len(few[3])
    if failures or fixed:
        print(f"lsp edit work: {len(failures)} FAILED, {len(fixed)} FIXED ({edits} edits with {FEW} and {MANY} neighbours, "
              f"{len(pending)} pending lines)")
        return 1
    print(f"lsp edit work: ALL PASSED ({edits} edits with {FEW} and {MANY} neighbours, each check but the pending ones following its edit alone; "
          f"{len(pending)} pending lines)")
    return 0


sys.exit(main())
