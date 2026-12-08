#!/usr/bin/env python3
"""compiler/tests/cppinput.ps1 on Linux, for a before/after comparison of converter changes (not CI's run).

cppinput.py KPP TESTS WORK [--jobs N] [--only NAME,...]
  KPP: the compiler; TESTS: compiler/tests of the checkout; WORK: a scratch folder (emptied).
Each case: PASS, FAIL (why) or SKIP (a .platforms case: Windows' conversion needs Windows' headers).
Prints one line per case, sorted, so two runs diff line by line.
"""
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys


def run(cmd, cwd=None):
    p = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return p.returncode, p.stdout.decode("utf-8", "replace")


def read(path):
    with open(path, "rb") as f:
        return f.read().decode("utf-8", "replace").replace("\r\n", "\n")


def lines_of(path):
    return [l.rstrip("\r\n") for l in open(path, encoding="utf-8", errors="replace")]


def case(kpp, tests, work, entry):
    cpp = os.path.join(tests, "cppinput")
    full = os.path.join(cpp, entry)
    library = os.path.isdir(full)
    name = entry if library else os.path.splitext(entry)[0]
    ext = "" if library else os.path.splitext(entry)[1]
    cxx_library = library and any(f.endswith(".cpp") for _, _, fs in os.walk(full) for f in fs)
    c = (library and not cxx_library) or (not library and ext == ".c")
    base = os.path.join(work, name)
    src = os.path.join(base, "in")
    os.makedirs(src, exist_ok=True)
    if library:
        shutil.copytree(full, src, dirs_exist_ok=True)
    else:
        shutil.copy(full, src)
    out = os.path.join(base, "out")
    others = os.path.join(cpp, name + ".files")
    extensions = ".cpp"
    if os.path.isdir(others):
        shutil.copytree(others, src, dirs_exist_ok=True)
        extensions = ".cpp,.h"
    options = []
    if os.path.exists(os.path.join(cpp, name + ".options")):
        options = read(os.path.join(cpp, name + ".options")).split()
    options = [os.path.join(cpp, o) if not o.startswith("-") and os.path.exists(os.path.join(cpp, o)) else o for o in options]
    errors = os.path.join(cpp, name + ".errors")
    if os.path.exists(errors):
        code, log = run([kpp, "--no-std", "--quiet", "--convert", out, "--ext", extensions] + options + [src])
        got = log.split("\n")
        missing = [w for w in lines_of(errors) if w and not any(l.endswith(w) for l in got)]
        if code != 1 or missing:
            return "FAIL", f"the conversion returned {code} (1 expected), no line ends with: {' | '.join(missing)}"
        return "PASS", ""
    if cxx_library:
        extensions = ".cpp,.hpp,.h"
    overrides = os.path.join(cpp, name + ".overrides")
    overrides_option = ["--overrides", overrides] if os.path.isdir(overrides) else []
    uses_option, roots_option = [], []
    uses = os.path.join(cpp, name + ".uses")
    if os.path.isdir(uses):
        for used in sorted(d for d in os.listdir(uses) if os.path.isdir(os.path.join(uses, d))):
            uses_option += ["--convert-library", used, os.path.join(uses, used)]
            roots_option += ["--library-root", used, os.path.join(uses, used)]
    base_option, source_files = [], []
    sources = os.path.join(cpp, name + ".sources")
    if os.path.exists(sources):
        base_option = ["--convert-base", base]
        source_files = [os.path.join(src, l) for l in lines_of(sources) if l and not l.startswith("#")]
    if c and os.path.exists(os.path.join(cpp, name + ".platforms")):
        return "SKIP", "a .platforms case (Windows' conversion)"
    if c and source_files:
        code, log = run([kpp, "--no-std", "--quiet", "--c-sources"] + overrides_option + uses_option + base_option +
                        ["--convert", out, "--ext", ".c,.h"] + options + source_files)
    elif c:
        code, log = run([kpp, "--no-std", "--quiet", "--c-sources"] + overrides_option + uses_option +
                        ["--convert", out, "--ext", ".c,.h"] + options + [src])
    else:
        code, log = run([kpp, "--no-std", "--quiet"] + overrides_option + uses_option + base_option +
                        ["--convert", out, "--ext", extensions] + options + [src] + source_files)
    expected_errors = os.path.join(cpp, name + ".expected-errors.txt")
    if os.path.exists(expected_errors):
        if code == 0:
            return "FAIL", "the conversion succeeded where .expected-errors.txt expects it to fail"
        missing = [w for w in lines_of(expected_errors) if w and not w.startswith("#") and w not in log]
        if missing:
            return "FAIL", f"the conversion's errors lack: {' | '.join(missing)}"
        return "PASS", ""
    if code != 0 or "error:" in log:
        return "FAIL", f"the conversion failed (exit {code}): {log.strip()[:600]}"
    if library:
        converted = os.path.join(out, "in")
        expected = os.path.join(cpp, name + ".expected")
        if not os.path.isdir(expected):
            return "FAIL", "no .expected directory"
        wrote = sorted(os.path.relpath(os.path.join(d, f), converted) for d, _, fs in os.walk(converted) for f in fs if f.endswith(".kpp"))
        want = sorted(os.path.relpath(os.path.join(d, f), expected) for d, _, fs in os.walk(expected) for f in fs)
        if wrote != want:
            return "FAIL", f"wrote {', '.join(wrote)}, expected {', '.join(want)}"
        differs = [w for w in want if read(os.path.join(converted, w)) != read(os.path.join(expected, w))]
        if differs:
            return "FAIL", f"differs from .expected in {', '.join(differs)} (written to {converted})"
        got = "\n".join(read(os.path.join(converted, w)) for w in want)
    else:
        converted = os.path.join(out, "in", name + ".kpp")
        if not os.path.exists(converted):
            return "FAIL", f"no {name}.kpp written"
        expected = os.path.join(cpp, name + ".expected.kpp")
        if not os.path.exists(expected):
            return "FAIL", "no .expected.kpp"
        got = read(converted)
        if got != read(expected):
            return "FAIL", f"differs from .expected.kpp (written to {converted})"
    cinclude_option = []
    cinclude = os.path.join(cpp, name + ".cinclude")
    if os.path.exists(cinclude):
        for d in lines_of(cinclude):
            if d and not d.startswith("#"):
                cinclude_option += ["--cinclude", os.path.join(src, d)]
    if c:
        code, log = run([kpp, "--quiet", "--no-server"] + roots_option + cinclude_option + ["--run", os.path.join(out, "in")])
    else:
        program = os.path.join(out, "in") if os.path.isdir(others) else converted
        mode = "--test" if re.search(r"(?m)^test ", got) else "--run"
        code, log = run([kpp, "--this-pointer", "--quiet", "--no-server"] + roots_option + cinclude_option + [mode, program])
    if code != 0:
        return "FAIL", f"the converted program returned {code}: {log.strip()[:600]}"
    return "PASS", ""


def main():
    args = sys.argv[1:]
    jobs, only = 8, None
    if "--jobs" in args:
        i = args.index("--jobs")
        jobs = int(args[i + 1])
        del args[i:i + 2]
    if "--only" in args:
        i = args.index("--only")
        only = set(args[i + 1].split(","))
        del args[i:i + 2]
    kpp, tests, work = (os.path.abspath(a) for a in args[:3])
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    cpp = os.path.join(tests, "cppinput")
    entries = []
    for e in sorted(os.listdir(cpp)):
        p = os.path.join(cpp, e)
        if os.path.isdir(p):
            if not re.search(r"\.(expected|overrides|uses|files|roots)$", e):
                entries.append(e)
        elif e.endswith(".cpp") or e.endswith(".c"):
            entries.append(e)
    if only:
        entries = [e for e in entries if e in only or os.path.splitext(e)[0] in only]
    results = {}
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        futures = {pool.submit(case, kpp, tests, work, e): e for e in entries}
        for f in concurrent.futures.as_completed(futures):
            e = futures[f]
            try:
                results[e] = f.result()
            except Exception as x:  # (a case the runner cannot handle)
                results[e] = ("FAIL", f"runner: {x}")
    counts = {}
    for e in sorted(results):
        status, why = results[e]
        counts[status] = counts.get(status, 0) + 1
        print(f"{status} {e}" + (f": {why}" if why else ""))
    print("cppinput:", ", ".join(f"{k} {v}" for k, v in sorted(counts.items())), f"of {len(entries)}")


if __name__ == "__main__":
    main()
