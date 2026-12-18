#!/usr/bin/env python3
# fuzz.py: random edits of the spec suite's one-file programs through one compile server, each build after the first
# checked against a build from scratch (--verify-incremental). Env: KBIN (kpp), SEED, COUNT (snippets), MUTS (edits per
# snippet, applied one on another, then all undone), JOBS, OUT, FILTER (substring of the snippet path).
import glob, hashlib, os, random, re, shutil, subprocess, sys, time, json
from multiprocessing import Pool
K = os.environ['KBIN']
# A binary without LLVM, which compiles its modules by clang from their texts and so leaves them (.N.ll) for dead_only:
# an LLVM build compiles them in process and writes none (its noise looks like a finding).
KLL = os.environ.get('KBIN_LL', K)
KARGS = os.environ.get('KARGS', '').split()  # extra compiler arguments: --debug-info, --release, --diagnostic-columns
OUT = os.environ.get('OUT', '/tmp/icx/fuzz/out')
SPEC = os.environ.get('SPEC', '/home/user/wt-fuzz/compiler/tests/spec')
BANNED = re.compile(r"^//\s*(error|warning|no-warning|run|test|exit|kpp|target|arch|this|steps|env|pending[^:]*|factorio):", re.M)

def eligible(path):
    t = open(path, encoding='utf-8', errors='replace').read()
    if '//---' in t or BANNED.search(t) or not os.path.exists(path[:-4] + '.expected') or 'int main' not in t:
        return False
    if 'extern "C"' in t or 'import ' in t:
        return False
    return True

def top_items(lines):
    items, i, n = [], 0, len(lines)
    while i < n:
        l = lines[i]
        if not l.strip() or l[0] in ' \t{}#' or l.startswith('//'):
            i += 1
            continue
        start, depth = i, l.count('{') - l.count('}')
        s = l.rstrip()
        if depth == 0 and (s.endswith(';') or s.endswith('}')):
            items.append((start, i)); i += 1; continue
        j = i + 1
        while j < n:
            depth += lines[j].count('{') - lines[j].count('}')
            if depth <= 0 and lines[j].startswith('}'):
                break
            j += 1
        items.append((start, min(j, n - 1)))
        i = j + 1
    return items

DATA = re.compile(r'^  (?!return\b|using\b|static\b|friend\b|virtual\b|typedef\b|public\b|private\b|protected\b|//)[A-Za-z_][\w:<>, *&]*\s+\w+(\[[^\]]*\])?(\s*=\s*[^;(){}]*)?;\s*$')
KW = ('class ', 'struct ', 'enum ', 'union ', 'namespace ', 'using ', 'template', 'test ', 'suite ', 'flags ', 'static_assert', 'private class', 'private struct', 'private enum', 'extern', 'config ')
def is_function(lines, it):
    first = lines[it[0]]
    body = '\n'.join(lines[it[0]:it[1] + 1])
    return '(' in first and '{' in body and not first.startswith(KW) and not re.match(r'\s*(int|i32)\s+main\s*\(', first) and 'operator' not in first

def fname(line):
    m = re.search(r'(\w+)\s*\(', line)
    return m.group(1) if m else None

def mutate(text, rng, k):
    lines = text.split('\n')
    hdr = 0
    while hdr < len(lines) and lines[hdr].startswith('//'):
        hdr += 1
    items = [it for it in top_items(lines) if it[0] >= hdr]
    funcs = [it for it in items if is_function(lines, it)]
    weights = {'lit': 3, 'blank': 2, 'comment_in_body': 2, 'dupfn': 2, 'addfn': 2, 'addcall': 2, 'member': 2, 'string': 2, 'type': 2,
               'swap': 2, 'private': 2, 'delitem': 1, 'delline': 1, 'constexpr': 1, 'static_assert': 1}
    if os.environ.get('NEWMUTS', '0') == '1':
        weights.update({'swapmember': 2, 'memberfirst': 2, 'addenum': 2})
    if os.environ.get('NEWMUTS', '0') == '1' or os.environ.get('LAYOUTMUTS', '0') == '1':
        weights.update({'virtualize': 2, 'addbase': 2, 'membertype': 2, 'alignmember': 1})
    if os.environ.get('OVERRIDEMUTS', '0') == '1':
        weights.update({'addoverride': 4, 'deloverride': 3})
    if os.environ.get('CLASSMUTS', '0') == '1':
        weights.update({'baseaccess': 3, 'final': 2, 'addconst': 3, 'addnsconst': 3, 'delconst': 2})
    if os.environ.get('VIRTUALMUTS', '0') == '1':
        weights.update({'addvirtual': 5, 'delvirtual': 3})
    if os.environ.get('TEMPLATEMUTS', '0') == '1':
        weights.update({'addtemplate': 4, 'deltemplate': 3, 'duptemplate': 2, 'overloadtemplate': 4})
    if os.environ.get('ENUMMUTS', '0') == '1':
        weights.update({'addenum': 3, 'addenumend': 4, 'delenum': 4, 'revalue': 3, 'swapenum': 2})
    kinds = list(weights)
    for _ in range(30):
        kind = rng.choices(kinds, [weights[x] for x in kinds])[0]
        if kind == 'lit':
            cands = [(i, m) for i in range(hdr, len(lines)) if not lines[i].lstrip().startswith('//') for m in re.finditer(r'(?<![\w.])\d+(?![\w.])', lines[i])]
            if not cands: continue
            i, m = rng.choice(cands)
            v = int(m.group(0)); nv = str(v + rng.choice([1, 2, 7]))
            lines[i] = lines[i][:m.start()] + nv + lines[i][m.end():]
            return kind + f' line {i + 1}: {m.group(0)} -> {nv}', '\n'.join(lines)
        if kind == 'blank':
            i = rng.randrange(hdr, len(lines) + 1)
            lines.insert(i, rng.choice(['', '// fuzz']))
            return kind + f' at line {i + 1}', '\n'.join(lines)
        if kind == 'comment_in_body':
            cands = [i for i in range(hdr, len(lines)) if lines[i].startswith('  ') and lines[i].strip() and not lines[i].strip().startswith('//')]
            if not cands: continue
            i = rng.choice(cands)
            lines.insert(i, '  // fuzz')
            return kind + f' at line {i + 1}', '\n'.join(lines)
        if kind == 'delline':
            cands = [i for i in range(hdr, len(lines)) if lines[i].startswith('  ') and lines[i].rstrip().endswith(';')]
            if not cands: continue
            i = rng.choice(cands)
            gone = lines.pop(i)
            return kind + f' line {i + 1}: {gone.strip()[:60]}', '\n'.join(lines)
        if kind == 'dupfn':
            if not funcs: continue
            it = rng.choice(funcs)
            name = fname(lines[it[0]])
            if not name or '::' in lines[it[0]].split('(')[0]: continue
            copy = lines[it[0]:it[1] + 1]
            copy[0] = copy[0].replace(name + '(', f'{name}Fz{k}(', 1)
            lines[it[1] + 1:it[1] + 1] = [''] + copy
            return kind + f' {name} -> {name}Fz{k}', '\n'.join(lines)
        if kind == 'delitem':
            cands = [it for it in items if not re.search(r'\bmain\s*\(', lines[it[0]])]
            if not cands: continue
            it = rng.choice(cands)
            what = lines[it[0]].strip()[:60]
            del lines[it[0]:it[1] + 1]
            return kind + f' lines {it[0] + 1}-{it[1] + 1}: {what}', '\n'.join(lines)
        if kind == 'private':
            cands = [it for it in funcs if not lines[it[0]].startswith('private') and '::' not in lines[it[0]].split('(')[0]]
            if not cands: continue
            it = rng.choice(cands)
            lines[it[0]] = 'private ' + lines[it[0]]
            return kind + f' {fname(lines[it[0]])}', '\n'.join(lines)
        if kind == 'swap':
            if len(items) < 2: continue
            a = rng.randrange(len(items) - 1)
            (s1, e1), (s2, e2) = items[a], items[a + 1]
            block1, mid, block2 = lines[s1:e1 + 1], lines[e1 + 1:s2], lines[s2:e2 + 1]
            lines[s1:e2 + 1] = block2 + mid + block1
            return kind + f' lines {s1 + 1} and {s2 + 1}', '\n'.join(lines)
        if kind == 'type':
            swaps = {'i32': 'i64', 'i64': 'i32', 'u8': 'u16', 'u32': 'u64', 'f32': 'f64', 'f64': 'f32', 'u16': 'u32', 'usize': 'u64'}
            cands = [(i, m) for i in range(hdr, len(lines)) if not lines[i].lstrip().startswith('//') for m in re.finditer(r'\b(i32|i64|u8|u32|f32|f64|u16|usize)\b', lines[i])]
            if not cands: continue
            i, m = rng.choice(cands)
            lines[i] = lines[i][:m.start()] + swaps[m.group(1)] + lines[i][m.end():]
            return kind + f' line {i + 1}: {m.group(1)} -> {swaps[m.group(1)]}', '\n'.join(lines)
        if kind == 'member':
            cands = [it for it in items if re.match(r'(struct|class) \w+', lines[it[0]]) and it[1] > it[0] and lines[it[1]].startswith('}')]
            if not cands: continue
            it = rng.choice(cands)
            lines.insert(it[1], f'  i32 fuzzMember{k} = {k + 3};')
            return kind + f' in {lines[it[0]].strip()[:40]}', '\n'.join(lines)
        if kind == 'string':
            cands = [(i, m) for i in range(hdr, len(lines)) if not lines[i].lstrip().startswith('//') for m in re.finditer(r'"([^"\\]*)"', lines[i])]
            if not cands: continue
            i, m = rng.choice(cands)
            lines[i] = lines[i][:m.end() - 1] + 'z' + lines[i][m.end() - 1:]
            return kind + f' line {i + 1}', '\n'.join(lines)
        if kind in ('addfn', 'addcall'):
            pos = rng.choice([it[0] for it in items] + [len(lines)]) if items else len(lines)
            fn = [f'i32 fuzzExtra{k}(i32 x)', '{', f'  return x + {k + 1};', '}', '']
            lines[pos:pos] = fn
            if kind == 'addcall':
                mains = [i for i in range(len(lines)) if re.match(r'(int|i32) main\s*\(', lines[i])]
                if mains and mains[0] + 2 < len(lines) and lines[mains[0] + 1].startswith('{'):
                    lines.insert(mains[0] + 2, f'  std::println("fuzz ", fuzzExtra{k}(3));')
            return kind + f' at line {pos + 1}', '\n'.join(lines)
        if kind == 'constexpr':
            cands = [it for it in funcs if not lines[it[0]].startswith(('constexpr', 'private', 'consteval'))]
            if not cands: continue
            it = rng.choice(cands)
            lines[it[0]] = 'constexpr ' + lines[it[0]]
            return kind + f' {fname(lines[it[0]])}', '\n'.join(lines)
        if kind == 'swapmember':
            cands = []
            for it in items:
                if not re.match(r'(struct|class) \w+', lines[it[0]]):
                    continue
                for i in range(it[0] + 1, it[1]):
                    if DATA.match(lines[i]) and DATA.match(lines[i + 1]) and lines[i] != lines[i + 1]:
                        cands.append(i)
            if not cands: continue
            i = rng.choice(cands)
            lines[i], lines[i + 1] = lines[i + 1], lines[i]
            return kind + f' lines {i + 1} and {i + 2}: {lines[i + 1].strip()[:30]} / {lines[i].strip()[:30]}', '\n'.join(lines)
        if kind == 'memberfirst':
            cands = [it for it in items if re.match(r'struct \w+', lines[it[0]]) and it[1] > it[0] + 1 and lines[it[0] + 1].strip() == '{']
            if not cands: continue
            it = rng.choice(cands)
            lines.insert(it[0] + 2, f'  i32 fuzzFirst{k} = {k + 5};')
            return kind + f' in {lines[it[0]].strip()[:40]}', '\n'.join(lines)
        if kind == 'addenum':
            cands = [it for it in items if re.match(r'enum class \w+', lines[it[0]])]
            if not cands: continue
            s, e = rng.choice(cands)
            name = f'FuzzE{k}'
            if s == e:
                l = lines[s]
                b = l.find('{')
                if b < 0: continue
                if l[b + 1:].lstrip().startswith('{'):
                    b = l.find('{', b + 1)
                lines[s] = l[:b + 1] + f' {name},' + l[b + 1:]
            else:
                if lines[s + 1].strip() != '{' or s + 2 > e: continue
                nxt = lines[s + 2]
                if nxt.strip().startswith('{'):
                    b = nxt.find('{')
                    lines[s + 2] = nxt[:b + 1] + f' {name},' + nxt[b + 1:]
                elif re.match(r'\s+[A-Z]\w*\s*(=|,|$)', nxt):
                    lines.insert(s + 2, f'  {name},')
                else:
                    continue
            return kind + f' {name} in {lines[s].strip()[:40]}', '\n'.join(lines)
        if kind in ('addenumend', 'delenum', 'revalue', 'swapenum'):
            # An enum class's enumerator list, one-line (`enum class C : u8 { A, B };`, `{ { A, B } ... }`) or one enumerator
            # per line (`{` alone, then `  A,` lines): its enumerators as (line, text) pieces.
            cands = [it for it in items if re.match(r'(private )?enum class \w+', lines[it[0]])]
            if not cands: continue
            s, e = rng.choice(cands)
            if s == e:
                l = lines[s]
                b = l.find('{')
                if b < 0: continue
                if l[b + 1:].lstrip().startswith('{'):
                    b = l.find('{', b + 1)
                c = l.find('}', b)
                if c < 0: continue
                inner = l[b + 1:c]
                if '(' in inner or '{' in inner: continue
                parts = [x.strip() for x in inner.split(',')]
                trailing = parts and parts[-1] == ''
                parts = [x for x in parts if x]
                if not parts: continue
                if kind == 'addenumend':
                    parts.append(f'FuzzE{k}')
                    what = f'FuzzE{k} at the end'
                elif kind == 'delenum':
                    if len(parts) < 2: continue
                    i = rng.randrange(len(parts)); what = parts[i]; del parts[i]
                elif kind == 'revalue':
                    i = rng.randrange(len(parts)); name = parts[i].split('=')[0].strip()
                    parts[i] = f'{name} = {rng.randrange(0, 12)}'; what = parts[i]
                else:
                    if len(parts) < 2: continue
                    i = rng.randrange(len(parts) - 1); parts[i], parts[i + 1] = parts[i + 1], parts[i]; what = parts[i] + ' <-> ' + parts[i + 1]
                lines[s] = l[:b + 1] + ' ' + ', '.join(parts) + (',' if trailing else '') + ' ' + l[c:]
                return kind + f' {what} in {lines[s].strip()[:40]}', '\n'.join(lines)
            if s + 2 > e or lines[s + 1].strip() != '{': continue
            j = s + 2
            enum_lines = []
            while j < e and re.match(r'\s+[A-Z]\w*\s*(=[^,{}()]*)?,?\s*(//.*)?$', lines[j]):
                enum_lines.append(j); j += 1
            if not enum_lines: continue
            if kind == 'addenumend':
                last = enum_lines[-1]
                code = lines[last].split('//')[0].rstrip()
                if not code.endswith(','):
                    lines[last] = code + ','
                lines.insert(last + 1, f'  FuzzE{k},')
                return kind + f' FuzzE{k} at the end of {lines[s].strip()[:40]}', '\n'.join(lines)
            if kind == 'delenum':
                if len(enum_lines) < 2: continue
                i = rng.choice(enum_lines); what = lines[i].strip(); del lines[i]
                return kind + f' {what} in {lines[s].strip()[:40]}', '\n'.join(lines)
            if kind == 'revalue':
                i = rng.choice(enum_lines)
                m = re.match(r'(\s+)([A-Z]\w*)\s*(=[^,{}()]*)?(,?)', lines[i])
                lines[i] = f'{m.group(1)}{m.group(2)} = {rng.randrange(0, 12)}{m.group(4)}'
                return kind + f' {lines[i].strip()} in {lines[s].strip()[:40]}', '\n'.join(lines)
            if len(enum_lines) < 2: continue
            i = rng.randrange(len(enum_lines) - 1)
            a, b2 = enum_lines[i], enum_lines[i + 1]
            ca = lines[a].split('//')[0].rstrip().rstrip(','); cb = lines[b2].split('//')[0].rstrip().rstrip(',')
            last = b2 == enum_lines[-1] and not lines[b2].split('//')[0].rstrip().endswith(',')
            lines[a] = cb + ','; lines[b2] = ca + ('' if last else ',')
            return kind + f' {ca.strip()} <-> {cb.strip()} in {lines[s].strip()[:40]}', '\n'.join(lines)
        if kind == 'virtualize':
            # A class made polymorphic: its members move behind a pointer to its virtual table, and texts that name the
            # class but not this function (constants of its layout, member pointers, sizes) must follow.
            cands = [it for it in items if re.match(r'class \w+', lines[it[0]]) and it[1] > it[0] + 1 and lines[it[1]].startswith('}')
                     and lines[it[0] + 1].strip() == '{']
            if not cands: continue
            it = rng.choice(cands)
            lines[it[1]:it[1]] = ['public:', f'  virtual void fuzzVirtual{k}() {{}}']
            return kind + f' {lines[it[0]].strip()[:40]}', '\n'.join(lines)
        if kind == 'addtemplate':
            pos = rng.choice([it[0] for it in items] + [len(lines)]) if items else len(lines)
            fn = ['template<typename T>', f'T fuzzT{k}(T x)', '{', f'  return T(x + {k + 1});', '}', '']
            lines[pos:pos] = fn
            mains = [i for i in range(len(lines)) if re.match(r'(int|i32) main\s*\(', lines[i])]
            if mains and mains[0] + 2 < len(lines) and lines[mains[0] + 1].startswith('{'):
                lines.insert(mains[0] + 2, f'  std::println("fuzz ", fuzzT{k}(i32(3)), " ", fuzzT{k}(i64(4)));')
            return kind + f' fuzzT{k} at line {pos + 1}', '\n'.join(lines)
        if kind in ('deltemplate', 'duptemplate'):
            def extent(it):
                # (the template's own lines: a one-line function ends on its line, else at the first `}` in column 0)
                s0 = it[0]
                if s0 + 1 > it[1] or '(' not in lines[s0 + 1] or lines[s0 + 1].startswith(KW) or 'operator' in lines[s0 + 1]:
                    return None
                l = lines[s0 + 1]
                if '{' in l and l.count('{') == l.count('}') and l.rstrip().endswith('}'):
                    return (s0, s0 + 1)
                for j in range(s0 + 1, it[1] + 1):
                    if j > s0 + 1 and lines[j].startswith('template'):
                        return None
                    if lines[j].startswith('}'):
                        return (s0, j)
                return None
            cands = [e for e in (extent(it) for it in items if lines[it[0]].startswith('template')) if e]
            if not cands: continue
            it = rng.choice(cands)
            if kind == 'deltemplate':
                what = lines[it[0] + 1].strip()[:60]
                del lines[it[0]:it[1] + 1]
                return kind + f' lines {it[0] + 1}-{it[1] + 1}: {what}', '\n'.join(lines)
            name = fname(lines[it[0] + 1])
            if not name or '::' in lines[it[0] + 1].split('(')[0]: continue
            copy = lines[it[0]:it[1] + 1]
            copy[1] = copy[1].replace(name + '(', f'{name}Fz{k}(', 1)
            lines[it[1] + 1:it[1] + 1] = [''] + copy
            return kind + f' {name} -> {name}Fz{k}', '\n'.join(lines)
        if kind == 'overloadtemplate':
            # a template of a one-parameter function's name, which calls with another argument type take now
            ints = r'(i8|i16|i32|i64|u8|u16|u32|u64|usize|int|long|unsigned)'
            cands = []
            for it in funcs:
                m = re.match(r'(?:constexpr |private )*' + ints + r'\s+(\w+)\s*\(\s*' + ints + r'\s+\w+\s*\)\s*$', lines[it[0]])
                if m and m.group(2) != 'main':
                    cands.append((it, m.group(1), m.group(2)))
            if not cands: continue
            it, ret, name = rng.choice(cands)
            priv = 'private ' if lines[it[0]].startswith('private') else ''
            fn = ['', 'template<std::Integral T>', f'{priv}{ret} {name}(T x)', '{', f'  return {ret}(x) + {ret}({k + 1});', '}']
            lines[it[1] + 1:it[1] + 1] = fn
            return kind + f' {name}', '\n'.join(lines)
        if kind == 'addvirtual':
            # A virtual function added to a polymorphic class beside one of its virtual functions (in that one's access section):
            # the slots after it move, in the class's table and in its derived classes', and the calls through them must follow.
            cands = []
            for it in items:
                if not re.match(r'class \w+', lines[it[0]]):
                    continue
                cands += [i for i in range(it[0] + 1, it[1]) if re.match(r'^  virtual (?!.*~)', lines[i])]
            if not cands: continue
            i = rng.choice(cands)
            after = rng.random() < 0.5 and lines[i].rstrip().endswith(('}', ';'))
            lines.insert(i + 1 if after else i, f'  virtual i32 fuzzVirtual{k}() const {{ return {k}; }}')
            return kind + f' {"after" if after else "before"} line {i + 1}', '\n'.join(lines)
        if kind == 'delvirtual':
            # A one-line virtual function its class introduces taken out: the slots after it move (an error where it is called
            # or overridden, which the server's build must report as a build from scratch does).
            cands = [i for i in range(hdr, len(lines)) if re.match(r'^  virtual (?!.*\boverride\b)(?!.*~)(?!.*= 0)[^;{]*\{.*\}\s*$', lines[i])]
            if not cands: continue
            i = rng.choice(cands)
            removed = lines.pop(i)
            return kind + f' line {i + 1}: {removed.strip()[:40]}', '\n'.join(lines)
        if kind == 'addbase':
            # A base with a data member given to a class or struct that has none: every member's offset moves.
            cands = [it for it in items if re.match(r'(struct|class) \w+\s*$', lines[it[0]]) and it[1] > it[0] + 1
                     and lines[it[0] + 1].strip() == '{' and lines[it[1]].startswith('}')]
            if not cands: continue
            it = rng.choice(cands)
            head = lines[it[0]].rstrip()
            lines[it[0]] = head + (f' : FuzzBase{k}' if head.startswith('struct') else f' : public FuzzBase{k}')
            lines[it[0]:it[0]] = [f'struct FuzzBase{k}', '{', f'  i64 fuzzBase{k} = {k};', '};', '']
            return kind + f' {head[:40]}', '\n'.join(lines)
        if kind in ('membertype', 'alignmember'):
            swaps = {'i32': 'i64', 'i64': 'i32', 'u8': 'u16', 'u32': 'u64', 'f32': 'f64', 'f64': 'f32', 'u16': 'u32', 'usize': 'u64',
                     'i8': 'i32', 'i16': 'i8', 'bool': 'u32'}
            cands = []
            for it in items:
                if not re.match(r'(struct|class) \w+', lines[it[0]]):
                    continue
                for i in range(it[0] + 1, it[1]):
                    if not DATA.match(lines[i]) or 'alignas' in lines[i]:
                        continue
                    if kind == 'alignmember' or re.match(r'  (const )?(' + '|'.join(swaps) + r')\s', lines[i]):
                        cands.append(i)
            if not cands: continue
            i = rng.choice(cands)
            if kind == 'alignmember':
                lines[i] = '  alignas(16) ' + lines[i][2:]
                return kind + f' line {i + 1}: {lines[i].strip()[:40]}', '\n'.join(lines)
            m = re.match(r'  (const )?(\w+)', lines[i])
            lines[i] = lines[i][:m.start(2)] + swaps[m.group(2)] + lines[i][m.end(2):]
            return kind + f' line {i + 1}: {m.group(2)} -> {swaps[m.group(2)]}', '\n'.join(lines)
        if kind == 'addoverride':
            # An override added to a class derived from a class of this file (a one-line virtual function of the base copied,
            # its first literal changed): the class's tables change, with those of each class holding it, and what dispatched to
            # the function it overrides at compile time must follow.
            heads = {}
            for it in items:
                m = re.match(r'(class|struct) (\w+)\b', lines[it[0]])
                if m and it[1] > it[0] + 1 and lines[it[0] + 1].strip() == '{':
                    heads[m.group(2)] = it
            virt = re.compile(r'^  (?:virtual )?(?!.*= 0)(?!.*\bfinal\b)(?!.*~)(?!.*\boperator\b)(?!.*\bstatic\b)(.+?\b(\w+)\s*\([^)]*\)[^{]*?)\s*(override\s*)?\{(.*)\}\s*$')
            cands = []
            for it in items:
                m = re.match(r'(class|struct) (\w+)\s*:\s*(public\s+)?(\w+)\s*$', lines[it[0]].rstrip())
                if not m or m.group(4) not in heads or m.group(2) not in heads or not lines[it[1]].startswith('}'):
                    continue
                b = heads[m.group(4)]
                for i in range(b[0] + 1, b[1]):
                    v = virt.match(lines[i])
                    if v and (lines[i].startswith('  virtual ') or v.group(3)) and not any(re.search(r'\b' + re.escape(v.group(2)) + r'\s*\(', lines[j]) for j in range(it[0] + 1, it[1])):
                        cands.append((it, i, v, m.group(1)))
            if not cands: continue
            it, i, v, key = rng.choice(cands)
            body = re.sub(r'(?<![\w.])\d+(?![\w.])', lambda mm: str(int(mm.group(0)) + k + 1), v.group(4), count=1)
            added = [f'  virtual {v.group(1).rstrip()} override {{{body}}}']
            lines[it[1]:it[1]] = (['public:'] if key == 'class' else []) + added
            return kind + f' {lines[it[0]].strip()[:40]}: {v.group(2)}', '\n'.join(lines)
        if kind == 'deloverride':
            cands = [i for i in range(hdr, len(lines)) if re.match(r'^  (?!.*~)[^=;]*\)\s*(const\s*)?override\b[^;]*\{.*\}\s*$', lines[i])]
            if not cands: continue
            i = rng.choice(cands)
            gone = lines[i].strip()
            del lines[i]
            return kind + f' line {i + 1}: {gone[:50]}', '\n'.join(lines)
        if kind == 'baseaccess':
            # A base made private, or public again: the class's head changes (the graft takes it out and puts it in again), its
            # descriptor's flags with it, and a dynamic_cast or a conversion to that base must follow.
            cands = [(i, m) for i in range(hdr, len(lines)) if re.match(r'(class|struct) \w+', lines[i])
                     for m in re.finditer(r'([:,]\s*)(public|private)(\s+\w+)', lines[i])]
            if not cands: continue
            i, m = rng.choice(cands)
            now = 'private' if m.group(2) == 'public' else 'public'
            lines[i] = lines[i][:m.start(2)] + now + lines[i][m.end(2):]
            return kind + f' line {i + 1}: {m.group(2)} -> {now}', '\n'.join(lines)
        if kind == 'final':
            cands = [i for i in range(hdr, len(lines)) if re.match(r'(class|struct) \w+(\s*:|\s*$)', lines[i]) and 'final' not in lines[i]]
            if not cands: continue
            i = rng.choice(cands)
            m = re.match(r'(class|struct) \w+', lines[i])
            lines[i] = lines[i][:m.end()] + ' final' + lines[i][m.end():]
            return kind + f' line {i + 1}: {lines[i].strip()[:40]}', '\n'.join(lines)
        if kind == 'addconst':
            # A static constexpr member added to a class, read where main prints.
            cands = [it for it in items if re.match(r'(struct|class) \w+', lines[it[0]]) and it[1] > it[0] + 1 and lines[it[1]].startswith('}')
                     and lines[it[0] + 1].strip() == '{' and not re.match(r'(struct|class) \w+\s*<', lines[it[0]]) and 'template' not in lines[it[0] - 1 if it[0] else 0]]
            if not cands: continue
            it = rng.choice(cands)
            m = re.match(r'(struct|class) (\w+)', lines[it[0]])
            lines[it[1]:it[1]] = (['public:'] if m.group(1) == 'class' else []) + [f'  static constexpr i32 fuzzConst{k} = {k + 2};']
            mains = [i for i in range(len(lines)) if re.match(r'(int|i32) main\s*\(', lines[i])]
            if mains and mains[0] + 2 < len(lines) and lines[mains[0] + 1].startswith('{') and rng.random() < 0.7:
                lines.insert(mains[0] + 2, f'  std::println("fuzz ", {m.group(2)}::fuzzConst{k});')
            return kind + f' in {m.group(2)}', '\n'.join(lines)
        if kind == 'addnsconst':
            pos = rng.choice([it[0] for it in items] + [len(lines)]) if items else len(lines)
            lines[pos:pos] = [f'constexpr i32 FUZZ_CONST{k} = {k + 3};', '']
            mains = [i for i in range(len(lines)) if re.match(r'(int|i32) main\s*\(', lines[i])]
            if mains and mains[0] + 2 < len(lines) and lines[mains[0] + 1].startswith('{') and rng.random() < 0.7:
                lines.insert(mains[0] + 2, f'  std::println("fuzz ", FUZZ_CONST{k});')
            return kind + f' at line {pos + 1}', '\n'.join(lines)
        if kind == 'delconst':
            cands = [i for i in range(hdr, len(lines)) if re.match(r'(  static constexpr|constexpr) [\w:<>]+ \w+ = [^;{]*;\s*$', lines[i])]
            if not cands: continue
            i = rng.choice(cands)
            gone = lines.pop(i)
            return kind + f' line {i + 1}: {gone.strip()[:60]}', '\n'.join(lines)
        if kind == 'static_assert':
            pos = rng.choice([it[0] for it in items] + [len(lines)]) if items else len(lines)
            lines[pos:pos] = [f'static_assert({k} + 1 == {k + 1});', '']
            return kind + f' at line {pos + 1}', '\n'.join(lines)
    return None, text

def dead_only(work, n):
    # A "what it wrote differs" finding at step n: steps 1..n replayed through one server without --verify-incremental and
    # step n built from scratch, their definitions compared (irdefs.py, whatever module each is in). The lines it prints;
    # all "only in A:" = the server's build only has definitions more (dead ones left behind): noise.
    case = os.path.join(OUT, 'c', hashlib.sha1(work.encode()).hexdigest()[:10])
    shutil.rmtree(case, ignore_errors=True); os.makedirs(case)
    for m in range(1, n + 1):
        shutil.copy(os.path.join(work, f'step{m}.kpp'), os.path.join(case, f'step{m}.kpp'))
    try:
        subprocess.run([sys.executable, '/tmp/icx/fuzz/replay.py', case], env=dict(os.environ, VERIFY='0', KBIN=KLL),
                       capture_output=True, timeout=1200)
        # (the build from scratch at the replay's own path: an assert's file name is the same string)
        srv = os.path.join(case, 'srv'); scr = os.path.join(case, 'replay'); tmp = os.path.join(case, 'st')
        os.rename(scr, srv); os.makedirs(scr); os.makedirs(tmp)
        shutil.copy(os.path.join(case, f'step{n}.kpp'), os.path.join(scr, 'main.kpp'))
        subprocess.run([KLL, *KARGS, '--quiet', '--exe', os.path.join(scr, 'main.out'), os.path.join(scr, 'main.kpp')],
                       env=dict(os.environ, TMPDIR=tmp, KPP_CLANG='/usr/bin/clang-19'), capture_output=True, timeout=600)
        r = subprocess.run([sys.executable, '/tmp/icx/tools/irdefs.py', os.path.join(srv, 'main.out'),
                            os.path.join(scr, 'main.out')], capture_output=True, text=True, timeout=600)
        return r.stdout.splitlines()
    except subprocess.TimeoutExpired:
        return ['timeout']
    finally:
        shutil.rmtree(case, ignore_errors=True)

def run_one(args):
    path, seed, muts, wid = args
    rng = random.Random(f'{seed}:{path}')
    name = os.path.relpath(path, SPEC).replace('/', '.')[:-4]
    work = os.path.join(OUT, 'w', name)
    shutil.rmtree(work, ignore_errors=True); os.makedirs(work)
    # (short: the server's socket lives under TMPDIR, and a Unix socket's path is at most 107 bytes)
    tmp = os.path.join(OUT, 't', hashlib.sha1(name.encode()).hexdigest()[:10]); shutil.rmtree(tmp, ignore_errors=True); os.makedirs(tmp)
    env = dict(os.environ, TMPDIR=tmp, KPP_CLANG='/usr/bin/clang-19')
    src = os.path.join(work, 'main.kpp'); exe = os.path.join(work, 'main.out')
    arguments = KARGS + ['--quiet', '--exe', exe, src]
    original = open(path, encoding='utf-8').read().replace('\r\n', '\n')
    steps = [('original', original)]
    text = original
    for k in range(muts):
        what, text = mutate(text, rng, k)
        if what:
            steps.append((what, text))
    steps.append(('undone', original))
    findings, log, noise = [], [], []
    try:
        for n, (what, t) in enumerate(steps):
            with open(src, 'w', encoding='utf-8', newline='\n') as f:
                f.write(t)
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
                with open(os.path.join(work, f'step{n + 1}.kpp'), 'w') as f:
                    f.write(t)
                with open(os.path.join(work, f'step{n + 1}.out'), 'w') as f:
                    f.write(out)
                for m, (w2, t2) in enumerate(steps[:n]):
                    with open(os.path.join(work, f'step{m + 1}.kpp'), 'w') as f:
                        f.write(t2)
                if bad and c.returncode == 1 and all('what it wrote differs' in b for b in bad):
                    lines = dead_only(work, n + 1)
                    if lines and all(l.startswith('only in A:') for l in lines):
                        noise.append(findings.pop() + ' [dead definitions left: ' + ', '.join(l[12:] for l in lines)[:300] + ']')
                break
    finally:
        subprocess.run([K, '--stop-server', *arguments], env=env, capture_output=True, timeout=60)
    reasons = []
    for lf in glob.glob(os.path.join(tmp, 'kpp-server-*', '*.log')):
        for l in open(lf, errors='replace'):
            m = re.search(r'build (\d+): (not incremental: .*|codegen in full: .*)', l)
            if m:
                reasons.append(m.group(1) + ' ' + re.sub(r'/\S*/main\.kpp', 'main.kpp', m.group(2))[:200])
    if not findings:
        shutil.rmtree(work, ignore_errors=True)
    shutil.rmtree(tmp, ignore_errors=True)
    return {'snippet': name, 'findings': findings, 'noise': noise, 'steps': [s[0] for s in steps], 'log': log, 'reasons': reasons}

if __name__ == '__main__':
    seed = int(os.environ.get('SEED', '1')); count = int(os.environ.get('COUNT', '20')); muts = int(os.environ.get('MUTS', '2'))
    jobs = int(os.environ.get('JOBS', '4')); flt = os.environ.get('FILTER', '')
    os.makedirs(OUT, exist_ok=True)
    paths = sorted(p for p in glob.glob(SPEC + '/**/*.kpp', recursive=True) if flt in p and eligible(p))
    rng = random.Random(seed)
    rng.shuffle(paths)
    paths = paths[:count]
    print(f'{len(paths)} snippets, seed {seed}, {muts} edits each' + (f', arguments {" ".join(KARGS)}' if KARGS else ''), flush=True)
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
