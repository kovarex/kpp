#!/usr/bin/env python3
"""pair.py: two kpps compared on the game, interleaved (A B, B A, ...): time, CPU and memory.
usage: pair.py KPP_A KPP_B GAME_A GAME_B OUT [--full N] [--server N] [--query N] [--release N] [--settle SECONDS]
GAME_A and GAME_B are two checkouts of the same game commit, one per kpp, so neither kpp reads the other's build/.
Raw rows go to OUT/rows.jsonl, each command's output to OUT/*.log; report.py reads them."""
import argparse, json, os, shutil, subprocess, sys, time
p = argparse.ArgumentParser()
for a in ("kppA", "kppB", "gameA", "gameB", "out"): p.add_argument(a)
for a in ("full", "server", "query", "release"): p.add_argument("--" + a, type=int, default=0)
p.add_argument("--settle", type=float, default=42)  # the PR's trim comes 30 s after a request, looked at every 2 s
a = p.parse_args()
K = {"A": os.path.realpath(a.kppA), "B": os.path.realpath(a.kppB)}
G = {"A": os.path.realpath(a.gameA), "B": os.path.realpath(a.gameB)}
OUT = os.path.realpath(a.out); os.makedirs(OUT, exist_ok=True)
TMP = {s: os.path.join(OUT, "tmp" + s) for s in "AB"}
for s in "AB": os.makedirs(TMP[s], exist_ok=True)
rows = open(OUT + "/rows.jsonl", "a")
BODY = ("src/Util/SystemUtil.kpp", "(readlink failed)", "(readlink failed now)")
INLINE = ("src/Util/MapPosition.kpp",
          "MapPosition operator+(const MapPosition& other) const { return MapPosition(this.x + other.x, this.y + other.y); }",
          "MapPosition operator+(const MapPosition& other) const { return MapPosition(other.x + this.x, this.y + other.y); }")
SET = ["--set", "buildNumber=87995"]

def env(s):
    e = {k: v for k, v in os.environ.items() if not k.startswith("KPP_") or k == "KPP_CLANG"}
    e["TMPDIR"] = TMP[s]; return e

def servers(s):
    """The processes running side s's kpp (its compile servers, once no build of ours runs)."""
    out = []
    for d in os.listdir("/proc"):
        if d.isdigit():
            try:
                if os.readlink(f"/proc/{d}/exe") == K[s]: out.append(int(d))
            except OSError: pass
    return out

def cpu(pid):
    f = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
    return (int(f[11]) + int(f[12]) + int(f[13]) + int(f[14])) / os.sysconf("SC_CLK_TCK")

def memory(s, what, r):
    got = {"Rss": 0, "Pss": 0, "VmHWM": 0, "n": 0}
    for pid in servers(s):
        got["n"] += 1
        for line in open(f"/proc/{pid}/smaps_rollup"):
            k = line.split(":")[0]
            if k in ("Rss", "Pss"): got[k] += int(line.split()[1]) / 1024
        for line in open(f"/proc/{pid}/status"):
            if line.startswith("VmHWM"): got["VmHWM"] += int(line.split()[1]) / 1024
    note(kind="memory", side=s, what=what, round=r, **got)

def note(**row):
    rows.write(json.dumps(row) + "\n"); rows.flush()
    print(" ".join(f"{k}={v:.3f}" if isinstance(v, float) else f"{k}={v}" for k, v in row.items()), flush=True)

def run(s, what, r, args, measure=True):
    before = {pid: cpu(pid) for pid in servers(s)}
    log = open(f"{OUT}/{what}-{r}-{s}.log", "w")
    t = time.monotonic()
    c = subprocess.Popen([K[s]] + args, cwd=G[s], env=env(s), stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
    _, status, use = os.wait4(c.pid, 0)
    wall = time.monotonic() - t; c.returncode = os.waitstatus_to_exitcode(status)
    used = use.ru_utime + use.ru_stime
    used += sum(cpu(pid) - before.get(pid, 0) for pid in servers(s))
    if c.returncode:
        sys.exit(f"{what} {r} {s}: exit {c.returncode}, see {log.name}\n" + open(log.name).read()[-1500:])
    if measure: note(kind="run", side=s, what=what, round=r, wall=wall, cpu=used, peakMB=use.ru_maxrss / 1024)

def edit(s, e, back=False):
    path = os.path.join(G[s], e[0]); text = open(path, newline="").read()
    old, new = (e[2], e[1]) if back else (e[1], e[2])
    if text.count(old) != 1: sys.exit(f"{path}: {text.count(old)} of {old!r}")
    open(path, "w", newline="").write(text.replace(old, new))

def restore():
    for s in "AB":
        for e in (BODY, INLINE):
            text = open(os.path.join(G[s], e[0]), newline="").read()
            if e[2] in text: edit(s, e, back=True)

def clean(s):
    for d in ("build", "bin"): shutil.rmtree(os.path.join(G[s], d), ignore_errors=True)
    os.sync(); time.sleep(1)

def stop(s):
    subprocess.run([K[s], "--stop-all-servers"], cwd=G[s], env=env(s), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(100):
        if not servers(s): return
        time.sleep(0.1)
    sys.exit(f"{s}'s compile server does not stop")

def order(r): return "AB" if r % 2 else "BA"

DEBUG = ["factorio", "debug"] + SET
restore()
try:
    for s in "AB": stop(s)
    for r in range(0, a.full + 1 if a.full else 0):  # round 0 fills the caches, not counted
        for s in order(r):
            clean(s); run(s, "full-debug", r, DEBUG + ["--no-server"], r > 0)
    for r in range(1, a.server + 1):
        for s in order(r):
            run(s, "server-first", r, DEBUG)
            memory(s, "build server, just built", r); time.sleep(a.settle); memory(s, "build server, idle", r)
            for name, e in (("body", BODY), ("inline", INLINE)):
                edit(s, e); run(s, name + " edit after idle", r, DEBUG); time.sleep(1)
                edit(s, e, True); run(s, name + " edit at once", r, DEBUG); time.sleep(a.settle)
            memory(s, "build server, idle after edits", r); stop(s)
    for r in range(1, a.query + 1):
        for s in order(r):
            run(s, "query-first", r, ["query", "check"])
            memory(s, "query server, just checked", r); time.sleep(a.settle); memory(s, "query server, idle", r)
            for name, e in (("body", BODY), ("inline", INLINE)):
                edit(s, e); run(s, name + " query check after idle", r, ["query", "check"]); time.sleep(1)
                edit(s, e, True); run(s, name + " query check at once", r, ["query", "check"]); time.sleep(a.settle)
            run(s, "query references", r, ["query", "references", "MapPosition::operator+"])
            memory(s, "query server, idle after edits", r); stop(s)
    for r in range(1, a.release + 1):
        for s in order(r):
            clean(s); run(s, "full-release", r, ["factorio", "release"] + SET + ["--no-server"])
finally:
    restore()
    for s in "AB": stop(s)
