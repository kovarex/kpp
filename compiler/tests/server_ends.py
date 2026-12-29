#!/usr/bin/env python3
"""server_ends.py KPP: a compile server that has ended while nobody asks how is seen to have ended (Linux).

The process that starts a server is gone when the server ends, so its end is reported to the system's first process, which in
a container is any program: one that never asks leaves the ended server as a zombie, and `--stop-server` waited a minute for it
to go. This test takes that program's place (PR_SET_CHILD_SUBREAPER) and asks for nothing:
- `--stop-server` returns once the server has ended;
- a build whose server crashes goes on by itself.
Then it asks at once, as a system's first process does, and the server goes while `--stop-server` has the file open that says
whether it is a zombie: that is an end as any other."""
import ctypes, os, re, resource, shutil, subprocess, sys, tempfile, threading, time

KPP = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "build", "kpp"))
PR_SET_CHILD_SUBREAPER = 36
LONG = 20 # seconds: less than what kpp waits for a server that does not end, more than any end takes

# A library for LD_PRELOAD: a process's /proc/PID/stat, opened, is handed over when that process is gone (HELD_FILE says so).
HOLDS_THE_FILE = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef FILE* Open(const char*, const char*);

static FILE* held(FILE* file, const char* path)
{
  int pid = 0, length = 0;
  if (!file || sscanf(path, "/proc/%d/stat%n", &pid, &length) != 1 || length == 0)
    return file;
  for (int i = 0; i < 1000 && kill(pid, 0) == 0; ++i)
    usleep(10000);
  FILE* said = ((Open*)dlsym(RTLD_NEXT, "fopen"))(getenv("HELD_FILE"), "w");
  fputs(kill(pid, 0) == 0 ? "the process runs" : "the process is gone", said);
  fclose(said);
  return file;
}

FILE* fopen(const char* path, const char* mode) { return held(((Open*)dlsym(RTLD_NEXT, "fopen"))(path, mode), path); }
FILE* fopen64(const char* path, const char* mode) { return held(((Open*)dlsym(RTLD_NEXT, "fopen64"))(path, mode), path); }
"""


def children():
    """This process's children, and whether each has ended."""
    found = {}
    for pid in filter(str.isdigit, os.listdir("/proc")):
        try:
            fields = open(f"/proc/{pid}/stat").read().rpartition(")")[2].split()
        except OSError:
            continue
        if int(fields[1]) == os.getpid():
            found[int(pid)] = fields[0] == "Z"
    return found


def main():
    # (the servers that crash here leave no core dump, which a desktop may show as a crash: with a limit of one byte the kernel gives
    # it to no handler either; a limit of none cannot be raised)
    if resource.getrlimit(resource.RLIMIT_CORE)[1] != 0:
        resource.setrlimit(resource.RLIMIT_CORE, (1, 1))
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
        zombies = sum(children().values())
        if zombies != 2:
            failed.append(f"{zombies} ended servers are left to this test, not 2: it shows nothing")
        library, held = os.path.join(directory, "held.so"), os.path.join(directory, "held.txt")
        clang = re.search(r"^toolchain: (.+?) \(", subprocess.run([KPP, "--version"], capture_output=True, text=True).stdout, re.M).group(1)
        subprocess.run([clang, "-shared", "-fPIC", "-x", "c", "-", "-o", library, "-ldl"], input=HOLDS_THE_FILE, text=True, check=True)
        for _ in range(20): # (a server may be gone before anything is asked about it)
            kpp("--server")
            for pid in [pid for pid, ended in children().items() if not ended]:
                threading.Thread(target=os.waitpid, args=(pid, 0), daemon=True).start()
            r, seconds = kpp("--stop-server", LD_PRELOAD=library, HELD_FILE=held)
            if r.returncode != 0 or "compile server stopped" not in r.stdout or seconds > LONG:
                failed.append(f"--stop-server of a server that goes as it is looked at took {seconds:.0f} s: exit {r.returncode}: {(r.stdout + r.stderr).strip()[:300]}")
            if os.path.exists(held):
                break
        if not os.path.exists(held) or open(held).read() != "the process is gone":
            print("server ends: no server went as it was looked at: that shows nothing here")
    finally:
        kpp("--stop-server")
        shutil.rmtree(directory, ignore_errors=True)
    if failed:
        sys.exit("\n".join("server ends: FAILED: " + f for f in failed))
    print("server ends: a server that has ended is not waited for, whether anybody asks how it did or not")


if __name__ == "__main__":
    main()
