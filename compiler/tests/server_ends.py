#!/usr/bin/env python3
"""server_ends.py KPP: a compile server that has ended while nobody asks how is seen to have ended (Linux).

The process that starts a server is gone when the server ends, so its end is reported to the system's first process, which in
a container is any program: one that never asks leaves the ended server as a zombie, and `--stop-server` waited a minute for it
to go. This test takes that program's place (PR_SET_CHILD_SUBREAPER) and asks for nothing:
- `--stop-server` returns once the server has ended;
- a build whose server crashes goes on by itself."""
import ctypes, os, shutil, subprocess, sys, tempfile, time

KPP = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "build", "kpp"))
PR_SET_CHILD_SUBREAPER = 36
LONG = 20 # seconds: less than what kpp waits for a server that does not end, more than any end takes


def zombies():
    """This process's children that have ended."""
    found = 0
    for pid in filter(str.isdigit, os.listdir("/proc")):
        try:
            fields = open(f"/proc/{pid}/stat").read().rpartition(")")[2].split()
        except OSError:
            continue
        found += fields[0] == "Z" and int(fields[1]) == os.getpid()
    return found


def main():
    if ctypes.CDLL(None, use_errno=True).prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) != 0:
        sys.exit("server ends: FAILED: no PR_SET_CHILD_SUBREAPER")
    directory = tempfile.mkdtemp(prefix="kpp-server-ends-")
    environment = dict(os.environ, TMPDIR=directory)
    source, exe = os.path.join(directory, "main.kpp"), os.path.join(directory, "main")
    with open(source, "w") as f:
        f.write('i32 main()\n{\n  std::println("built");\n  return 0;\n}\n')

    def kpp(*options, **more):
        start = time.time()
        r = subprocess.run([KPP, *options, "--quiet", "--exe", exe, source], env={**environment, **more}, capture_output=True, text=True, timeout=300)
        return r, time.time() - start

    failed = []
    try:
        r, _ = kpp("--server")
        if r.returncode != 0 or not os.path.exists(exe):
            failed.append(f"the build through a server: exit {r.returncode}: {r.stderr[:300]}")
        os.remove(exe)
        r, seconds = kpp("--server", KPP_SERVER_CRASH_TEST="1") # (the server of the first build)
        if r.returncode != 0 or not os.path.exists(exe) or "ended without finishing the build" not in r.stderr or seconds > LONG:
            failed.append(f"the build whose server crashes took {seconds:.0f} s: exit {r.returncode}: {r.stderr.strip()[:300]}")
        kpp("--server") # (a new one)
        r, seconds = kpp("--stop-server")
        if "compile server stopped" not in r.stdout or seconds > LONG:
            failed.append(f"--stop-server took {seconds:.0f} s and said: {(r.stdout + r.stderr).strip()[:300]}")
        if zombies() != 2:
            failed.append(f"{zombies()} ended servers are left to this test, not 2: it shows nothing")
    finally:
        kpp("--stop-server")
        shutil.rmtree(directory, ignore_errors=True)
    if failed:
        sys.exit("\n".join("server ends: FAILED: " + f for f in failed))
    print("server ends: a server that has ended is not waited for, whether anybody asks how it did or not")


if __name__ == "__main__":
    main()
