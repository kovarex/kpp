#!/usr/bin/env python3
# Writes a C library's system headers as its C build finds them on a platform,
# programs/factorio/c-libraries/NAME/system-macros-PLATFORM.txt, which kpp's converter reads (SystemHeaders,
# compiler/src/Converter/PreprocessorConfiguration.inl; tools/ports/README.md, "The recipe"): for
# each system header the library's files include or ask about (__has_include), the macros an #include of it defines, as
# clang's -dM of the header alone with the library's flags prints them (with MinGW-w64's headers, Windows' SDK headers
# after the <windows.h> or <winsock2.h> they need first: lead), for the names the library's #if lines test, its
# #define lines use, its code calls and the arguments of its code's uses of its function-like macros have (C expands a
# system macro there before a macro stringizes or pastes it, and so does the converter), and the names those macros'
# bodies use, and its object-like macros of type words and qualifiers that the code names (X11's `#define Bool int`,
# `#define _Xconst const`: the converter writes them out where the code names them, as kpp's C import declares nothing
# of such a name that the converted code could name, systemTypeMacros; each as the import has it) and those that call a
# function the import declares or are members' paths (glibc's `#define SIGRTMAX (__libc_current_sigrtmax ())`,
# linux/input.h's `#define input_event_sec time.tv_sec`: systemExpressionMacros, written out too) or whose body is an
# integer 0 (X11's `#define None 0L`, which the converter writes nullptr for where the code gives it to a pointer or
# compares it with one, as C takes it there for a null pointer constant), its function-like macros as kpp's C import
# reads the header (the converter writes them out where the code calls them, as C expands them, and the converted code
# compiles against the import's declarations: glibc's __FDS_BITS(set) is ((set)->fds_bits) there, with _GNU_SOURCE, and
# ((set)->__fds_bits) in a C build without it; an object-like macro their bodies use that the two have otherwise is an
# error); a C or POSIX header's function-like macros whose names it declares a function of too (`functions NAME ...`:
# the converter keeps a call of one the function's, C11 7.1.4); the library's own macros that change them, which the
# header's #if lines test (`depends NAME ...`: each of the library's #defines of the name before the header, and of the
# names its body uses, makes the -dM of the two differ from the converter's reading, the library's macro and then the
# header's); the headers the build does not find (`missing <H>`), and those it finds that do not compile alone
# (`failing <H>`, an #error off their platform). The converter reads no system header itself: what an #if of a system
# macro answers comes from this file, made where the platform's headers are, and an #include of a missing or failing
# header, or of one whose `depends` macro the library has made otherwise than the build's flags, is an error, but where
# the library's files include the header so: each such context has a section of its own after the header's
# (`with #define NAME BODY` or `with #undef NAME` lines, the library's values it holds for, then the -dM of the header
# after them), as clang's -E -dD of the library's .c files finds the contexts (SDL3's SDL_internal.h, which each of its
# files includes first, defines _GNU_SOURCE before any system header, which glibc's features.h reads).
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
# inputs.txt and includes.txt as convert.cmd's conversion reads them, and the files in-place-includes.txt writes into
# their includers (read for their names, never preprocessed alone); a header the library's own directories or its
# include directories have is the library's, not the system's, as the converter finds it.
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
parser.add_argument("--import-define", action="append", default=[], metavar="NAME[=VALUE]",
                    help="a macro the program gives kpp's C import (`extern \"C\" define NAME;`), which reads the headers with it")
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
# (and the files in-place-includes.txt writes into the files that include them, `FILE: HEADER` below the converter's
# --convert-base, FACTORIO here: their #if lines and code are their includers', OpenSSL's crypto/LPdir_unix.c in o_dir.c,
# whose preprocessing reads them, as they do not compile alone; also where sources.txt names one, as OpenSSL's names
# LPdir_unix.c, which a source edit changes)
in_place = set()
for line in lines("in-place-includes.txt"):
    if ": " in line:
        path = os.path.normpath(os.path.join(args.factorio, native(line.split(": ", 1)[1])))
        if os.path.exists(path):
            if path not in files:
                files.append(path)
            in_place.add(path)

# The headers the files include or ask about, the names their #if lines test and their #define lines use, and
# their own macros: each #define's text after `#define ` by name, None for an #undef.
include = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')
has_include = re.compile(r'__has_include\s*\(\s*([<"])([^>"]+)[>"]\s*\)')
identifier = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
headers, names, own, called, named, codes = set(), set(), {}, set(), set(), []


def kpp_own(name):
    # A name kpp has its own of, which the converter writes as kpp's and never out from a system header (SourceConfiguration.inl's
    # systemFunctionMacros has the same ones): assert, va_arg, offsetof, alloca, the math classification, and the SSE
    # operations clang's intrinsics headers have as macros (_mm_shuffle_ps, _MM_SHUFFLE), which kpp's code generator builds.
    return name in {"assert", "va_start", "va_end", "va_arg", "va_copy", "__va_copy", "offsetof", "alloca", "fpclassify", "signbit",
                    "isnan", "isinf", "isfinite", "isnormal"} or name.startswith(("_mm_", "_MM_"))


for path in files:
    with open(path, encoding="latin-1") as f:
        text = f.read()
    # a directive's continuation lines joined, each comment a space, as C's translation phases leave them
    text = text.replace("\\\r\n", " ").replace("\\\n", " ")
    # the names its code calls (`NAME (` outside directives, comments and literals): a system header's function-like
    # macro of one is written out at its uses by the converter, as C expands it there (SystemHeaders), but where the
    # header declares a function of the name too (`functions`), which the call is
    code = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'',
                  lambda m: "\n" * m.group(0).count("\n") if m.group(0)[0] == "/" else " ", text, flags=re.S)
    code = re.sub(r"^[ \t]*#[^\n]*", "", code, flags=re.M)
    called.update(m.group(1) for m in re.finditer(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*\(", code))
    # (and every name it has: a system header's macro of type words and qualifiers is written out where the code names it)
    named.update(identifier.findall(code))
    codes.append(code)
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
names |= {n for n in called if not kpp_own(n)}
# And the names in the arguments of the code's uses of the library's function-like macros: C expands a system header's
# macro there before it puts the argument in, where the macro passes it on to one that stringizes or pastes it, and the
# converter does so with the macros this file has (SDL3's `SDL_assert_release(viewport != NULL)`, which
# SDL_enabled_assert stringizes: "viewport != ((void*)0)").
function_like = {n for n, texts in own.items() if any(t is not None and t[len(n):].startswith("(") for t in texts)}
for code in codes:
    for m in re.finditer(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*\(", code):
        if m.group(1) not in function_like:
            continue
        depth, end = 1, m.end()
        while end < len(code) and depth:
            depth += {"(": 1, ")": -1}.get(code[end], 0)
            end += 1
        names.update(n for n in identifier.findall(code[m.end():end - 1]) if not kpp_own(n))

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

# The headers as kpp's C import reads them, once for the whole program (CImport.cpp's importIncludeArgs): clang's C for
# the target from its sysroot, unoptimized, with _GNU_SOURCE on Linux (glibc as g++ and clang++ read it, for the game's
# C++), and none of the library's flags. The converted library compiles against the import's declarations, so a
# function-like macro the converter writes out where the code calls it is the import's: glibc's __FDS_BITS(set) is
# ((set)->fds_bits) there, its fd_set's member, but ((set)->__fds_bits) in the library's C build without _GNU_SOURCE.
importClang = [args.clang or stamp[1].strip()]
importFlags = ([] if cl else [f for f in flags if f.startswith(("--target=", "--sysroot="))]) + ["-x", "c", "-w"]
# (and the library's include directories, where a system header finds its own: SDL3's xf86drm.h its drm.h in libdrm's,
# `-I=/usr/include/libdrm`, which the program's import is given too)
importFlags += ["-I" + f[2:] if f.startswith("/I") else f for f in flags if f.startswith(("-I", "/I"))]
if args.platform == "linux":
    importFlags.append("-D_GNU_SOURCE")
importFlags += ["-D" + d for d in args.import_define]


def run(text, more, view="release"):
    # (view: "release", as flags.txt's release build compiles the library; "debug", as a debug build does, -O0 or /Od
    # after the flags, CLibraryBuild.cpp's libraryFlags; "import", as kpp's C import reads the headers, in clang's
    # own mode, whose `more` is -E -dM or -fsyntax-only)
    with tempfile.TemporaryDirectory() as directory:
        source = os.path.join(directory, "h.c")
        with open(source, "w") as f:
            f.write(text)
        command = importClang + importFlags if view == "import" else clang + flags + ([unoptimizedFlag] if view == "debug" else [])
        return subprocess.run(command + more + [source], capture_output=True, text=True, errors="replace")


def macros(text, view="release", cache={}):
    # the -dM of a file of `text`: name -> its #define line; None when the header is not found, and the first
    # error's line when it is found but does not compile alone (altivec.h's `#error "AltiVec support not
    # enabled"` off PowerPC), which the file names in a comment: the converter knows nothing of it then.
    if (text, view) in cache:
        return cache[(text, view)]
    result = run(text, ["-E", "-dM"] if view == "import" else preprocess + dump, view)
    if result.returncode != 0:
        errors = [l for l in result.stderr.splitlines() if re.search(r"\berror\b", l)]
        if errors and re.search(r"file not found|cannot open (source|include) file", errors[0], re.IGNORECASE) and "h.c" in errors[0]:
            cache[(text, view)] = None
        else:
            cache[(text, view)] = re.sub(r"^.*?(fatal )?error: ", "", errors[0] if errors else result.stderr.strip())
        return cache[(text, view)]
    out = {}
    for line in result.stdout.splitlines():
        m = define.match(line.rstrip())
        if m:
            out[m.group(1)] = line.rstrip()
    cache[(text, view)] = out
    return out


# The headers of C11 and POSIX.1-2017, whose function a function-like macro of the same name may stand for (C11 7.1.4,
# POSIX's 2.1.1, "Use of Functions"): its call is the function's then too. Other headers promise nothing of the sort (a
# debugging allocator's `#define my_malloc(n) my_malloc_at(n, __FILE__, __LINE__)` beside its my_malloc), nor does
# setjmp.h of its setjmp (C11 7.13.1.1: glibc's macro is _setjmp, which saves no signal mask, unlike its function).
standard_headers = set("""assert.h complex.h ctype.h errno.h fenv.h float.h inttypes.h iso646.h limits.h locale.h math.h signal.h
    stdalign.h stdarg.h stdatomic.h stdbool.h stddef.h stdint.h stdio.h stdlib.h stdnoreturn.h string.h tgmath.h threads.h time.h
    uchar.h wchar.h wctype.h aio.h arpa/inet.h cpio.h dirent.h dlfcn.h fcntl.h fmtmsg.h fnmatch.h ftw.h glob.h grp.h iconv.h
    langinfo.h libgen.h monetary.h mqueue.h ndbm.h net/if.h netdb.h netinet/in.h netinet/tcp.h nl_types.h poll.h pthread.h pwd.h
    regex.h sched.h search.h semaphore.h spawn.h strings.h stropts.h sys/ipc.h sys/mman.h sys/msg.h sys/resource.h sys/select.h
    sys/sem.h sys/shm.h sys/socket.h sys/stat.h sys/statvfs.h sys/time.h sys/times.h sys/types.h sys/uio.h sys/un.h sys/utsname.h
    sys/wait.h syslog.h tar.h termios.h trace.h ulimit.h unistd.h utime.h utmpx.h wordexp.h""".split())


def functions_of(spelled, section, first=""):
    # the function-like macros of a C or POSIX header's section (standard_headers) whose names it declares a function of
    # too, as `&(NAME)` (the name with no `(` after it: no macro's use) compiles after the #include, in the library's
    # build (`first`: its values before the header, a context's) and in kpp's C import, which declares the function the
    # converted call calls: a call of one may be the function's (C11 7.1.4), and the converter keeps it a call (glibc's
    # isupper, whose macro reads __ctype_b_loc's table).
    if spelled[1:-1] not in standard_headers:
        return []
    candidates = sorted(n for n, line in section.items() if define.match(line).group(2) and not kpp_own(n) and n != "setjmp")
    if not candidates:
        return []
    found = set(candidates)
    for view, text in (("release", first + "#include %s\n" % spelled), ("import", "#include %s\n" % spelled)):
        line = text.count("\n") + 1
        text += "".join("void *kpp_function_%d = (void *)&(%s);\n" % (k, n) for k, n in enumerate(candidates))
        result = run(text, ["/Zs", "/clang:-ferror-limit=0"] if cl and view != "import" else ["-fsyntax-only", "-ferror-limit=0"], view)
        failed = {int(m.group(1) or m.group(2)) for m in re.finditer(r"h\.c(?::(\d+):\d+|\((\d+),\d+\)): (?:fatal )?error", result.stderr)}
        if any(not line <= f < line + len(candidates) for f in failed) or (result.returncode != 0 and not failed):
            sys.exit("system-macros.py: %s's function test does not compile%s: %s" % (
                     spelled, " as kpp's C import reads it" if view == "import" else "", result.stderr.strip()[:500]))
        found &= {n for k, n in enumerate(candidates) if line + k not in failed}
    return sorted(found)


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


predefined, unoptimizedPredefined, importPredefined = macros(""), macros("", "debug"), macros("", "import")
for p in (predefined, unoptimizedPredefined, importPredefined):
    if not isinstance(p, dict):
        sys.exit("system-macros.py: clang fails on an empty file: %s" % p)


# The function declarations of a file as clang's -ast-print prints them (printed): the `declare` lines below give
# kpp's C import's, and an object-like macro whose body calls one is written out where the code names it
# (expression_macro).
attribute = re.compile(r"\b(?:__attribute__|__declspec)\s*\(")
storage = re.compile(r"\b(?:extern|static|inline|__inline__|__inline)\b\s*")
c_words = set("""auto break case char const continue default do double else enum extern float for goto if inline int long
    register restrict return short signed sizeof static struct switch typedef union unsigned void volatile while _Alignas
    _Alignof _Atomic _Bool _Complex _Generic _Imaginary _Noreturn _Static_assert _Thread_local asm __asm __asm__ __inline
    __inline__ __typeof__ __typeof typeof __extension__ __int128 __restrict""".split())


def without_attributes(text):
    # text without its `__attribute__((...))` and `__declspec(...)`
    out, k = "", 0
    for m in attribute.finditer(text):
        if m.start() < k:
            continue
        out += text[k:m.start()]
        depth, j = 0, m.end() - 1
        while j < len(text):
            depth += {"(": 1, ")": -1}.get(text[j], 0)
            if depth == 0:
                break
            j += 1
        k = j + 1
    return out + text[k:]


def printed_functions(printed):
    # the top-level function declarations of clang's -ast-print, a line each (a definition's first line, before its
    # `{`): name -> {(prototype, asm label)}. One whose declarator is no `NAME(...)` (a function returning a function
    # pointer of no typedef's name) is left out, and so its calls are typed as before. A prototype is written as kpp's
    # C import reads it: without C99's restrict, and a transparent union's typedef (glibc's __SOCKADDR_ARG with
    # _GNU_SOURCE, its connect's and bind's parameter) its first member's type, which the union passes as.
    out, unions, lines = {}, {}, printed.split("\n")
    for k, line in enumerate(lines):
        if line.startswith("typedef union") and "transparent_union" in line and k + 1 < len(lines):
            end = next((e for e in range(k + 1, len(lines)) if lines[e].startswith("}")), None)
            first = re.match(r"^\s*(.*?)\b[A-Za-z_][A-Za-z0-9_]*\s*;$", lines[k + 1])
            name = re.match(r"^\}\s*([A-Za-z_][A-Za-z0-9_]*)\s*;$", lines[end]) if end else None
            if first and name:
                unions[name.group(1)] = first.group(1).strip()
    for line in lines:
        if not line or line[0] in " \t}#" or line.startswith("typedef "):
            continue
        text = " ".join(without_attributes(line).split())
        for union, member in unions.items():
            text = re.sub(r"\b%s\b" % union, member, text)
        text = re.sub(r"\*\s+", "*", re.sub(r"\b(?:restrict|__restrict__|__restrict)\b\s*", "", text))
        paren = text.find("(")
        m = re.match(r"^([A-Za-z_][A-Za-z0-9_ *]*?[ *])([A-Za-z_][A-Za-z0-9_]*)$", text[:paren].rstrip()) if paren > 0 else None
        if not m or m.group(2) in c_words or not storage.sub("", m.group(1)).strip():
            continue
        depth, j = 0, paren
        while j < len(text):
            depth += {"(": 1, ")": -1}.get(text[j], 0)
            if depth == 0:
                break
            j += 1
        rest = text[j + 1:].strip()
        label = re.match(r'(?:asm|__asm__|__asm)\s*\(\s*"([^"]*)"\s*\)\s*', rest)
        if label:
            rest = rest[label.end():]
        if j == len(text) or rest not in (";", "{"):
            continue
        prototype = storage.sub("", m.group(1)) + m.group(2) + text[paren:j + 1]
        out.setdefault(m.group(2), set()).add((prototype, label.group(1) if label else None))
    return out


# C++'s keywords that are no C keywords, which kpp has as its keywords (compiler/src/lexer.hpp's KPP_KEYWORDS): a C
# header's typedef of such a name (stddef.h's `typedef int wchar_t`) is kpp's type, no typedef of the converter's.
cpp_keywords = set("""alignas alignof and and_eq asm bitand bitor bool catch char8_t char16_t char32_t class compl concept
    consteval constexpr constinit const_cast co_await co_return co_yield decltype delete dynamic_cast explicit export false
    friend mutable namespace new noexcept not not_eq nullptr operator or or_eq private protected public reinterpret_cast
    requires static_assert static_cast template this thread_local throw true try typeid typename using virtual wchar_t
    when xor xor_eq""".split())
cpp_type_words = {"wchar_t", "char8_t", "char16_t", "char32_t"}  # (C's typedefs, kpp's types: a member's type may be one)


def printed_types(printed):
    # the top-level typedefs, enumerations, structs and unions of clang's -ast-print, each as a `declare` line writes it,
    # on one line and without its `;` and attributes: name -> declaration, an enumeration's tag as "enum TAG" (`typedef
    # enum X {...} Y` under both), a struct's or union's as "struct TAG" (C has one namespace of their tags). A struct's
    # or union's definition is its own (`struct X {...}`, and `typedef struct X Y` beside it for Y), one without a tag
    # its typedef's (`typedef struct {...} Y`); one whose members name a word kpp has as a keyword is left out, a typedef
    # of its tag kept (X11's XVisualInfo, a `typedef struct {...}` with an `int class;`, whole). Left out too: a typedef
    # of a vector or of a mode attribute's type (__m128i's `__attribute__((__vector_size__(16)))`, which is no integer),
    # one whose declarator this does not read (a function type's: `typedef void handler(int)`, or several: `} A, *PA;`)
    # and one that declares a name kpp has as a keyword (cpp_keywords).
    out, lines, k = {}, printed.split("\n"), 0
    while k < len(lines):
        line, k = lines[k], k + 1
        if not line or line[0] in " \t}#":
            continue
        if line.rstrip().endswith("{"):
            end = next((e for e in range(k, len(lines)) if lines[e].startswith("}")), None)
            if end is None:
                break
            head = " ".join(without_attributes(line.rstrip()[:-1]).split())
            body = " ".join(without_attributes(" ".join(lines[k:end])).split())
            tail = re.sub(r"\s+;$", ";", " ".join(without_attributes(lines[end]).split()))
            k = end + 1
            m = re.match(r"^(typedef )?(enum|struct|union)(?: ([A-Za-z_][A-Za-z0-9_]*))?$", head)
            name = re.match(r"^\}\s*([A-Za-z_][A-Za-z0-9_]*)\s*;$", tail)
            if not m or (m.group(1) and not name) or (not m.group(1) and tail != "};"):
                continue
            enumerators = re.findall(r"(?:^|,)\s*([A-Za-z_][A-Za-z0-9_]*)", body)
            if (name and name.group(1) in cpp_keywords) or (m.group(2) == "enum" and cpp_keywords & set(enumerators)):
                continue
            if m.group(2) == "enum" and (m.group(3) or m.group(1)):
                text = "%senum%s { %s } %s" % (m.group(1) or "", " " + m.group(3) if m.group(3) else "", body,
                                               name.group(1) if m.group(1) else "")
                for key in ([name.group(1)] if m.group(1) else []) + (["enum " + m.group(3)] if m.group(3) else []):
                    out[key] = text.rstrip()
                continue
            members = not (set(identifier.findall(body)) & (cpp_keywords - cpp_type_words))
            if m.group(3) and members:
                out["struct " + m.group(3)] = "%s %s { %s }" % (m.group(2), m.group(3), body)
            if m.group(1) and m.group(3):
                out[name.group(1)] = "typedef %s %s %s" % (m.group(2), m.group(3), name.group(1))
            elif m.group(1) and members:
                out[name.group(1)] = "typedef %s { %s } %s" % (m.group(2), body, name.group(1))
            continue
        if not line.startswith("typedef ") or not line.rstrip().endswith(";") or re.search(r"vector|__mode__|\bmode\b", line):
            continue
        text = " ".join(without_attributes(line.rstrip()[:-1]).split())
        pointer = re.search(r"\(\s*\*+\s*(?:const\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*\)", text)
        plain = re.search(r"([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\]\s*)*$", text)
        name = pointer or (plain if "(" not in text else None)
        if name and name.group(1) not in c_words and name.group(1) not in cpp_keywords:
            out[name.group(1)] = text
    return out


printed_type_lists = {}  # (text, view) -> its printed_types


def printed(text, view, cache={}):
    # the function declarations of a file of `text` (printed_functions), or why it does not compile; its typedefs and
    # enumerations in printed_type_lists
    if (text, view) not in cache:
        more = ["-fsyntax-only"] if view == "import" or not cl else ["/Zs"]
        result = run(text, more + ["-Xclang", "-ast-print"], view)
        cache[(text, view)] = printed_functions(result.stdout) if result.returncode == 0 else result.stderr.strip()[:500]
        printed_type_lists[(text, view)] = printed_types(result.stdout) if result.returncode == 0 else {}
    return cache[(text, view)]


def included(spelled, cache={}):
    # The text that reads a header for its declarations: an #include of it alone, or after <sys/types.h> where kpp's C
    # import does not read it alone but does after that, as FreeBSD's headers expect (style(9): <sys/types.h> or
    # <sys/param.h> first; its sys/ktls.h and crypto/cryptodev.h name uint8_t) and the library's files have it, which
    # include sys/types.h before them; on Windows after <windows.h>, which the SDK's headers expect first (wincrypt.h
    # names its LONG, tlhelp32.h its HANDLE), or after <winsock2.h>, which includes it, as Winsock's expect (mstcpip.h
    # names u_long). kpp's C import reads the program's headers in one file, in the order the code imports them.
    if spelled not in cache:
        alone = "#include %s\n" % spelled
        cache[spelled] = alone
        if not cl and isinstance(printed(alone, "import"), str):
            for first in ["<windows.h>", "<winsock2.h>"] if args.platform == "windows" else ["<sys/types.h>"]:
                after = "#include %s\n" % first + alone
                if spelled != first and isinstance(printed(after, "import"), dict):
                    cache[spelled] = after
                    break
    return cache[spelled]


def import_functions(spelled):
    # the functions kpp's C import declares after an #include of the header, by name (none where it does not read it)
    functions = printed(included(spelled), "import")
    return set(functions) if isinstance(functions, dict) else set()


def lead(spelled):
    # The text before an #include of the header that its section is made after: on Windows with MinGW-w64's headers in
    # their own mode (no clang-cl), the header kpp's C import reads it after (included), <windows.h> or <winsock2.h>,
    # which the SDK's headers expect first and whose macros their #if lines test: wincrypt.h's CALG_SHA_256 is `#if
    # NTDDI_VERSION > NTDDI_WINXPSP2`, which windows.h's sdkddkver.h defines from _WIN32_WINNT, and wincrypt.h alone
    # leaves undefined (OpenSSL's e_capi.c includes windows.h, then wincrypt.h). Elsewhere nothing: the headers that
    # FreeBSD's import reads after <sys/types.h> are read alone here, as they were (their sections as before).
    if cl or args.platform != "windows":
        return ""
    return included(spelled)[:-len("#include %s\n" % spelled)]


def kept_after(found, first, view, declared):
    # kept_of of a header's -dM after `first` (its lead): with none, the names it defines otherwise than the build's
    # flags (the predefines of the view); after a header, those it defines otherwise than that header alone (whose own
    # section the converter has where the library included it first), with the names their bodies use that the build
    # defines otherwise than its flags
    predefines = predefined if view == "release" else unoptimizedPredefined
    if not first:
        return kept_of(found, predefines, declared)
    kept = kept_of(found, macros(first, view), declared)
    todo = sorted(kept)
    while todo:
        body = define.match(found[todo.pop()]).group(3) or ""
        for u in identifier.findall(re.sub(r'"(\\.|[^"\\])*"', " ", body)):
            if u in found and u not in kept and found[u] != predefines.get(u):
                kept[u] = found[u]
                todo.append(u)
    return kept


type_words = {"const", "volatile", "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned"}


def type_macro(line):
    # an object-like macro whose body is type words and qualifiers (X11's `#define Bool int`, `#define _Xconst const`),
    # which the converter writes out where the code names it (MacroKinds.inl's systemTypeMacros), but C's bool, true and
    # false (stdbool.h's), which it writes as kpp's
    m = define.match(line)
    words = (m.group(3) or "").split() if m and not m.group(2) else []
    return bool(words) and m.group(1) not in ("bool", "true", "false") and all(w in type_words for w in words)


def zero_macro(line):
    # an object-like macro whose body is an integer 0 (X11's `#define None 0L`), which the converter writes nullptr for
    # where the code gives it to a pointer or compares it with one, as C takes it there for a null pointer constant
    # (FileConverterC.inl's cZeroMacroToNullPointer)
    m = define.match(line)
    return bool(m) and not m.group(2) and re.fullmatch(r"[()\s]*0+[uUlL]*[()\s]*", m.group(3) or "") is not None


token = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[A-Za-z_][A-Za-z0-9_]*|\.?[0-9][A-Za-z0-9_.]*|->|\S')


def expression_macro(line, declared):
    # an object-like macro whose body calls a function that kpp's C import declares after the header (`declared`,
    # import_functions: glibc's signal.h `#define SIGRTMIN (__libc_current_sigrtmin ())`; not a function-like macro,
    # linux/hidraw.h's `#define HIDIOCGRDESCSIZE _IOR('H', 0x01, int)`, which the import makes a constant of, nor a
    # compiler's builtin, glibc's `#define INFINITY (__builtin_inff ())`, which kpp's clib declares) or is a member's path
    # (linux/input.h's `#define input_event_sec time.tv_sec`), of which the import declares nothing: the converter writes
    # it out where the code names it (SourceConfiguration.inl's systemExpressionMacros, whose rule this is), but errno,
    # which it writes as kpp's, and C's streams, which kpp's clib declares
    m = define.match(line)
    if not m or m.group(2) or m.group(1) in ("errno", "stdin", "stdout", "stderr"):
        return False
    tokens = token.findall(m.group(3) or "")
    for k in range(len(tokens) - 1):
        if tokens[k + 1] == "(" and tokens[k] in declared:
            return True
        if tokens[k] in (".", "->") and k > 0 and identifier.fullmatch(tokens[k + 1]) and \
                (identifier.fullmatch(tokens[k - 1]) or tokens[k - 1] in (")", "]")):
            return True
    return False


def kept_of(found, predefined=predefined, declared=frozenset()):
    # the tested names a file's macros define otherwise than the predefines, the names their bodies use, and the type,
    # expression and zero macros the code names (type_macro, expression_macro of the functions `declared`, zero_macro)
    kept = set()
    todo = [n for n in names if n in found and found[n] != predefined.get(n)]
    todo += [n for n in named - names if n in found and (type_macro(found[n]) or expression_macro(found[n], declared) or
                                                         zero_macro(found[n])) and found[n] != predefined.get(n)]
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
        return {n: line for n, line in kept_of(found, declared=import_functions(spelled)).items() if n not in ignored}

    out = []
    for name in sorted(set().union(*[tested(p) for p in read_files("#include %s\n" % spelled)]) & own.keys()):
        for definition in sorted(own[name], key=lambda d: (d is None, d or "")):
            if definition is None and name not in predefined:
                continue
            first = prelude(name, definition)
            first = first + lead(spelled) if first is not None else None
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


importDifferences = []  # where kpp's C import and the build differ in what the converter writes out


def as_imported(spelled, section, found, otherwise, context=""):
    # A section as the converter writes its function-like macros out: each as kpp's C import has it (the converted code
    # compiles against the import's declarations), with those its body uses, as the import has them too, and the
    # object-like macros its body uses, which the converter writes out in it as the section has them, or leaves to the
    # import: each must be the import's and the build's alike (`found`, the build's -dM after the header). One that the
    # import has otherwise, or that the build does not define, is an error (importDifferences); kpp's own names and those
    # optimization changes (`otherwise`), which the converter does not write out, are left as the build has them.
    imported = macros(lead(spelled) + "#include %s\n" % spelled, "import")
    if not isinstance(imported, dict):
        importDifferences.append("kpp's C import does not read %s%s: %s" % (spelled, context, imported or "not found"))
        return section
    out, seen = dict(section), set()
    todo = sorted((n for n, line in section.items() if define.match(line).group(2) and not kpp_own(n)), reverse=True)
    while todo:
        n = todo.pop()
        if n in seen:
            continue
        seen.add(n)
        line, built = imported.get(n), found.get(n)
        m = define.match(line) if line else None
        if not m or not m.group(2) or not built or not define.match(built).group(2):
            importDifferences.append("%s%s: %s, which the converter writes out, is %s in the build, %s in kpp's C import" % (
                                     spelled, context, n, built or "undefined", line or "undefined"))
            continue
        out[n] = line
        parameters = set(identifier.findall(m.group(2)))
        for u in identifier.findall(re.sub(r'"(\\.|[^"\\])*"', " ", m.group(3) or "")):
            if u in parameters or u in seen or u in otherwise or kpp_own(u):
                continue
            if u in imported and define.match(imported[u]).group(2):
                todo.append(u)
                continue
            if found.get(u) != imported.get(u):
                importDifferences.append("%s%s: %s, which %s uses, is %s in the build, %s in kpp's C import" % (
                                         spelled, context, u, n, found.get(u) or "undefined", imported.get(u) or "undefined"))
                seen.add(u)
            elif u in imported and imported[u] != importPredefined.get(u):
                out[u] = imported[u]
    # (a type or expression macro, written out where the code names it, is the import's too: the converted code compiles
    # against its declarations)
    for n, line in section.items():
        if (type_macro(line) or expression_macro(line, import_functions(spelled))) and imported.get(n) != line:
            importDifferences.append("%s%s: %s, which the converter writes out, is %s in the build, %s in kpp's C import" % (
                                     spelled, context, n, line, imported.get(n) or "undefined"))
    return out


sections, missing, failing, dependencies, optimization, functions = {}, [], {}, {}, {}, {}
for quote, header in sorted(headers, key=lambda h: h[1]):
    spelled = ("<%s>" if quote == "<" else '"%s"') % header
    first = lead(spelled)
    found = macros(first + "#include %s\n" % spelled)
    if found is None:
        missing.append(spelled)
        continue
    if isinstance(found, str):
        failing[spelled] = found
        continue
    # (the names a debug build's -O0 gives otherwise: left undefined, as the conversion is one for every configuration)
    declared = import_functions(spelled)
    section, unoptimized = kept_after(found, first, "release", declared), macros(first + "#include %s\n" % spelled, "debug")
    unoptimized = kept_after(unoptimized, first, "debug", declared) if isinstance(unoptimized, dict) else {}
    optimization[spelled] = sorted(n for n in set(section) | set(unoptimized) if section.get(n) != unoptimized.get(n))
    written = as_imported(spelled, {n: line for n, line in section.items() if n not in optimization[spelled]}, found, optimization[spelled])
    sections[spelled] = [written[n] for n in sorted(written)]
    functions[spelled] = functions_of(spelled, written)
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
# error (but for one in the text alone, same(), which the file says where the tokens differ: `same NAME BODY` after the
# section's lines, the build's text), and the script writes no file.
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
    found = macros(lead(spelled) + "#include %s\n" % spelled)
    base_sections[spelled] = {n: line for n, line in kept_after(found, lead(spelled), "release", import_functions(spelled)).items()
                              if n not in optimization[spelled]}
context_sections, context_written, context_functions = {}, {}, {}


def section_in(spelled, context):
    # a header's section in a context of the library's values: its macros by name, and the names left undefined
    if not context:
        return base_sections[spelled], optimization[spelled]
    if (spelled, context) not in context_sections:
        first = "".join("#define %s\n" % v if v is not None else "#undef %s\n" % n for n, v in context) + lead(spelled)
        before, after = macros(first), macros(first + "#include %s\n" % spelled)
        unoptimizedBefore, unoptimized = macros(first, "debug"), macros(first + "#include %s\n" % spelled, "debug")
        if not all(isinstance(x, dict) for x in (before, after, unoptimizedBefore, unoptimized)):
            sys.exit("system-macros.py: %s does not compile after the library's %s" % (spelled, first.replace("\n", "; ")))
        declared = import_functions(spelled)
        section, unoptimized = kept_of(after, before, declared), kept_of(unoptimized, unoptimizedBefore, declared)
        otherwise = sorted(n for n in set(section) | set(unoptimized) if section.get(n) != unoptimized.get(n))
        context_sections[(spelled, context)] = ({n: line for n, line in section.items() if n not in otherwise}, otherwise)
        context_written[(spelled, context)] = as_imported(spelled, context_sections[(spelled, context)][0], after, otherwise,
                                                          " where the library has " + first.strip().replace("\n", "; "))
        context_functions[(spelled, context)] = functions_of(spelled, context_written[(spelled, context)], first)
    return context_sections[(spelled, context)]


differences = {}  # (header, context, name) -> (the build's value, the section's, a file where)
other_texts = {}  # (header, context) -> {name: the build's texts of it there that are the section's constant: `same` lines}


def same(spelled, context, built, line, table, cache={}):
    # Two definitions of a name that differ in their text alone, which the converter may take for one another: the same
    # tokens (C's NULL, `((void*)0)` in clang's stddef.h and `((void *)0)` in FreeBSD's sys/_null.h, which defines it
    # where no header has), or object-like macros whose bodies are integer constants of the same value and type (a
    # FreeBSD build's CHAR_BIT after its <limits.h> is clang's limits.h's `__CHAR_BIT__`, which <sys/param.h> alone
    # has as sys/limits.h's `__CHAR_BIT`: clang's limits.h includes FreeBSD's, then defines its own), as clang compiles
    # the two after the header in the context, the build's text with the build's macros there (table) of the names it
    # uses that the header alone leaves undefined, and of those their bodies use (MinGW-w64's SIZE_MAX is `_UI64_MAX`
    # after its <stdint.h> where its <limits.h> came first, which defines both, each header SIZE_MAX only where the
    # other has not, and <stdint.h> alone has no _UI64_MAX). The converter takes the same tokens for one another, and
    # the constants where the file says so (other_texts: SystemHeaders::same).
    if built is None:
        return False
    a, b = define.match(built), define.match(line)
    if not a or not b or a.group(1) != b.group(1) or a.group(2) != b.group(2):
        return False
    if token.findall(a.group(3) or "") == token.findall(b.group(3) or ""):
        return True
    if a.group(2) or not a.group(3) or not b.group(3):
        return False
    builds, todo = {}, identifier.findall(a.group(3))
    while todo:
        n = todo.pop()
        if n in builds or n not in table:
            continue
        builds[n] = "#ifndef %s\n#define %s\n#endif\n" % (n, table[n])
        todo += identifier.findall(define.match("#define " + table[n]).group(3) or "")
    first = "".join("#define %s\n" % v if v is not None else "#undef %s\n" % n for n, v in context)
    text = first + included(spelled) + "".join(builds[n] for n in sorted(builds)) + "_Static_assert((%s) == (%s) && " \
        "_Generic((%s), __typeof__(%s): 1, default: 0), \"the same\");\n" % (a.group(3), b.group(3), a.group(3), b.group(3))
    if text not in cache:
        cache[text] = run(text, ["-fsyntax-only"]).returncode == 0
    return cache[text]


def check(spelled, context, table, source):
    # the build's values after an #include of the header, against the section's that the converter defines there
    for name, line in section_in(spelled, context)[0].items():
        built = "#define " + table[name] if name in table else None
        if built == line or (spelled, context, name) in differences:
            continue
        if not same(spelled, context, built, line, table):
            differences[(spelled, context, name)] = (built, line, source)
        elif token.findall(define.match(built).group(3) or "") != token.findall(define.match(line).group(3) or ""):
            other_texts.setdefault((spelled, context), {}).setdefault(name, set()).add(define.match(built).group(3))


push_pop = re.compile(r'^[ \t]*#[ \t]*pragma[ \t]+(push|pop)_macro[ \t]*\([ \t]*"([A-Za-z_][A-Za-z0-9_]*)"[ \t]*\)', re.M)
directive_text = re.compile(r"^[ \t]*#[ \t]*(define|undef)[ \t]+([A-Za-z_][A-Za-z0-9_]*)", re.M)


def saved_names(path, cache={}):
    # The names whose every #define and #undef in a file stands between its `#pragma push_macro("NAME")` and the next
    # `#pragma pop_macro("NAME")`, which restores the name's macro as it was before: lines that clang's -E -dD does not
    # print, so that it shows the #undef or #define between them alone (MinGW-w64's stdlib.h, winnt.h and intrin.h save
    # _rotr, #undef it, declare its function and restore it, clang's ia32intrin.h's macro). The build's values take no
    # such #define or #undef of the file's.
    if path not in cache:
        names = set()
        if not path.startswith("<") and os.path.isfile(path):
            with open(path, encoding="latin-1") as f:
                text = f.read()
            events = sorted([(m.start(), m.group(1), m.group(2)) for m in push_pop.finditer(text)] +
                            [(m.start(), m.group(1), m.group(2)) for m in directive_text.finditer(text)])
            depth, saved, unsaved = {}, set(), set()
            for _, kind, name in events:
                if kind == "push":
                    depth[name] = depth.get(name, 0) + 1
                elif kind == "pop":
                    depth[name] = max(depth.get(name, 0) - 1, 0)
                else:
                    (saved if depth.get(name) else unsaved).add(name)
            names = saved - unsaved
        cache[path] = names
    return cache[path]


contexts, plain = {}, set()  # (plain: the headers some #include of the library's reads where it has made no `depends` macro otherwise)
built_calls = set()
for source in files:
    if not source.endswith(".c") or source in in_place:
        continue
    result = subprocess.run(clang + flags + preprocess + (["-Xclang", "-dI", "-Xclang", "-dD"] if cl else ["-dI", "-dD"]) + [source],
                            capture_output=True, text=True, errors="replace")
    if result.returncode != 0:
        sys.exit("system-macros.py: %s does not preprocess with the library's flags: %s" % (source, result.stderr.strip()[:500]))
    stack, values, table, code = [], {}, {}, []  # the files entered (path, the library's, the #include it is); the library's values; all; its code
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
                else:
                    plain.add(spelled)
                pending = (spelled, context)
            continue
        d = directive_line.match(line)
        if d:
            name, text = d.group(2), (d.group(2) + d.group(3)).rstrip()
            if stack and name in saved_names(stack[-1][0]):
                continue  # (its #pragma pop_macro restores the name: saved_names)
            if d.group(1) == "define":
                table[name] = text
            else:
                table.pop(name, None)
            if stack and stack[-1][1]:
                values[name] = text if d.group(1) == "define" else None
            else:
                values.pop(name, None)
        elif stack and stack[-1][1] and not line.startswith("#"):
            code.append(line)
    if pending:
        check(*pending, table, source)
    # (the names the library's code calls in its build, its macros written out: what the converted code calls)
    built_calls.update(re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*\(", re.sub(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', " ", "\n".join(code))))
if differences:
    for (spelled, context, name), (built, line, source) in sorted(differences.items(), key=lambda d: (d[0][0], d[0][2])):
        print("system-macros.py: %s: after an #include of %s%s, the build has %s, its section %s" % (
              source, spelled, " where the library has " + "; ".join("#define " + v if v is not None else "#undef " + n for n, v in context)
              if context else "", built or name + " undefined", line))
    sys.exit("system-macros.py: %d macros of system headers differ from the build's at the library's #include lines: no file written"
             % len(differences))
variants = {spelled: [(context, section_in(spelled, context)[1], context_written[(spelled, context)])
                      for context in sorted(found_contexts, key=lambda c: [(n, v or "") for n, v in c])]
            for spelled, found_contexts in contexts.items()}

# The C declarations kpp's C import has of the functions the library's code calls, and of those the function-like macros
# and the expression macros the converter writes out call (`declare PROTOTYPE;`, as clang's -ast-print of the header
# prints it, without its attributes, storage class, `inline`, body and asm label): the converter types such a call by
# them where C converts what kpp asks a cast for (a void* argument given to an object pointer parameter, OpenSSL's
# `SSL_SESSION_free(ptr)` of a void* ptr; a void* result given to an object pointer, X509_get_ext_d2i's; a pointer to
# const given to a pointer to non-const, EVP_PKEY_get0_RSA's result). The converted code calls the import's function, so
# one that the build declares otherwise after an #include of the library's (as the library has its `depends` macros
# there) is an error: glibc's strerror_r is GNU's in the import, with _GNU_SOURCE, `char *strerror_r(...)`, and POSIX's
# in a C build without it, `int strerror_r(...) asm("__xpg_strerror_r")`, which returns no string.
# (and the names that the library's own macros it calls write, theirs too: curl's `#define strtooff strtoll`)
wanted, todo = set(), sorted(n for n in called if not kpp_own(n))
while todo:
    n = todo.pop()
    if n in wanted:
        continue
    wanted.add(n)
    for d in own.get(n, ()):
        if d:
            body = re.sub(r'"(\\.|[^"\\])*"', " ", re.sub(r"^[A-Za-z_][A-Za-z0-9_]*(\([^)]*\))?", "", d))
            todo += [u for u in identifier.findall(body) if u not in wanted and not kpp_own(u)]
for spelled in sections:
    for line in sections[spelled] + [line for _, _, kept in variants.get(spelled, []) for line in kept.values()]:
        m = define.match(line)
        if m and (m.group(2) or expression_macro(line, import_functions(spelled))):
            body = re.sub(r'"(\\.|[^"\\])*"', " ", m.group(3) or "")
            wanted |= {n for n in re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*\(", body) if not kpp_own(n)}
declarations = {}  # name -> its prototypes in kpp's C import
# (the functions whose difference the library's import-differences-PLATFORM.txt accepts, a line each, `NAME why`: what
# the converted code does about it, curl's strerror_r its GNU branch, which its conversion takes)
platform_name = args.platform + ("-arm64" if args.arm64 else "")
accepted = {line.split()[0]: line[len(line.split()[0]):].strip() for line in lines("import-differences-%s.txt" % platform_name)}
differing = {}  # name -> the first header, context and declarations where the build and the import differ


def spelled_as(prototypes):
    return " and ".join(p + (' asm("%s")' % label if label else "") for p, label in sorted(prototypes, key=lambda x: (x[0], x[1] or "")))


for spelled in sorted(sections, key=lambda s: s[1:-1]):
    imported = printed(included(spelled), "import")
    if isinstance(imported, str):
        importDifferences.append("kpp's C import does not read %s: %s" % (spelled, imported))
        continue
    imported = {n: p for n, p in imported.items() if n in wanted}
    for name, prototypes in imported.items():
        declarations.setdefault(name, set()).update(prototypes)
    # (as the build reads the header where the library has made no `depends` macro otherwise, unless every #include of
    # it in the library's files is in a context of its own: one that another library's header includes, SDL3's
    # SDL_stdinc.h's <stdio.h> in SDL_mixer's build, is read so)
    plainly = spelled in plain or spelled not in contexts
    for context in ([()] if plainly else []) + sorted(contexts.get(spelled, set()), key=lambda c: [(n, v or "") for n, v in c]):
        first = "".join("#define %s\n" % v if v is not None else "#undef %s\n" % n for n, v in context)
        where = " where the library has " + first.strip().replace("\n", "; ") if context else ""
        built = printed(first + included(spelled), "release") if imported else {}
        if isinstance(built, str):
            importDifferences.append("%s does not compile%s: %s" % (spelled, where, built))
            continue
        for name in sorted(n for n in imported if n in built and n in built_calls and built[n] != imported[n]):
            differing.setdefault(name, (spelled, where, built[name], imported[name]))
for name, (spelled, where, built, imported) in sorted(differing.items()):
    if name not in accepted:
        importDifferences.append("%s, which the library calls, is declared `%s` in the build, `%s` in kpp's C import (after an #include of %s%s)"
                                 % (name, spelled_as(built), spelled_as(imported), spelled, where))
for name in sorted(set(accepted) - set(differing)):
    importDifferences.append("import-differences-%s.txt accepts %s, which the build and kpp's C import declare alike" % (platform_name, name))

# The typedefs, enumerations, structs and unions of the system headers that the library's code names, but those it
# declares itself, and those that the `declare` lines' prototypes and they themselves name, as kpp's C import reads the
# headers (printed_types; a declaration a line, those it names before it): the converter knows a type of such a name by
# them where the library's files declare none of it (glibc's `__rlimit_resource_t`, getrlimit's parameter, is `enum
# __rlimit_resource` with _GNU_SOURCE, whose integer C converts where kpp asks for a cast; X11's `GC` is a `struct _XGC
# *`, its CARD8 an unsigned char; PulseAudio's pa_sample_spec has a member `pa_sample_format_t format`).
type_texts = {}  # name -> its declarations in the headers kpp's C import reads
for spelled in sorted(sections, key=lambda s: s[1:-1]):
    printed(included(spelled), "import")
    for name, text in printed_type_lists.get((included(spelled), "import"), {}).items():
        type_texts.setdefault(name, set()).add(text)
type_declarations = {name: min(texts) for name, texts in type_texts.items()}


def top_level_split(text):
    # text's parts between its commas outside parentheses and brackets
    parts, depth, start = [], 0, 0
    for k, c in enumerate(text):
        depth += {"(": 1, ")": -1, "[": 1, "]": -1}.get(c, 0)
        if c == "," and depth == 0:
            parts.append(text[start:k])
            start = k + 1
    return parts + [text[start:]]


def typedef_names(code):
    # the names a file's code declares typedefs of: each declarator's after `typedef`, after a struct's or enumeration's
    # body where it has one (`typedef struct X {...} Y, *PY;`), in a function pointer's parentheses (`typedef void
    # (APIENTRYP PFNGLCULLFACEPROC)(GLenum mode);`)
    out = set()
    for m in re.finditer(r"\btypedef\b", code):
        depth, j = 0, m.end()
        while j < len(code) and not (code[j] == ";" and depth == 0):
            depth += {"{": 1, "(": 1, "}": -1, ")": -1}.get(code[j], 0)
            j += 1
        statement = code[m.end():j]
        for declarator in top_level_split(statement[statement.rfind("}") + 1:]):
            name = (re.search(r"\(\s*(?:[A-Za-z_][A-Za-z0-9_]*\s+)*\**\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)\s*\(", declarator) or
                    re.search(r"([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\]\s*)*$", declarator.strip()))
            if name:
                out.add(name.group(1))
    return out


# (not a name the library's files declare a typedef of, or define a tag of, which the converter reads from them:
# SDL_opengl.h has the PFNGL...PROC typedefs of the system's GL/glext.h)
library_typedefs = {n for code in codes for n in typedef_names(code)}
library_tags = {("enum " if kind == "enum" else "struct ") + tag for code in codes
                for kind, tag in re.findall(r"\b(enum|struct|union)\s+([A-Za-z_][A-Za-z0-9_]*)\s*\{", code)}


def tags_of(text):
    # the tags a text names, as type_declarations keys them: "enum TAG", "struct TAG" (a union's too)
    return {("enum " if kind == "enum" else "struct ") + tag
            for kind, tag in re.findall(r"\b(enum|struct|union)\s+([A-Za-z_][A-Za-z0-9_]*)", text)}


def names_of_type(text):
    # the names of type_declarations that a declaration names, an enumeration's, a struct's and a union's by its tag
    return sorted({n for n in identifier.findall(text) if n in type_declarations} | (tags_of(text) & type_declarations.keys()))


written_types, type_lines = set(), []


def write_type(name):
    # the declaration of name after those it names
    if name in written_types:
        return
    written_types.add(name)
    text = type_declarations[name]
    for other in names_of_type(text):
        write_type(other)
    if text not in type_lines:
        type_lines.append(text)


for name in sorted({n for n in named - library_typedefs if n in type_declarations} |
                   {t for code in codes for t in tags_of(code) - library_tags if t in type_declarations} |
                   {n for prototypes in declarations.values() for p in prototypes for n in names_of_type(p[0])}):
    write_type(name)

if importDifferences:
    for difference in importDifferences:
        print("system-macros.py: " + difference)
    sys.exit("system-macros.py: %d macros and declarations the converter writes out differ between the build and kpp's C import: no file written"
             % len(importDifferences))

out = args.out or os.path.join(config, "system-macros-" + args.platform + ("-arm64" if args.arm64 else "") + ".txt")
with open(out, "w", newline="\n") as f:
    f.write("// %s's system headers on %s, as its C build finds them: written by programs/factorio/system-macros.py\n"
            % (args.name, args.platform + (" arm64" if args.arm64 else "")))
    f.write("// (`python system-macros.py %s %s%s`, clang's -dM of each header alone with the library's flags), for the\n"
            % (args.name, args.platform, " --arm64" if args.arm64 else ""))
    f.write("// names the library's #if lines test, its #define lines use and its code calls, and its macros of type words,\n")
    f.write("// calls and members' paths that the code names. kpp's converter reads it (SystemHeaders).\n")
    led = [s[1:-1] for s in sorted(sections, key=lambda s: s[1:-1]) if lead(s)]
    if led:
        # (the headers whose sections are made after another, which kpp's C import reads first: lead)
        words = ("// (MinGW-w64's %s each after the <windows.h> or <winsock2.h> that kpp's C import reads it after, as the "
                 "build includes it: their sections the names they define otherwise)" % ", ".join(led)).split()
        line = ""
        for word in words:
            if line and len(line) + 1 + len(word) > 116:
                f.write(line + "\n")
                line = "//"
            line = (line + " " + word) if line else word
        f.write(line + "\n")
    for spelled in sorted(sections, key=lambda s: s[1:-1]):
        f.write("#include %s\n" % spelled)
        if dependencies[spelled]:
            f.write("depends %s\n" % " ".join(dependencies[spelled]))
        if optimization[spelled]:
            f.write("optimization %s\n" % " ".join(optimization[spelled]))
        if functions[spelled]:
            f.write("functions %s\n" % " ".join(functions[spelled]))
        for line in sections[spelled]:
            f.write(line + "\n")
        for name, texts in sorted(other_texts.get((spelled, ()), {}).items()):
            for text in sorted(texts):
                f.write("same %s %s\n" % (name, text))
        for context, otherwise, kept in variants.get(spelled, []):
            f.write("#include %s\n" % spelled)
            for n, v in context:
                f.write("with #define %s\n" % v if v is not None else "with #undef %s\n" % n)
            if otherwise:
                f.write("optimization %s\n" % " ".join(otherwise))
            if context_functions[(spelled, context)]:
                f.write("functions %s\n" % " ".join(context_functions[(spelled, context)]))
            for name in sorted(kept):
                f.write(kept[name] + "\n")
            for name, texts in sorted(other_texts.get((spelled, context), {}).items()):
                for text in sorted(texts):
                    f.write("same %s %s\n" % (name, text))
    for text in type_lines:
        f.write("declare %s;\n" % text)
    for name in sorted(declarations):
        if name in accepted:
            f.write("// %s: the build declares it `%s`, kpp's C import `%s` (import-differences-%s.txt: %s)\n" % (
                    name, spelled_as(differing[name][2]), spelled_as(differing[name][3]), platform_name, accepted[name]))
        f.write("declare %s;\n" % min(p for p, _ in declarations[name]))
    for spelled in sorted(missing, key=lambda s: s[1:-1]):
        f.write("missing %s\n" % spelled)
    for spelled in sorted(failing, key=lambda s: s[1:-1]):
        f.write("// %s does not compile alone here: %s\nfailing %s\n" % (spelled, failing[spelled], spelled))
print("system-macros.py: %s: %d headers found (%d macros, %d by optimization, %d headers depending on the library's, %d sections for "
      "the library's contexts, %d functions and %d types declared), %d not found, %d not compiling alone"
      % (out, len(sections), sum(len(s) for s in sections.values()), sum(len(o) for o in optimization.values()),
         sum(1 for d in dependencies.values() if d), sum(len(v) for v in variants.values()), len(declarations), len(type_lines),
         len(missing), len(failing)))
