#!/usr/bin/env python3
# fuzzm.py: fuzz.py's edits on the spec suite's one-file programs split into several files (each top-level item in turn
# goes to the next file, so code in one file reads declarations of another), each edit made to one file, through one
# compile server, each build after the first checked against a build from scratch (--verify-incremental).
# Env: KBIN, SEED, COUNT, MUTS, JOBS, OUT, FILTER, FILES (files per program, default 3). Findings: OUT/w/NAME/stepN/*.kpp.
import glob, hashlib, os, random, re, shutil, subprocess, sys, time, json
from multiprocessing import Pool
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fuzz
K = os.environ['KBIN']
# A binary without LLVM, which compiles its modules by clang from their texts and so leaves them (.N.ll) for dead_only:
# an LLVM build compiles them in process and writes none (its noise looks like a finding).
KLL = os.environ.get('KBIN_LL', K)
KARGS = os.environ.get('KARGS', '').split()  # extra compiler arguments: --debug-info, --release, --diagnostic-columns
OUT = os.environ.get('OUT', '/tmp/icx/fuzzm/out')
SPEC = fuzz.SPEC
NFILES = int(os.environ.get('FILES', '3'))

def eligible(path):
    if not fuzz.eligible(path):
        return False
    t = open(path, encoding='utf-8', errors='replace').read()
    return not re.search(r'^\s*private\b', t, re.M) # (a file's private name is seen in its file alone)

def split(text):
    lines = text.split('\n')
    hdr = 0
    while hdr < len(lines) and lines[hdr].startswith('//'):
        hdr += 1
    items = [it for it in fuzz.top_items(lines) if it[0] >= hdr]
    files = [[] for _ in range(NFILES)]
    files[0] += lines[:hdr]
    start = hdr
    for n, (s, e) in enumerate(items):
        files[n % NFILES] += lines[start:e + 1] # (the blank lines and comments before an item go with it)
        start = e + 1
    files[(len(items) - 1) % NFILES if items else 0] += lines[start:]
    return ['\n'.join(f).strip('\n') + '\n' for f in files]

def xmove(texts, rng):
    # A top-level item (with the blank lines and comments before it) moved from one file to the end of another, as an item
    # moved to a file of its own is.
    cands = []
    for i, t in enumerate(texts):
        lines = t.split('\n')
        hdr = 0
        while hdr < len(lines) and lines[hdr].startswith('//'):
            hdr += 1
        for (s, e) in fuzz.top_items(lines):
            if s >= hdr and not re.search(r'\bmain\s*\(', lines[s]):
                cands.append((i, s, e))
    if not cands or len(texts) < 2:
        return None, texts
    i, s, e = rng.choice(cands)
    j = rng.choice([x for x in range(len(texts)) if x != i])
    lines = texts[i].split('\n')
    item = lines[s:e + 1]
    del lines[s:e + 1]
    out = list(texts)
    out[i] = '\n'.join(lines).strip('\n') + '\n'
    out[j] = texts[j].rstrip('\n') + '\n\n' + '\n'.join(item) + '\n'
    return f'xmove f{i} line {s + 1} -> f{j}: {item[0].strip()[:50]}', out

def rename(texts, rng, k):
    # A top-level class, enumeration or function renamed in every file: the program the same under other names.
    names = set()
    for t in texts:
        lines = t.split('\n')
        for it in fuzz.top_items(lines):
            l = lines[it[0]]
            m = re.match(r'(?:struct|class|enum class|enum) (\w+)', l)
            if m:
                names.add(m.group(1))
            elif fuzz.is_function(lines, it):
                n = fuzz.fname(l)
                if n and '::' not in l.split('(')[0] and n != 'main':
                    names.add(n)
    names = sorted(n for n in names if not n.startswith('operator') and len(n) > 1)
    if not names:
        return None, texts
    n = rng.choice(names)
    new = f'{n}Rn{k}'
    out = [re.sub(rf'\b{n}\b', new, t) for t in texts]
    if out == list(texts):
        return None, texts
    return f'rename {n} -> {new}', out

OVERRIDE_VIRT = re.compile(r'^  (?:virtual )?(?!.*= 0)(?!.*\bfinal\b)(?!.*~)(?!.*\boperator\b)(?!.*\bstatic\b)(.+?\b(\w+)\s*\([^)]*\)[^{]*?)\s*(override\s*)?\{(.*)\}\s*$')

def override_candidates(texts):
    # (file, derived class item, the base's file and line, the match, the derived class's keyword): a one-line virtual function
    # of a class that a class of the program derives from (its base in any file), which the derived class does not declare.
    heads = {}
    for f, t in enumerate(texts):
        lines = t.split('\n')
        for it in fuzz.top_items(lines):
            m = re.match(r'(class|struct) (\w+)\b', lines[it[0]])
            if m and it[1] > it[0] + 1 and lines[it[0] + 1].strip() == '{':
                heads[m.group(2)] = (f, it)
    cands = []
    for f, t in enumerate(texts):
        lines = t.split('\n')
        for it in fuzz.top_items(lines):
            m = re.match(r'(class|struct) (\w+)\s*:\s*(public\s+)?(\w+)\s*$', lines[it[0]].rstrip())
            if not m or m.group(4) not in heads or m.group(2) not in heads or not lines[it[1]].startswith('}'):
                continue
            bf, b = heads[m.group(4)]
            blines = texts[bf].split('\n')
            for i in range(b[0] + 1, b[1]):
                v = OVERRIDE_VIRT.match(blines[i])
                if v and (blines[i].startswith('  virtual ') or v.group(3)) and not any(re.search(r'\b' + re.escape(v.group(2)) + r'\s*\(', lines[j]) for j in range(it[0] + 1, it[1])):
                    cands.append((f, it, bf, i, v, m.group(1)))
    return cands

def addoverride_multi(texts, rng, k):
    # An override added to a derived class whose base is in another file (fuzz.py's addoverride sees one file's classes).
    cands = override_candidates(texts)
    if not cands:
        return None, texts
    f, it, bf, i, v, key = rng.choice(cands)
    lines = texts[f].split('\n')
    body = re.sub(r'(?<![\w.])\d+(?![\w.])', lambda mm: str(int(mm.group(0)) + k + 1), v.group(4), count=1)
    lines[it[1]:it[1]] = (['public:'] if key == 'class' else []) + [f'  virtual {v.group(1).rstrip()} override {{{body}}}']
    out = list(texts)
    out[f] = '\n'.join(lines)
    return f'f{f}: addoverride {lines[it[0]].strip()[:40]}: {v.group(2)} (base in f{bf})', out

def mutate_one(texts, rng, k):
    if os.environ.get('OVERRIDEMUTS', '0') == '1' and rng.random() < float(os.environ.get('OVERRIDE_RATE', '0.1')):
        what, out = addoverride_multi(texts, rng, k)
        if what:
            return what, out
    if os.environ.get('NEWMUTS', '0') == '1' and rng.random() < 0.1:
        what, out = rename(texts, rng, k)
        if what:
            return what, out
    if os.environ.get('XMOVE', '1') == '1' and rng.random() < 0.15:
        what, out = xmove(texts, rng)
        if what:
            return what, out
    order = list(range(len(texts)))
    rng.shuffle(order)
    for i in order:
        what, t = fuzz.mutate(texts[i], rng, k)
        if what and t != texts[i] and not what.startswith('private'):
            out = list(texts)
            out[i] = t
            return f'f{i}: {what}', out
    return None, texts

def write(src, texts):
    for i, t in enumerate(texts):
        p = os.path.join(src, f'f{i}.kpp')
        if not os.path.exists(p) or open(p, encoding='utf-8').read() != t:
            with open(p, 'w', encoding='utf-8', newline='\n') as f:
                f.write(t)

def dead_only(work, n):
    # A "what it wrote differs" finding at step n: steps 1..n replayed through one server without --verify-incremental and
    # step n built from scratch at the replay's own path; their definitions compared (irdefs.py). The lines it prints: all
    # "only in A:" = the server's build only has definitions more (dead ones left behind): noise.
    case = os.path.join(OUT, 'c', hashlib.sha1(work.encode()).hexdigest()[:10])
    shutil.rmtree(case, ignore_errors=True); os.makedirs(case)
    for m in range(1, n + 1):
        shutil.copytree(os.path.join(work, f'step{m}'), os.path.join(case, f'step{m}'))
    try:
        subprocess.run([sys.executable, '/tmp/icx/fuzz/replaym.py', case], env=dict(os.environ, VERIFY='0', KBIN=KLL, NO_VERSIONS='1'),
                       capture_output=True, timeout=1200)
        srv = os.path.join(case, 'srv'); scr = os.path.join(case, 'replay'); tmp = os.path.join(case, 'st')
        os.rename(scr, srv); os.makedirs(os.path.join(scr, 'src')); os.makedirs(tmp)
        for f in glob.glob(os.path.join(case, f'step{n}', '*.kpp')):
            shutil.copy(f, os.path.join(scr, 'src'))
        subprocess.run([KLL, *KARGS, '--quiet', '--exe', os.path.join(scr, 'main.out'), os.path.join(scr, 'src')],
                       env=dict(os.environ, TMPDIR=tmp, KPP_CLANG='/usr/bin/clang-19'), capture_output=True, timeout=600)
        r = subprocess.run([sys.executable, '/tmp/icx/tools/irdefs.py', os.path.join(srv, 'main.out'),
                            os.path.join(scr, 'main.out')], capture_output=True, text=True, timeout=600)
        if r.stdout.strip():
            return r.stdout.splitlines()
        # The same definitions: the declarations compared (a C function's declare line left in modules once its last use
        # went, seed 127: noise as dead definitions are; any other difference stays a finding).
        r = subprocess.run([sys.executable, '/tmp/icx/tools/irdecls.py', os.path.join(srv, 'main.out'),
                            os.path.join(scr, 'main.out')], capture_output=True, text=True, timeout=600)
        return [l.replace('only in A: ', 'only in A: declare ') for l in r.stdout.splitlines()] or ['same definitions and declarations']
    except subprocess.TimeoutExpired:
        return ['timeout']
    finally:
        shutil.rmtree(case, ignore_errors=True)

def run_one(args):
    path, seed, muts, wid = args
    rng = random.Random(f'{seed}:{path}:split')
    name = os.path.relpath(path, SPEC).replace('/', '.')[:-4]
    work = os.path.join(OUT, 'w', name)
    shutil.rmtree(work, ignore_errors=True); os.makedirs(work)
    tmp = os.path.join(OUT, 't', hashlib.sha1(name.encode()).hexdigest()[:10]); shutil.rmtree(tmp, ignore_errors=True); os.makedirs(tmp)
    env = dict(os.environ, TMPDIR=tmp, KPP_CLANG='/usr/bin/clang-19')
    src = os.path.join(work, 'src'); os.makedirs(src)
    exe = os.path.join(work, 'main.out')
    arguments = KARGS + ['--quiet', '--exe', exe, src]
    original = split(open(path, encoding='utf-8').read().replace('\r\n', '\n'))
    steps = [('original', original)]
    texts = original
    for k in range(muts):
        what, texts = mutate_one(texts, rng, k)
        if what:
            steps.append((what, texts))
    steps.append(('undone', original))
    findings, log, noise = [], [], []
    try:
        for n, (what, ts) in enumerate(steps):
            write(src, ts)
            t0 = time.time()
            try:
                c = subprocess.run([K, '--server', '--verify-incremental', *arguments], env=env, capture_output=True, text=True, errors='replace', timeout=300)
            except subprocess.TimeoutExpired:
                findings.append(f'step {n + 1} ({what}): timeout'); break
            out = c.stdout + c.stderr
            log.append(f'step {n + 1} ({what}): exit {c.returncode}, {time.time() - t0:.1f} s')
            bad = [l.strip() for l in out.splitlines() if '--verify-incremental:' in l or 'ended without finishing' in l]
            if bad or c.returncode not in (0, 1):
                findings.append(f'step {n + 1} ({what}): exit {c.returncode}: ' + ' | '.join(bad)[:400])
                for m, (w2, t2) in enumerate(steps[:n + 1]):
                    d = os.path.join(work, f'step{m + 1}'); os.makedirs(d, exist_ok=True)
                    for i, t in enumerate(t2):
                        with open(os.path.join(d, f'f{i}.kpp'), 'w', encoding='utf-8', newline='\n') as f:
                            f.write(t)
                with open(os.path.join(work, f'step{n + 1}.out'), 'w') as f:
                    f.write(out)
                if bad and c.returncode == 1 and all('what it wrote differs' in b for b in bad):
                    lines = dead_only(work, n + 1)
                    if lines and all(l.startswith('only in A:') for l in lines):
                        noise.append(findings.pop() + ' [dead definitions left: ' + ', '.join(l[12:] for l in lines)[:300] + ']')
                break
    finally:
        try:
            subprocess.run([K, '--stop-server', *arguments], env=env, capture_output=True, timeout=180)
        except subprocess.TimeoutExpired:
            findings.append('harness: --stop-server took over 180 s')
    reasons = []
    for lf in glob.glob(os.path.join(tmp, 'kpp-server-*', '*.log')):
        for l in open(lf, errors='replace'):
            m = re.search(r'build (\d+): (not incremental: .*|codegen in full: .*)', l)
            if m:
                reasons.append(m.group(1) + ' ' + re.sub(r'/\S*/(f\d+\.kpp)', r'\1', m.group(2))[:200])
    if not findings:
        shutil.rmtree(work, ignore_errors=True)
    shutil.rmtree(tmp, ignore_errors=True)
    return {'snippet': name, 'findings': findings, 'noise': noise, 'steps': [s[0] for s in steps], 'log': log, 'reasons': reasons}

if __name__ == '__main__':
    seed = int(os.environ.get('SEED', '1')); count = int(os.environ.get('COUNT', '20')); muts = int(os.environ.get('MUTS', '2'))
    jobs = int(os.environ.get('JOBS', '4')); flt = os.environ.get('FILTER', '')
    os.makedirs(OUT, exist_ok=True)
    paths = sorted(p for p in glob.glob(SPEC + '/**/*.kpp', recursive=True) if flt in p and eligible(p))
    if os.environ.get('FOCUS') == 'override': # (only snippets with an override to take out or one to add: few have either)
        paths = [p for p in paths if override_candidates([open(p, encoding='utf-8', errors='replace').read()]) or
                 re.search(r'^  (?!.*~)[^=;]*\)\s*(const\s*)?override\b[^;]*\{.*\}\s*$', open(p, encoding='utf-8', errors='replace').read(), re.M)]
    if os.environ.get('FOCUS') == 'template': # (snippets with a function template to take out or copy, or a function a template overloads)
        paths = [p for p in paths if re.search(r'^template<.*\n(?!(class|struct|union|using|concept) )[^\n]*\(', open(p, encoding='utf-8', errors='replace').read(), re.M) or
                 re.search(r'^(?:constexpr |private )*(i8|i16|i32|i64|u8|u16|u32|u64|usize|int|long|unsigned)\s+(?!main\b)\w+\s*\(\s*(i8|i16|i32|i64|u8|u16|u32|u64|usize|int|long|unsigned)\s+\w+\s*\)\s*$',
                           open(p, encoding='utf-8', errors='replace').read(), re.M)]
    if os.environ.get('FOCUS') == 'enum': # (only snippets with an enum class whose enumerators the enum mutations edit)
        paths = [p for p in paths if re.search(r'^(private )?enum class \w+', open(p, encoding='utf-8', errors='replace').read(), re.M)]
    if os.environ.get('FOCUS') == 'virtual': # (only snippets with a class's virtual function, beside which addvirtual adds one)
        paths = [p for p in paths if re.search(r'^  virtual (?!.*~)', open(p, encoding='utf-8', errors='replace').read(), re.M)]
    rng = random.Random(seed)
    rng.shuffle(paths)
    paths = paths[:count]
    if os.environ.get('SKIP_DONE') == '1' and os.path.exists(os.path.join(OUT, f'results-{seed}.jsonl')):
        done = {json.loads(l)['snippet'] for l in open(os.path.join(OUT, f'results-{seed}.jsonl')) if l.strip()}
        paths = [p for p in paths if os.path.relpath(p, SPEC).replace('/', '.')[:-4] not in done]
    print(f'{len(paths)} snippets in {NFILES} files each, seed {seed}, {muts} edits each' + (f', arguments {" ".join(KARGS)}' if KARGS else ''), flush=True)
    found = 0
    with Pool(jobs) as pool, open(os.path.join(OUT, f'results-{seed}.jsonl'), 'a') as res:
        for r in pool.imap_unordered(run_one, [(p, seed, muts, i % jobs) for i, p in enumerate(paths)]):
            res.write(json.dumps(r) + '\n'); res.flush()
            if r['findings']:
                found += 1
                print('FINDING', r['snippet'], r['steps'], r['findings'], flush=True)
            elif r['noise']:
                print('NOISE', r['snippet'], r['noise'], flush=True)
    print(f'done: {found} finding(s)', flush=True)
