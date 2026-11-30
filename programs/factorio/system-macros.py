#!/usr/bin/env python3
# Writes a C library's system headers as its C build finds them on a platform,
# programs/factorio/c-libraries/NAME/system-macros-PLATFORM.txt, which kpp's converter reads (SystemHeaders,
# compiler/src/Converter/PreprocessorConfiguration.inl; docs/path-to-factorio.md, "Converting the C libraries"):
# for each system header the library's files include or ask about (__has_include), the macros an #include of it
# defines, as clang's -dM of the header alone with the library's flags prints them, for the names the library's
# #if lines test and its #define lines use (and the names those macros' bodies use); the library's own macros that
# change them, which the header's #if lines test (`depends NAME ...`: each of the library's #defines of the name
# before the header, and of the names its body uses, makes the -dM of the two differ from the converter's
# reading, the library's macro and then the header's); the headers the build does not find (`missing <H>`), and
# those it finds that do not compile alone (`failing <H>`, an #error off their platform). The converter reads no
# system header itself: what an #if of a system macro answers comes from this file, made where the platform's
# headers are, and an #include of a missing or failing header, or of one whose `depends` macro the library has
# made otherwise than the build's flags, is an error, but where the library's files include the header so: each
# such context has a section of its own after the header's (`with #define NAME BODY` or `with #undef NAME` lines, the
# library's values it holds for, then the -dM of the header after them), as clang's -E -dD of the library's .c files
# finds the contexts (SDL3's SDL_internal.h, which each of its files includes first, defines _GNU_SOURCE before any
# system header, which glibc's features.h reads).
#
#   python system-macros.py NAME PLATFORM --factorio DIR --flags FILE [--arm64] [--clang CLANG] [--config DIR]
#
# FILE is the flags.txt that a release build of the game writes beside the library's objects (factorio-in-kpp's
# build\clib\LIBRARY\flags.txt for windows, build\clib-linux\... for linux, build\clib-freebsd\... for freebsd;
# compiler/src/Project/CLibraryBuild.cpp): the library's flags as kpp compiles it (/O2 or -O2, Factorio's global
# defines, build.kpp's fromSource, the library's own and its include directories; the target and its sysroot, or
# the MSVC that clang-cl takes), and the clang that compiles it, which runs here unless --clang names another.
# A debug build's are those with /Od or -O0 after them (libraryFlags), which the script runs too. --arm64 for
# Linux arm64 (system-macros-linux-arm64.txt, from a build for Linux arm64). The library's files are those its
# config names, c-libraries\NAME beside this script (--config another): directory.txt, sources.txt, exclude.txt,
# inputs.txt and includes.txt as convert.cmd's conversion reads them; a header the library's own directories or
# its include directories have is the library's, not the system's, as the converter finds it.
import argparse
import os
import re
import subprocess
import sys
import tempfile

parser = argparse.ArgumentParser(description="Writes a C library's system-macros-PLATFORM.txt for kpp's converter.")
parser.add_argument("name")
parser.add_argument("platform", choices=["windows", "linux", "freebsd"])
parser.add_argument("--factorio", required=True, help="Factorio's source (its libraries directory is read)")
parser.add_argument("--flags", required=True, help="the flags.txt of the library's objects in a release build of the game")
parser.add_argument("--clang", help="the clang to run (default: the one flags.txt names)")
parser.add_argument("--arm64", action="store_true", help="Linux arm64 (aarch64)")
parser.add_argument("--config", help="the library's config directory (default: c-libraries/NAME beside this script)")
parser.add_argument("--out", help="the file written (default: the config's system-macros-PLATFORM.txt)")
args = parser.parse_args()
if args.arm64 and args.platform != "linux":
    sys.exit("system-macros.py: --arm64 is Linux's")

config = args.config or os.path.join(os.path.dirname(os.path.abspath(__file__)), "c-libraries", args.name)
libraries = os.path.join(args.factorio, "libraries")


def native(path):
    # (the configs write Windows' separators, C:\Factorio\ for FACTORIO)
    path = re.sub(r"^C:\\Factorio\\", lambda m: args.factorio + os.sep, path, flags=re.IGNORECASE)
    return path.replace("\\", os.sep).replace("/", os.sep)


def lines(name):
    path = os.path.join(config, name)
    if not os.path.exists(path):
        return []
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith("#"):
                out.append(line)
    return out


directory = (lines("directory.txt") or [args.name])[-1]
root = os.path.join(libraries, native(directory))
includes = [os.path.normpath(os.path.join(root, native(i))) for i in lines("includes.txt")]
excluded = {os.path.normcase(os.path.normpath(os.path.join(root, native(e)))) for e in lines("exclude.txt")}

files = []
for source in lines("sources.txt") or ["."]:
    path = os.path.normpath(os.path.join(root, native(source)))
    if os.path.isdir(path):
        for dirpath, _, names in os.walk(path):
            files += [os.path.join(dirpath, n) for n in sorted(names) if n.endswith((".c", ".h"))]
    else:
        files.append(path)
files = [f for f in files if os.path.normcase(f) not in excluded]
files += [os.path.join(libraries, native(i)) for i in lines("inputs.txt")]

# The headers the files include or ask about, the names their #if lines test and their #define lines use, and
# their own macros: each #define's text after `#define ` by name, None for an #undef.
include = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')
has_include = re.compile(r'__has_include\s*\(\s*([<"])([^>"]+)[>"]\s*\)')
identifier = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
headers, names, own = set(), set(), {}
for path in files:
    with open(path, encoding="latin-1") as f:
        text = f.read()
    # a directive's continuation lines joined, each comment a space, as C's translation phases leave them
    text = text.replace("\\\r\n", " ").replace("\\\n", " ")
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    here = os.path.dirname(path)
    for line in text.split("\n"):
        m = include.match(line)
        if m:
            name = m.group(2)
            local = [os.path.join(d, native(name)) for d in ([here] if m.group(1) == '"' else []) + [here] + includes + [root]]
            if not any(os.path.isfile(c) for c in local):
                headers.add((m.group(1), name))
            continue
        u = re.match(r"^\s*#\s*undef\s+([A-Za-z_][A-Za-z0-9_]*)", line)
        if u:
            own.setdefault(u.group(1), set()).add(None)
            continue
        d = re.match(r"^\s*#\s*(if|elif|ifdef|ifndef|elifdef|elifndef|define)\b(.*)", line)
        if not d:
            continue
        if d.group(1) == "define":
            definition = re.match(r"\s*([A-Za-z_][A-Za-z0-9_]*)(.*)", d.group(2))
            if definition:
                own.setdefault(definition.group(1), set()).add(" ".join((definition.group(1) + definition.group(2)).split()))
        rest = d.group(2)
        for m in has_include.finditer(rest):
            local = [os.path.join(x, native(m.group(2))) for x in [here] + includes + [root]]
            if not any(os.path.isfile(c) for c in local):
                headers.add((m.group(1), m.group(2)))
        rest = re.sub(r'"(\\.|[^"\\])*"', " ", rest)
        if d.group(1) == "define":
            definition = re.match(r"\s*[A-Za-z_][A-Za-z0-9_]*(\([^)]*\))?(.*)", rest)
            rest = definition.group(2) if definition else ""
        names.update(n for n in identifier.findall(rest) if n != "defined")

# A header both spelled "H" and <H>, which the library's directories do not have, is one: clang looks for "H" where <H>
# is found once the includer's directory and the library's do not have it (SDL3's libm/s_isnan.c's "math.h" and
# SDL_stdinc.h's <math.h>), and the converter knows a system header by its name, a second line of it an error.
headers = {(quote, header) for quote, header in headers if quote == "<" or ("<", header) not in headers}

# clang, as the library's build runs it on a .c file: flags.txt's first line, its flags (as quoteArg writes them: an
# argument with a space in double quotes, from the space's argument on), without the C++ files' -std= or /EHsc
# /std: after them and the -c or /c; its second line, the clang, in its cl mode for MSVC's flags (/nologo first).
# Then -E (preprocess) and -dM (print the macros).
with open(args.flags, encoding="utf-8") as f:
    stamp = f.read().split("\n")
flags = [t.replace('"', "") for t in re.findall(r'(?:[^\s"]+|"[^"]*")+', stamp[0])]
cl = bool(flags) and flags[0] == "/nologo"
while flags and (flags[-1].startswith(("-std=", "/std:")) or flags[-1] == "/EHsc"):
    flags.pop()
flags = [f for f in flags if f not in ("-c", "/c")]
if not any(f in ("-O2", "/O2") for f in flags) or len(stamp) < 2 or not stamp[1].strip():
    sys.exit("system-macros.py: %s is no flags.txt of a release build (its flags with -O2 or /O2, then the clang)" % args.flags)
clang = [args.clang or stamp[1].strip()] + (["--driver-mode=cl"] if cl else [])
if cl:
    flags += ["/TC"]
    preprocess, dump, unoptimizedFlag = ["/E"], ["-Xclang", "-dM"], "/Od"
else:
    flags += ["-x", "c"]
    preprocess, dump, unoptimizedFlag = ["-E"], ["-dM"], "-O0"
define = re.compile(r"#define ([A-Za-z_][A-Za-z0-9_]*)(\([^)]*\))?(?: (.*))?$")
marker = re.compile(r'^#(?:line)? *[0-9]+ +"((?:[^"\\]|\\.)*)"', re.M)


def run(text, more, unoptimized=False):
    # (unoptimized: as a debug build compiles the library, -O0 or /Od after the flags, CLibraryBuild.cpp's libraryFlags)
    with tempfile.TemporaryDirectory() as directory:
        source = os.path.join(directory, "h.c")
        with open(source, "w") as f:
            f.write(text)
        used = flags + [unoptimizedFlag] if unoptimized else flags
        return subprocess.run(clang + used + more + [source], capture_output=True, text=True, errors="replace")


def macros(text, unoptimized=False, cache={}):
    # the -dM of a file of `text`: name -> its #define line; None when the header is not found, and the first
    # error's line when it is found but does not compile alone (altivec.h's `#error "AltiVec support not
    # enabled"` off PowerPC), which the file names in a comment: the converter knows nothing of it then.
    if (text, unoptimized) in cache:
        return cache[(text, unoptimized)]
    result = run(text, preprocess + dump, unoptimized)
    if result.returncode != 0:
        errors = [l for l in result.stderr.splitlines() if re.search(r"\berror\b", l)]
        if errors and re.search(r"file not found|cannot open (source|include) file", errors[0], re.IGNORECASE) and "h.c" in errors[0]:
            cache[(text, unoptimized)] = None
        else:
            cache[(text, unoptimized)] = re.sub(r"^.*?(fatal )?error: ", "", errors[0] if errors else result.stderr.strip())
        return cache[(text, unoptimized)]
    out = {}
    for line in result.stdout.splitlines():
        m = define.match(line.rstrip())
        if m:
            out[m.group(1)] = line.rstrip()
    cache[(text, unoptimized)] = out
    return out


def read_files(text):
    # the files an -E of `text` reads, from its line markers (GNU's `# 1 "path" 1`, clang-cl's `#line 1 "path"`)
    result = run(text, preprocess)
    paths = {re.sub(r"\\(.)", r"\1", m.group(1)) for m in marker.finditer(result.stdout)}
    return sorted(p for p in paths if os.path.isfile(p) and os.path.basename(p) != "h.c")


def tested(path, cache={}):
    # the names a system file's #if, #elif, #ifdef and #ifndef lines test
    if path not in cache:
        with open(path, encoding="latin-1") as f:
            text = f.read().replace("\\\r\n", " ").replace("\\\n", " ")
        text = re.sub(r"//[^\n]*", "", re.sub(r"/\*.*?\*/", " ", text, flags=re.S))
        cache[path] = {n for m in re.finditer(r"^[ \t]*#[ \t]*(?:if|elif|ifdef|ifndef|elifdef|elifndef)\b(.*)$", text, re.M)
                       for n in identifier.findall(m.group(1)) if n != "defined"}
    return cache[path]


predefined, unoptimizedPredefined = macros(""), macros("", True)
for p in (predefined, unoptimizedPredefined):
    if not isinstance(p, dict):
        sys.exit("system-macros.py: clang fails on an empty file: %s" % p)


def kept_of(found, predefined=predefined):
    # the tested names a file's macros define otherwise than the predefines, and the names their bodies use
    kept, todo = set(), [n for n in names if n in found and found[n] != predefined.get(n)]
    while todo:
        n = todo.pop()
        if n in kept:
            continue
        kept.add(n)
        body = define.match(found[n]).group(3) or ""
        todo += [u for u in identifier.findall(re.sub(r'"(\\.|[^"\\])*"', " ", body)) if u in found and found[u] != predefined.get(u)]
    return {n: found[n] for n in kept}


def prelude(name, definition):
    # the library's own `#define` of name, and of the names its body uses that the library defines once: None
    # where one of those has several (which one the header sees, system-macros.py does not know)
    if definition is None:
        return "#undef %s\n" % name
    lines, todo, seen = [], [(name, definition)], set()
    while todo:
        n, text = todo.pop()
        if n in seen:
            continue
        seen.add(n)
        lines.append("#define %s\n" % text)
        m = re.match(r"[A-Za-z_][A-Za-z0-9_]*(\(([^)]*)\))?(.*)", text)
        parameters = set(identifier.findall(m.group(2) or ""))
        for u in identifier.findall(re.sub(r'"(\\.|[^"\\])*"', " ", m.group(3))):
            if u in parameters or u in seen or u not in own:
                continue
            if len(own[u]) != 1 or None in own[u]:
                return None
            todo.append((u, next(iter(own[u]))))
    return "".join(reversed(lines))


def depends(spelled, section, ignored):
    # The library's macros that the header's own #if lines test and whose value, as the library defines it before
    # the header, changes what the converter would have after the #include (the library's #define, then the
    # section's macros) from what the build has (clang's -dM of the two), but for the names it leaves undefined.
    def kept(found):
        return {n: line for n, line in kept_of(found).items() if n not in ignored}

    out = []
    for name in sorted(set().union(*[tested(p) for p in read_files("#include %s\n" % spelled)]) & own.keys()):
        for definition in sorted(own[name], key=lambda d: (d is None, d or "")):
            if definition is None and name not in predefined:
                continue
            first = prelude(name, definition)
            before = macros(first) if first is not None else None
            after = macros(first + "#include %s\n" % spelled) if first is not None else None
            if not isinstance(before, dict) or not isinstance(after, dict):
                out.append(name)
                break
            converted = dict(before)
            converted.update(section)
            if kept(converted) != kept(after):
                out.append(name)
                break
    return out


sections, missing, failing, dependencies, optimization = {}, [], {}, {}, {}
for quote, header in sorted(headers, key=lambda h: h[1]):
    spelled = ("<%s>" if quote == "<" else '"%s"') % header
    found = macros("#include %s\n" % spelled)
    if found is None:
        missing.append(spelled)
        continue
    if isinstance(found, str):
        failing[spelled] = found
        continue
    # (the names a debug build's -O0 gives otherwise: left undefined, as the conversion is one for every configuration)
    section, unoptimized = kept_of(found), macros("#include %s\n" % spelled, True)
    unoptimized = kept_of(unoptimized, unoptimizedPredefined) if isinstance(unoptimized, dict) else {}
    optimization[spelled] = sorted(n for n in set(section) | set(unoptimized) if section.get(n) != unoptimized.get(n))
    sections[spelled] = [section[n] for n in sorted(section) if n not in optimization[spelled]]
    dependencies[spelled] = depends(spelled, section, set(optimization[spelled]))

# The library's #include lines of its system headers, as its C build reads them: clang's -E -dI -dD of each of its .c
# files prints each #include line (`#include <string.h> /* clang -E -dI */`, one its guard skips too), each #define and
# #undef where it stands, and a line marker where a file is entered or left (`# 1 "/usr/include/unistd.h" 1 3 4`;
# clang-cl's `#line 1 "..."`, which says neither, the stack of files tells). At an #include in one of the library's
# files of a header with `depends` names, the library's values of those names that are not as the build's flags leave
# them are a context (a name a system header defined last is no value of the library's: the converter's rule, the
# build having it there too), which gets a section of its own: the -dM of the header after the library's values, for
# the names it changes from the values before it. Each #include is checked against the build: the converter defines
# the macros of the header's section there (the context's), so after a header the build reads, and at one whose
# guard it skips, the build's values of them must be the section's (a header read first where the library had not
# yet defined _GNU_SOURCE, then included again after its #define, keeps the first's macros in C); a difference is an
# error, and the script writes no file.
marker_line = re.compile(r'^#(?:line)? *[0-9]+ +"((?:[^"\\]|\\.)*)"')
directive_line = re.compile(r"^#(define|undef) ([A-Za-z_][A-Za-z0-9_]*)(.*)$")
include_line = re.compile(r'^#\s*include(?:_next)?\s*[<"]([^>"]+)[>"].*/\* clang -E -dI \*/$')
library_directories = [os.path.normcase(os.path.normpath(d)) for d in [root] + includes]
library_directories += list({os.path.normcase(os.path.dirname(os.path.join(libraries, native(i)))) for i in lines("inputs.txt")})


def library_file(path):
    path = os.path.normcase(os.path.normpath(path))
    return any(path == d or path.startswith(d + os.sep) for d in library_directories)


def as_built(name):
    # a name's value as the build's flags leave it: the text after `#define `, None where undefined
    return predefined[name][len("#define "):] if name in predefined else None


spelled_of = {s[1:-1]: s for s in sections}  # (the converter knows a system header by its name)
base_sections = {}
for spelled in sections:
    found = macros("#include %s\n" % spelled)
    base_sections[spelled] = {n: line for n, line in kept_of(found).items() if n not in optimization[spelled]}
context_sections = {}


def section_in(spelled, context):
    # a header's section in a context of the library's values: its macros by name, and the names left undefined
    if not context:
        return base_sections[spelled], optimization[spelled]
    if (spelled, context) not in context_sections:
        first = "".join("#define %s\n" % v if v is not None else "#undef %s\n" % n for n, v in context)
        before, after = macros(first), macros(first + "#include %s\n" % spelled)
        unoptimizedBefore, unoptimized = macros(first, True), macros(first + "#include %s\n" % spelled, True)
        if not all(isinstance(x, dict) for x in (before, after, unoptimizedBefore, unoptimized)):
            sys.exit("system-macros.py: %s does not compile after the library's %s" % (spelled, first.replace("\n", "; ")))
        section, unoptimized = kept_of(after, before), kept_of(unoptimized, unoptimizedBefore)
        otherwise = sorted(n for n in set(section) | set(unoptimized) if section.get(n) != unoptimized.get(n))
        context_sections[(spelled, context)] = ({n: line for n, line in section.items() if n not in otherwise}, otherwise)
    return context_sections[(spelled, context)]


differences = {}  # (header, context, name) -> (the build's value, the section's, a file where)


def check(spelled, context, table, source):
    # the build's values after an #include of the header, against the section's that the converter defines there
    for name, line in section_in(spelled, context)[0].items():
        built = "#define " + table[name] if name in table else None
        if built != line and (spelled, context, name) not in differences:
            differences[(spelled, context, name)] = (built, line, source)


contexts = {}
for source in files:
    if not source.endswith(".c"):
        continue
    result = subprocess.run(clang + flags + preprocess + (["-Xclang", "-dI", "-Xclang", "-dD"] if cl else ["-dI", "-dD"]) + [source],
                            capture_output=True, text=True, errors="replace")
    if result.returncode != 0:
        sys.exit("system-macros.py: %s does not preprocess with the library's flags: %s" % (source, result.stderr.strip()[:500]))
    stack, values, table = [], {}, {}  # the files entered (path, the library's, the #include it is); the library's values; all
    pending = None  # an #include of a system header of the library's, until the build reads it or skips it
    for line in result.stdout.splitlines():
        m = marker_line.match(line)
        if m:
            path = re.sub(r"\\(.)", r"\1", m.group(1))
            path = path if path.startswith("<") else os.path.normcase(os.path.normpath(path))
            at = next((k for k in range(len(stack) - 1, -1, -1) if stack[k][0] == path), None)
            if at is not None:
                for left in stack[at + 1:]:
                    if left[2]:
                        check(*left[2], table, source)
                del stack[at + 1:]
                continue
            stack.append((path, not path.startswith("<") and library_file(path), pending))
            pending = None
            continue
        if pending:
            check(*pending, table, source)  # (its guard skipped it)
            pending = None
        i = include_line.match(line)
        if i:
            spelled = spelled_of.get(i.group(1))
            if stack and stack[-1][1] and spelled:
                context = tuple(sorted((n, values[n]) for n in dependencies[spelled] if n in values and values[n] != as_built(n)))
                if context:
                    contexts.setdefault(spelled, set()).add(context)
                pending = (spelled, context)
            continue
        d = directive_line.match(line)
        if d:
            name, text = d.group(2), (d.group(2) + d.group(3)).rstrip()
            if d.group(1) == "define":
                table[name] = text
            else:
                table.pop(name, None)
            if stack and stack[-1][1]:
                values[name] = text if d.group(1) == "define" else None
            else:
                values.pop(name, None)
    if pending:
        check(*pending, table, source)
if differences:
    for (spelled, context, name), (built, line, source) in sorted(differences.items(), key=lambda d: (d[0][0], d[0][2])):
        print("system-macros.py: %s: after an #include of %s%s, the build has %s, its section %s" % (
              source, spelled, " where the library has " + "; ".join("#define " + v if v is not None else "#undef " + n for n, v in context)
              if context else "", built or name + " undefined", line))
    sys.exit("system-macros.py: %d macros of system headers differ from the build's at the library's #include lines: no file written"
             % len(differences))
variants = {spelled: [(context,) + tuple(reversed(section_in(spelled, context)))
                      for context in sorted(found_contexts, key=lambda c: [(n, v or "") for n, v in c])]
            for spelled, found_contexts in contexts.items()}

out = args.out or os.path.join(config, "system-macros-" + args.platform + ("-arm64" if args.arm64 else "") + ".txt")
with open(out, "w", newline="\n") as f:
    f.write("// %s's system headers on %s, as its C build finds them: written by programs/factorio/system-macros.py\n"
            % (args.name, args.platform + (" arm64" if args.arm64 else "")))
    f.write("// (`python system-macros.py %s %s%s`, clang's -dM of each header alone with the library's flags), for the\n"
            % (args.name, args.platform, " --arm64" if args.arm64 else ""))
    f.write("// names the library's #if lines test and its #define lines use. kpp's converter reads it (SystemHeaders).\n")
    for spelled in sorted(sections, key=lambda s: s[1:-1]):
        f.write("#include %s\n" % spelled)
        if dependencies[spelled]:
            f.write("depends %s\n" % " ".join(dependencies[spelled]))
        if optimization[spelled]:
            f.write("optimization %s\n" % " ".join(optimization[spelled]))
        for line in sections[spelled]:
            f.write(line + "\n")
        for context, otherwise, kept in variants.get(spelled, []):
            f.write("#include %s\n" % spelled)
            for n, v in context:
                f.write("with #define %s\n" % v if v is not None else "with #undef %s\n" % n)
            if otherwise:
                f.write("optimization %s\n" % " ".join(otherwise))
            for name in sorted(kept):
                f.write(kept[name] + "\n")
    for spelled in sorted(missing, key=lambda s: s[1:-1]):
        f.write("missing %s\n" % spelled)
    for spelled in sorted(failing, key=lambda s: s[1:-1]):
        f.write("// %s does not compile alone here: %s\nfailing %s\n" % (spelled, failing[spelled], spelled))
print("system-macros.py: %s: %d headers found (%d macros, %d by optimization, %d headers depending on the library's, %d sections for "
      "the library's contexts), %d not found, %d not compiling alone"
      % (out, len(sections), sum(len(s) for s in sections.values()), sum(len(o) for o in optimization.values()),
         sum(1 for d in dependencies.values() if d), sum(len(v) for v in variants.values()), len(missing), len(failing)))
