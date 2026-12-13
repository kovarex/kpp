"""kpp fix (docs/build.md, "kpp fix"): on a copy of project/, whose files have bare static members, a bare member
function and function arguments in bare braces, `kpp fix` makes every fix the errors state and says what it fixed and
what is left (an undeclared name, which has no fix). The copy's files must then be expected/'s and what it printed
expected/output.txt, through the project's compile server and with --no-server alike, and a second `kpp fix` changes
nothing. The servers run in a temporary folder of their own (TMP, TEMP, TMPDIR), stopped at the end.
    python compiler/tests/fix/run_fix.py [--kpp path/to/kpp] [--update]
--update writes expected/ from the --no-server run (read the difference before committing).
"""
import argparse, difflib, os, re, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))


def files_of(folder):
    """Each file below folder by its path from it, as its text."""
    found = {}
    for directory, _, names in os.walk(folder):
        for name in sorted(names):
            full = os.path.join(directory, name)
            relative = os.path.relpath(full, folder).replace("\\", "/")
            if relative.startswith("build/") or relative.startswith(".git/") or relative == "build.lock":
                continue
            with open(full, encoding="utf-8", newline="") as f:
                found[relative] = f.read().replace("\r\n", "\n")
    return found


def run(kpp, work, env, no_server):
    """kpp fix twice in a new copy of project/: what the first printed with its exit code, the copy's files after
    it, and whether the second changed a file."""
    project = os.path.join(work, "alone" if no_server else "served")
    if os.path.exists(project):
        shutil.rmtree(project)
    shutil.copytree(os.path.join(HERE, "project"), project)
    # (the check's line names the folder and branch asked: the copy's own branch, and its folder written <project>)
    os.makedirs(os.path.join(project, ".git"))
    with open(os.path.join(project, ".git", "HEAD"), "w", encoding="utf-8", newline="\n") as f:
        f.write("ref: refs/heads/fix-tests\n")
    command = [kpp, "fix"] + (["--no-server"] if no_server else [])
    done = subprocess.run(command, cwd=project, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=600)
    output = (done.stdout.decode("utf-8", "replace") + done.stderr.decode("utf-8", "replace")).replace("\r\n", "\n")
    output = re.sub(re.escape(os.path.normpath(project).replace("\\", "/")), "<project>", output, flags=re.IGNORECASE if os.name == "nt" else 0)
    output = re.sub(r"^(checked [^\n]*? in )" + re.escape(os.path.basename(project)) + r"(?= \(branch |: )", r"\1<project>", output, flags=re.MULTILINE)
    output += f"[exit {done.returncode}]\n"
    files = files_of(project)
    subprocess.run(command, cwd=project, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=600)
    return output, files, files_of(project) != files


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--kpp", default=os.path.join(ROOT, "compiler", "build", "kpp.exe" if os.name == "nt" else "kpp"))
    ap.add_argument("--update", action="store_true", help="write expected/ from this run")
    options = ap.parse_args()
    kpp = os.path.abspath(options.kpp)
    work = os.path.join(ROOT, "compiler", "build", "tests", "fix")
    os.makedirs(work, exist_ok=True)
    # (short: a server's Unix socket is in it, and a socket's path has at most 107 bytes)
    temp = tempfile.mkdtemp(prefix="kf")
    env = dict(os.environ, TMP=temp, TEMP=temp, TMPDIR=temp)
    try:
        served = run(kpp, work, env, False)
    finally:
        subprocess.run([kpp, "--stop-all-servers"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    alone = run(kpp, work, env, True)
    shutil.rmtree(temp, ignore_errors=True)
    expected_folder = os.path.join(HERE, "expected")
    if options.update:
        if os.path.exists(expected_folder):
            shutil.rmtree(expected_folder)
        for name, text in list(alone[1].items()) + [("output.txt", alone[0])]:
            path = os.path.join(expected_folder, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
        print(f"run_fix: wrote {expected_folder}")
    expected = files_of(expected_folder) if os.path.isdir(expected_folder) else {}
    expected_output = expected.pop("output.txt", "")
    failed = False
    for name, (output, files, changed_again) in (("through the compile server", served), ("with --no-server", alone)):
        got = dict(files, **{"output.txt": output})
        wanted = dict(expected, **{"output.txt": expected_output})
        for file in sorted(set(got) | set(wanted)):
            if got.get(file) != wanted.get(file):
                failed = True
                print(f"FAIL kpp fix {name}: {file} is not expected/{file}")
                for diff in difflib.unified_diff(wanted.get(file, "").split("\n"), got.get(file, "").split("\n"), "expected/" + file, name, lineterm="", n=2):
                    print(diff)
        if changed_again:
            failed = True
            print(f"FAIL kpp fix {name}: a second kpp fix changed a file")
    if failed:
        print("run_fix: python compiler/tests/fix/run_fix.py --update writes expected/ from this run")
        return 1
    print(f"kpp fix: {len(expected)} files fixed as expected/ has them, through the compile server and in its own process: ALL PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
