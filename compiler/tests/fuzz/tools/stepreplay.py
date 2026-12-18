#!/usr/bin/env python3
# stepreplay.py SNIPPET WORK [N]: a step snippet's steps 1..N built through one server (KBIN; VERIFY=1 adds
# --verify-incremental), then step N built from scratch in WORK/scratch; the .ll files of both compared (IR diff summary).
import os, re, sys, subprocess, shutil, filecmp
snippet, work = sys.argv[1], sys.argv[2]
N = int(sys.argv[3]) if len(sys.argv) > 3 else 999
K = os.environ["KBIN"]
env = dict(os.environ, KPP_CLANG="/usr/bin/clang-19", TMPDIR=os.path.join(work, "tmp"))
os.makedirs(env["TMPDIR"], exist_ok=True)
text = open(snippet).read().replace("\r\n", "\n")
parts = re.split(r"^//--- step:?[ \t]*(.*)$", text, flags=re.M)
def write_step(dirpath, body):
    sections = re.split(r"^//--- file:[ \t]*(\S+)[ \t]*$", body, flags=re.M)
    main, files = sections[0], {sections[k]: sections[k + 1] for k in range(1, len(sections), 2)}
    main = re.sub(r"^//\s*(expect|error|log):.*$", "", main, flags=re.M)
    os.makedirs(os.path.join(dirpath, "files"), exist_ok=True)
    def put(p, c):
        c = c.lstrip("\n")
        if not os.path.exists(p) or open(p).read() != c:
            open(p, "w", newline="\n").write(c)
    put(os.path.join(dirpath, "main.kpp"), main)
    for name in os.listdir(os.path.join(dirpath, "files")):
        if name not in files:
            os.remove(os.path.join(dirpath, "files", name))
    for name, c in files.items():
        put(os.path.join(dirpath, "files", name), c)
    return re.findall(r"^//\s*expect:[ \t]?(.*)$", main if False else body, flags=re.M)
srv = os.path.join(work, "server")
verify = ["--verify-incremental"] if os.environ.get("VERIFY", "0") == "1" else []
steps = [(parts[i].strip(), parts[i + 1]) for i in range(1, len(parts), 2)][:N]
for n, (title, body) in enumerate(steps, 1):
    expect = write_step(srv, body)
    c = subprocess.run([K, "--server", *verify, "--quiet", "--exe", os.path.join(srv, "out"), os.path.join(srv, "main.kpp"), os.path.join(srv, "files")],
                       env=env, capture_output=True, text=True)
    r = subprocess.run([os.path.join(srv, "out")], capture_output=True, text=True) if c.returncode == 0 else None
    got = r.stdout.strip().split("\n") if r else ["(build failed: " + (c.stdout + c.stderr).strip()[:300] + ")"]
    print(f"step {n} ({title}): {'OK' if got == expect else 'WRONG'} {got if got != expect else ''}")
subprocess.run([K, "--stop-server", "--quiet", "--exe", os.path.join(srv, "out"), os.path.join(srv, "main.kpp"), os.path.join(srv, "files")], env=env, capture_output=True)
scr = os.path.join(work, "scratch")
shutil.rmtree(scr, ignore_errors=True)
write_step(scr, steps[-1][1])
c = subprocess.run([K, "--no-server", "--quiet", "--exe", os.path.join(scr, "out"), os.path.join(scr, "main.kpp"), os.path.join(scr, "files")], env=env, capture_output=True, text=True)
print("scratch build exit", c.returncode, (c.stdout + c.stderr).strip()[:300])
for f in sorted(os.listdir(srv)):
    if f.endswith(".ll") and os.path.exists(os.path.join(scr, f.replace(".ll", ".ll"))):
        a, b = os.path.join(srv, f), os.path.join(scr, f)
        if not filecmp.cmp(a, b, shallow=False):
            print("differs:", f)
