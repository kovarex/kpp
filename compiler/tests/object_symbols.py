#!/usr/bin/env python3
# What the objects of an ELF debug build hold for the linker beside their code (docs/compile-speed.md: the names a module
# declares; docs/design.md, the COMDAT row of "Targets and hosts"): a program of several modules whose instances share a
# table of functions is built, and in each of its objects
# - every undefined symbol is one a relocation names: a function declared without a use (each instance module declared the
#   functions of every shared table it named) is a name the linker looks up in vain, in every link;
# - a string literal of which each module has its own copy is a local symbol in each: the linker would look up all their names;
# - no COMDAT group holds data alone: a shared constant is a weak symbol in its object's section of its kind.
# The program then prints what it computes from the table, and that the table is one object in every module.
# And the objects of a program that defines its own malloc and free, which new and delete call: one that calls them declares them in
# one place among its names, whether the compiler came to the definitions first or to the calls (at -j 1 the files' order says which;
# with more threads it was a matter of time, so that two builds could differ, until 2026-12-29).
# usage: python3 compiler/tests/object_symbols.py [KPP]   (a Linux x86-64 host; KPP: compiler/build/kpp without one)
import collections
import os
import struct
import subprocess
import sys
import tempfile

FUNCTIONS = """using Function = i32 (*)();
i32 one() { return 1; }
i32 two() { return 2; }
constexpr Function functions[] = {one, two};

template<typename T>
T sum(T start)
{
  for (Function f : functions)
    start += T(f());
  return start;
}

template<typename T>
const void* place(T)
{
  return &functions[0];
}
"""
MAIN = """i32 main()
{
  std::println(sum(i32(1)), " ", sum(u8(2)), " ", sum(i64(3)), " ", sum(f32(4)), " ", sum(f64(5)), " ", sum(u16(6)));
  std::println(place(i32(1)) == place(i64(1)) && place(u8(1)) == place(f64(1)) && place(u16(1)) == &functions[0]);
  return 0;
}
"""
ALLOCATOR = """extern "C" void* malloc(usize size)
{
  alignas(16) static u8 heap[1 << 16];
  static usize used = 0;
  const usize at = used;
  used += (size + 15) / 16 * 16;
  return &heap[at];
}
extern "C" void free(void* block) { (void)block; }
"""
ALLOCATES = """extern "C" i32 printf(const char* format, ...);
extern "C" i32 puts(const char* text);
extern "C" void srand(u32 seed);
struct Held { i32 n; };
i32 main()
{
  srand(1);
  Held* held = new Held();
  held->n = 7;
  printf("%d\\n", held->n);
  delete held;
  puts("freed");
  return 0;
}
"""
SHT_SYMTAB, SHT_RELA, SHT_GROUP = 2, 4, 17
SHF_EXECINSTR = 4


def sections(data):
    """Each section: (name, type, flags, contents, link, info)."""
    start, = struct.unpack_from('<Q', data, 0x28)
    count, names = struct.unpack_from('<HH', data, 0x3C)
    headers = [struct.unpack_from('<IIQQQQIIQQ', data, start + 64 * i) for i in range(1)]
    count = count or headers[0][5]  # (65,280 sections and more: the first header's size)
    names = names if names != 0xFFFF else headers[0][6]
    headers = [struct.unpack_from('<IIQQQQIIQQ', data, start + 64 * i) for i in range(count)]
    strings = data[headers[names][4]:headers[names][4] + headers[names][5]]
    return [(strings[h[0]:strings.index(b'\0', h[0])].decode(), h[1], h[2], data[h[4]:h[4] + h[5]] if h[1] != 8 else b'', h[6], h[7])
            for h in headers]


def check(path, literals):
    """What is wrong in one object, a line each; its string literals that are no local symbols are added to literals."""
    data = open(path, 'rb').read()
    if data[:6] != b'\x7fELF\x02\x01':
        return ['no 64-bit ELF object']
    parts = sections(data)
    table = next(s for s in parts if s[1] == SHT_SYMTAB)
    strings = parts[table[4]][3]
    symbols = [struct.unpack_from('<IBBHQQ', table[3], at) for at in range(0, len(table[3]), 24)]
    name = lambda i: strings[symbols[i][0]:strings.index(b'\0', symbols[i][0])].decode()
    used = {struct.unpack_from('<I', s[3], at + 12)[0] for s in parts if s[1] == SHT_RELA for at in range(0, len(s[3]), 24)}
    unused = [name(i) for i in range(1, len(symbols)) if symbols[i][3] == 0 and i not in used]
    literals += [name(i) for i in range(1, len(symbols)) if symbols[i][3] != 0 and symbols[i][1] >> 4 != 0 and name(i).startswith('.str.')]
    wrong = []
    if unused:
        wrong.append('%d undefined symbols that no relocation names: %s' % (len(unused), ', '.join(sorted(unused)[:5])))
    ofData = []
    for _, kind, _, contents, _, info in parts:
        if kind == SHT_GROUP:
            members = struct.unpack('<%dI' % (len(contents) // 4), contents)[1:]
            if not any(parts[m][2] & SHF_EXECINSTR for m in members):
                ofData.append(name(info))
    if ofData:
        wrong.append('%d COMDAT groups of data alone: %s' % (len(ofData), ', '.join(sorted(ofData)[:5])))
    return wrong


def undefinedIn(path):
    """The names that an object leaves undefined, in its symbol table's order."""
    data = open(path, 'rb').read()
    parts = sections(data)
    table = next(s for s in parts if s[1] == SHT_SYMTAB)
    strings = parts[table[4]][3]
    symbols = [struct.unpack_from('<IBBHQQ', table[3], at) for at in range(24, len(table[3]), 24)]
    return [strings[s[0]:strings.index(b'\0', s[0])].decode() for s in symbols if s[3] == 0]


def ownAllocator(kpp):
    """What is wrong in a program that defines malloc and free in a file before the one that allocates, or in one behind it."""
    failures, orders = [], []
    for file in ('before.kpp', 'zbehind.kpp'):
        with tempfile.TemporaryDirectory() as folder:
            os.mkdir(os.path.join(folder, 'src'))
            for name, text in ((file, ALLOCATOR), ('main.kpp', ALLOCATES)):
                with open(os.path.join(folder, 'src', name), 'w') as f:
                    f.write(text)
            subprocess.run([kpp, '--quiet', '--no-std', '-j', '1', '--modules', '8', '--exe', 'app', 'src'], cwd=folder, check=True)
            printed = subprocess.run([os.path.join(folder, 'app')], check=True, capture_output=True, text=True).stdout
            if printed != '7\nfreed\n':
                failures.append('the program with %s printed %r' % (file, printed))
            objects = [os.path.join(folder, f) for f in sorted(os.listdir(folder)) if f.startswith('app.') and f.endswith('.o')]
            orders += [names for names in map(undefinedIn, objects) if 'malloc' in names]
    if len(orders) != 2 or orders[0] != orders[1]:
        failures.append('malloc and free are declared by the order in which the compiler came to them: %s' % orders)
    return failures


def main():
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build', 'kpp'))
    with tempfile.TemporaryDirectory() as folder:
        os.mkdir(os.path.join(folder, 'src'))
        for file, text in (('functions.kpp', FUNCTIONS), ('main.kpp', MAIN)):
            with open(os.path.join(folder, 'src', file), 'w') as f:
                f.write(text)
        subprocess.run([kpp, '--quiet', '--modules', '4', '--exe', 'app', 'src'], cwd=folder, check=True)
        printed = subprocess.run([os.path.join(folder, 'app')], check=True, capture_output=True, text=True).stdout
        failures = [] if printed == '4 5 6 7 8 9\ntrue\n' else ['the program printed ' + repr(printed)]
        objects = sorted(f for f in os.listdir(folder) if f.startswith('app.') and f.endswith('.o'))
        if len(objects) != 8:
            failures.append('%d objects, not the 4 program pieces and 4 instance pieces' % len(objects))
        literals = []
        for file in objects:
            failures += ['%s: %s' % (file, line) for line in check(os.path.join(folder, file), literals)]
        copies = sorted(name for name, count in collections.Counter(literals).items() if count > 1)
        if copies:
            failures.append('%d string literals that several objects define for the linker: %s' % (len(copies), ', '.join(copies[:5])))
    failures += ownAllocator(kpp)
    for line in failures:
        print('FAIL: ' + line)
    print('object symbols: %s' % ('%d failures' % len(failures) if failures else '%d objects, each name used, literals local, no group of data, '
                                  'a malloc of the program\'s own declared in one place' % len(objects)))
    return 1 if failures else 0


sys.exit(main())
