#!/usr/bin/env python3
# stepwin.py SNIPPET KBIN WORK [extra kpp args...]: runs a step snippet's steps through one compile server with
# --verify-incremental (TMPDIR short), printing each step's verify lines and exit code. Extra args e.g. --target windows.
import os, re, subprocess, sys, shutil, time
def server_log_since(since, last):
    logs = os.path.join(os.environ.get("TMPDIR", "/tmp"), f"kpp-server-{os.getuid()}")
    lines = []
    try:
        names = [n for n in os.listdir(logs) if n.endswith(".log")]
    except OSError:
        return lines
    for name in names:
        log = os.path.join(logs, name)
        try:
            if os.path.getmtime(log) < since - 2:
                continue
            text = open(log, encoding="utf-8", errors="replace").read().splitlines()
        except OSError:
            continue
        mine, keep = [], False
        for line in text:
            try:
                keep = time.mktime(time.strptime(line[:19], "%Y-%m-%d %H:%M:%S")) + float("0" + line[19:23]) >= since - 1
            except ValueError:
                pass
            if keep:
                mine.append(line)
        if any(line.endswith("the last " + last) for line in mine):
            lines += mine
    return lines
path, kbin, work = sys.argv[1], sys.argv[2], sys.argv[3]
extra = sys.argv[4:]
text = open(path, encoding="utf-8").read().replace("\r\n", "\n")
m = re.search(r"^// kpp:(.*)$", text, flags=re.M)
hdr = m.group(1).split() if m else []
parts = re.split(r"^//--- step:?[ \t]*(.*)$", text, flags=re.M)
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)
source = os.path.join(work, "main.kpp")
exe = os.path.join(work, "steps.exe")
comp = os.path.join(work, "main.files")
has_files = re.search(r"^//--- file:", text, flags=re.M) is not None
args = ["--quiet", *hdr, *extra, "--exe", exe, source, *([comp] if has_files else [])]
env = dict(os.environ)
env.setdefault("KPP_CLANG", "/usr/bin/clang-19")
for i in range(1, len(parts), 2):
    title, body = parts[i].strip(), parts[i + 1]
    sections = re.split(r"^//--- file:[ \t]*(\S+)[ \t]*$", body, flags=re.M)
    body, files = sections[0], {sections[k]: sections[k + 1] for k in range(1, len(sections), 2)}
    stamps = re.search(r"^//\s*stamps:\s*kept\s*$", body, flags=re.M) is not None
    if has_files:
        body = re.sub(r"^//\s*stamps:.*\n?", "", body, flags=re.M)
        body = re.sub(r"^//\s*(expect|error|log):.*$", "", body, flags=re.M)
    open(source, "w", encoding="utf-8", newline="\n").write(body.lstrip("\n"))
    if has_files:
        os.makedirs(comp, exist_ok=True)
        for name in os.listdir(comp):
            if name not in files:
                os.remove(os.path.join(comp, name))
        for name, content in files.items():
            t = os.path.join(comp, name)
            content = content.lstrip("\n")
            if not os.path.exists(t) or open(t, encoding="utf-8", newline="").read() != content:
                before = os.stat(t) if stamps and os.path.exists(t) else None
                open(t, "w", encoding="utf-8", newline="\n").write(content)
                if before:
                    os.utime(t, ns=(before.st_atime_ns, before.st_mtime_ns))
    started = time.time()
    c = subprocess.run([kbin, "--server", *([] if os.environ.get("NOVERIFY") else ["--verify-incremental"]), *args], env=env, capture_output=True, text=True, errors="replace", timeout=300)
    out = c.stdout + c.stderr
    v = [l for l in out.splitlines() if "verify-incremental" in l] + [l for l in out.splitlines() if "error:" in l and "verify-incremental" not in l]
    if i > 1 and re.search(r"^// steps: incremental", text, flags=re.M):
        for l in server_log_since(started, args[-1]):
            m = re.search(r"(not incremental: .*|codegen in full: .*|rebuildLLVM declined .*)", l)
            if m:
                v.insert(0, "NOT-INCREMENTAL " + m.group(1)[:150])
    print(f"step {(i+1)//2} ({title}): exit {c.returncode}; " + (" | ".join(v[:4]) if v else "-"))
    if os.environ.get("RUN") and c.returncode == 0 and os.path.exists(exe):
        r = subprocess.run([exe], capture_output=True, text=True, errors="replace", timeout=60)
        print("  ran: " + r.stdout.strip().replace("\n", " / ") + (f" (exit {r.returncode})" if r.returncode else ""))
    if os.environ.get("SNAP"):
        snap = os.path.join(os.path.dirname(work.rstrip("/")), os.path.basename(work.rstrip("/")) + f"-snap{(i+1)//2}")
        shutil.rmtree(snap, ignore_errors=True); os.makedirs(snap)
        for n in os.listdir(work):
            if n.endswith((".ll", ".hash", ".kept")):
                shutil.copy2(os.path.join(work, n), snap)
    if os.environ.get("STOP_AT") and (i+1)//2 == int(os.environ["STOP_AT"]):
        break
subprocess.run([kbin, "--stop-server", *args], env=env, capture_output=True)
