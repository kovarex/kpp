"""The feature specification suite of kpp.

Every compiler/tests/spec/<area>/<name>.kpp is one small program showing one construct; it is
compiled with build/kpp.exe, run, and its output compared with <name>.expected. The header of a
snippet says what it is about:

    // spec: default arguments
    // factorio: 32235 uses in 4539 files        (from the construct survey, optional)
    // pending: no generic lambdas yet           (a known gap: the snippet is expected to fail)
    // pending on windows linux: why            (a known gap of those targets alone: windows, windows-gnu, linux, freebsd)
    // kpp: --release                           (kpp options this snippet is always built with: a
                                                  gap that only one configuration shows; {here} is the
                                                  snippet's directory)
    // error: static assertion failed            (the program must not compile, and the compiler's
                                                  output must say this; one line per expected error)
    // warning: long is C's type                 (the program compiles, runs and prints its .expected, and the
                                                  compiler's output says this; one line per expected warning)
    // no-warning: x.kpp:36                      (and the compiler's output does not say this, a warning or an
                                                  error, as a `warning:` or `error:` line alone cannot tell: it
                                                  looks for what it names and no more)
    // run: alpha "two words"                    (built and run in one step by `kpp --run snippet ARGS`)
    // test: --filter parse                      (the snippet's tests run by `kpp --test snippet -- ARGS`, from
                                                  the snippet's directory: the paths printed are its name)
    // exit: 3                                   (the program's exit code; 0 or 1 when not given; with error
                                                  lines, the compiler's, 1 when not given)
    // target: windows (why)                     (the snippet is about that target alone: skipped for others;
                                                  windows has windows-gnu too, windows-msvc is MSVC's ABI alone)
    // arch: x86_64 (why)                        (the snippet is about that processor alone, x86's SSE or cpuid:
                                                  skipped for the others' targets, linux-arm64's)
    // env: KPP_TEST_TAKEOVER=hasMark            (the snippet's build has this in its environment: a test hook of
                                                  the compiler's, one that forces a race of its threads)

Statuses: pass, FAIL (a regression), pending (a known gap, still failing), fixed (a pending
snippet that passes: remove its pending line).

docs/spec-status.md, the specification of what kpp can and cannot do yet, is the snippets' headers
as a table: a row for every snippet Windows' own run builds (one about another target alone has
none), pass, or pending with what its `// pending:` line says. Nothing is built for it:

    python compiler\\tests\\spec\\run_spec.py --doc          writes it
    python compiler\\tests\\spec\\run_spec.py --check-doc    says where it is not what the headers give (exit code 1)

--check-doc also says where an example of readme.md, docs/differences-from-cpp.md or docs/primer.md is not the suite's: every code
line of those pages' fenced kpp blocks is, as written, a line of a snippet of compiler/tests/spec/docs (or of its
.files), which holds the example with what it needs around it, so that an example the compiler no longer takes
fails the suite, and one edited on the page without its snippet fails this check (kovarex, 2026-11-26: "make check
that all the example ... is up to date").

A whole run on Windows writes it too, and the first part of Windows' debug run (--shard 1/N, CI's)
checks it and fails when it is stale: a change that adds a snippet, renames one or edits a header
commits the file with it. (Until 2026-11-25 only a whole run wrote it, with that run's time, its
counts and the compiler's first complaint of each gap; once the suite ran in CI's parts alone nobody
wrote it, and it listed 2,513 of that run's 2,530 snippets, one of them as a gap closed since.) It
has no counts: a line of them would change with every snippet, and two changes that each add one
would never merge without a conflict. --doc prints them.

A <name>.c next to a snippet is a C library of its own: compiled with clang and linked into the
snippet's executable (`--lib`), for what only a real C object shows (the variables it defines).
A <name>.files directory next to a snippet holds more kpp files of its program, compiled with it,
for what only several files show (a name private to its file); they are no snippets themselves.
A <name>.library.NAME directory is a library of the snippet's program, scoped by NAME (`--library-root
NAME DIR`, design.md 16), and a <name>.unscoped.NAME directory an unscoped one (`--unscoped-library-root`).
A <name>.std directory is a standard library of the snippet's own, which it names (`// kpp: --std {here}/<name>.std`), for
what only the library's own files show (two of them declaring one name).
A <name>.project directory is a project (a build.kpp and its sources), copied into the snippet's build
directory: a `// run:` snippet then runs from that copy, for what a command does inside a project.

    python compiler\\tests\\spec\\run_spec.py [--filter TEXT] [--jobs N] [--no-doc] [--release] [--debug-info] [--shard I/N]
    python compiler\\tests\\spec\\run_spec.py --doc | --check-doc

Each snippet is built in a directory of its own, build\\spec\\<area>.<name>\\ (a name of more than 40 characters
cut to 32 and a hash, as Windows' tools open no path of 260 characters or more: work_name), its program
program.exe, deleted as soon as the snippet passes: what a run leaves is the failing and pending
snippets' builds (and the FreeBSD bundle). A snippet is built with --modules 4 unless its `kpp:` line
says --modules: cross-module code and a release build's ThinLTO are still exercised, in about 12 files of objects and IR where kpp's default
(4 modules per thread) made about 385. Every build of a whole run kept in the worktree, 380 to 600 files a
snippet, came to 2.6 million files in one worktree, and the kernel kept a record of each in its pool
(2026-11-03).

A snippet of steps (`//--- step: TITLE` lines) is a compile server's builds after each edit: each step's
text is the whole of the snippet's program at that point, written over one file and built through one
server (`kpp --server --verify-incremental`, so each step's build is also compared with a build from
scratch, and any difference fails it, as does a server that ends without finishing a build, which the
client then builds in its own process), the server stopped at the end. In a step, `// expect: TEXT`
lines are what its program prints (none: nothing), `// error: TEXT` lines what its build must say
instead (it must fail), `// log: TEXT` lines what lines of the server's log for its build must contain
(what the build did, where the program cannot tell: its objects taken from an earlier build's; one of
several texts with ` | ` between them will do), `// log in debug builds: TEXT` lines the same but with
--release. The header above the first step applies to all (`kpp:`, `pending:`). Windows' and Linux's
own runs build it, no other target's. A step's `//--- file: NAME` lines start further files of its program, written into
a directory beside it (given as a source); each step has all of them, and its expectations come before
its first file, written into the program's file as empty lines (a step that edits only another file
leaves that one unchanged). `// stamps: kept` in a step: each of those files it writes takes back the
write time it had (the step before wrote it, and the step keeps its size), so its stamp is the one the
last build listed, as a write in the same tick of the file system's clock as the last one leaves it; the
step before writes them ahead of the clock, so that its build finds them written just before it listed
them, however late its compile server started. `// stamps: old` in a step: each of those files it writes
gets a write time an hour ago (a later step's a later one), so that the next build takes the text of one
left alone from the kept program, as it does an untouched source's: a server reads a file again that was
written in the 3 seconds before its last listing, which without it is every one of them.
`// steps: incremental` in the header: every step after the first must be built from the program the
server kept, front end and codegen alike; a line of the server's log saying otherwise ("not
incremental: ...", "codegen in full: ...", "rebuildLLVM declined ...") fails the step, however right its
program (a silent build from scratch is right and slow). `// steps: incremental in debug builds`: not with
--release, where each module holds the shared functions it reaches and codegen runs in full after some edits.
With `// kpp: --check` each step is an editor's check (kpp --lsp's): a step without `// error:` lines must
find no error, and no program runs.

On a Linux host each process of a run, its compilers and compile servers too, is stopped once it holds 8 GB of
memory, and its snippet fails: a compiler that follows something without an end (a class that is its own base)
is that snippet's failure, not the machine's.

--out DIR and --snippets DIR replace build\\spec and compiler\\tests\\spec (tests\\specfiles.ps1 runs the
runner itself on a snippet that passes and one that fails).

--shard I/N runs the I-th of N parts (1 <= I <= N): every N-th snippet of the sorted list, starting at
the I-th, so each part gets a share of every area. CI runs the parts as parallel jobs (docs/build.md,
"Continuous integration"); a part writes no spec-status.md (the first part of Windows' debug run
checks it), and its summary line names it. A part of the FreeBSD run holds freebsd-known-failures.txt's
lines of its own snippets against them, and its first part also fails on a line that names no snippet.

--release and --debug-info build every snippet with that kpp option too (the release and the
debug-info configurations), into build\\spec-release or build\\spec-debug-info,
and write no spec-status.md, which is the debug build's. On a Linux host --debug-info also has
llvm-dwarfdump --verify read each snippet's objects and program (KPP_DWARFDUMP, else the one beside
clang's, else llvm-dwarfdump-19 or llvm-dwarfdump; none stops the run): DWARF it does not read fails
the snippet (TPDE's DWARF, and the object kpp makes of a module's TPDE and LLVM halves). A snippet
that prints its own configuration has the release build's output in <name>.release.expected, and a target's release output in
<name>.TARGET.release.expected (<name>.linux.release.expected), which wins over both.

--target linux builds every snippet for Linux x86-64 (docs/design.md, "Targets and hosts") against a
glibc sysroot (KPP_SYSROOT_LINUX, else build\\sysroots\\linux-x86_64, which tests\\targets.ps1 makes from
WSL) and runs it under WSL, into build\\spec-linux, writing no spec-status.md. Skipped: the `run:` and
`test:` snippets (kpp runs those itself, on this machine) and those with another `target:`. Output
that differs on Linux goes in <name>.linux.expected.

--target linux-arm64 builds every snippet for Linux on AArch64 against Debian 11's arm64 glibc
(KPP_SYSROOT_LINUX_ARM64, else build\\sysroots\\linux-arm64, which tools\\sysroot\\linux.ps1 -Arch arm64
makes) and runs it under WSL through qemu's user mode (KPP_QEMU_AARCH64: the qemu-aarch64 there, a WSL
path; default qemu-aarch64-static), into build\\spec-linux-arm64. Skipped as for Linux; output that
differs goes in <name>.linux-arm64.expected, else <name>.linux.expected. On a Linux host on AArch64
(CI's linux_arm64 job) the snippets are built and run natively as linux-arm64, `// run:` and
`// test:` ones too.

--target windows-gnu builds every snippet for Windows in the GNU dialect (design.md 17: MinGW-w64's
headers and import libraries, the bundled toolchain's) with the llvm-mingw clang KPP_CLANG names, into
build\\spec-windows-gnu, and runs it here, `run:` and `test:` snippets too; a `target: windows` snippet
is one of its. Output that differs goes in <name>.windows-gnu.expected.

--target freebsd builds and links every snippet for FreeBSD x86-64 (design.md, "Targets and hosts",
stage 6) against FreeBSD 14.3's base system (KPP_SYSROOT_FREEBSD, else build\\sysroots\\freebsd-x86_64,
which tools\\sysroot\\freebsd.ps1 makes), into build\\spec-freebsd, writing no spec-status.md. Nothing
runs FreeBSD here: a snippet that links is "built", and build\\spec-freebsd is a bundle that runs on
FreeBSD (run.sh there compares each program's output with its expected output, which is
<name>.freebsd.expected, else <name>.linux.expected (LP64, a C library that is not the UCRT), else
<name>.expected, and its exit code with its `// exit:` line's). Skipped as for Linux.

--target macos and --target macos-x64 build every snippet for macOS arm64 and x86-64 (design.md,
"Targets and hosts", stage 8) against a macOS SDK (KPP_SDK_MACOS, else the stand-in SDK beside
kpp/macos_sdk_checked_before_the_build.kpp: its SDKSettings.json, a stdio.h for kpp's check, and a
libSystem.tbd listing the functions the spec's macOS programs link; a snippet importing C headers is
skipped with it), into build\\spec-macos or build\\spec-macos-x64, writing no spec-status.md. With the
stand-in a snippet's link is deferred (--defer-link: its modules compiled to Mach-O objects, the link
command written and not run), unless the snippet names an SDK of its own (`--sysroot` in its `kpp:`
line), whose link runs; with KPP_SDK_MACOS every link runs. A snippet is "built" when its objects and
link command are written, or its link wrote a Mach-O executable; macos-known-failures.txt lists those
that do not build yet, as freebsd-known-failures.txt does (`build area/name  why`), for both targets.
Nothing runs (macOS programs run on CI's macOS runners, design.md Q5). Skipped as for FreeBSD.
"""
import argparse, glob, hashlib, os, platform, re, shlex, shutil, signal, subprocess, sys, concurrent.futures, threading, time

# Streaming's barrier check in codegen (KPP_CHECK_BARRIER, docs/compile-speed.md, "Codegen"), on for every
# snippet built here, spec.cmd's or not, until program pieces rely on it. With it codegen also checks
# that a build from scratch has no function made on demand that its texts do not reach, which a compile
# server's drop of the unreached ones relies on (docs/compile-speed.md, "Codegen's kept session"): it stays on for that.
os.environ.setdefault("KPP_CHECK_BARRIER", "1")
# A compile server's check of the pieces it keeps (KPP_CHECK_PIECES, docs/compile-speed.md, "Codegen's kept session"): each
# kept piece is assembled too, and one whose text changed is said on stderr, which a step's build from scratch does not say.
os.environ.setdefault("KPP_CHECK_PIECES", "1")

HERE = os.path.dirname(os.path.abspath(__file__))
COMPILER = os.path.dirname(os.path.dirname(HERE))
# The snippets share the objects of the modules they have alike (most of the standard library's):
# kpp's shared object cache (main.cpp, objectcache), one directory for every run of this kpp's
# worktree, its debug, release and target runs at once included.
os.environ.setdefault("KPP_OBJECT_CACHE", os.path.join(COMPILER, "build", "object-cache"))
ROOT = os.path.dirname(COMPILER)
# A Linux host runs its own build of kpp, and its snippets natively (NATIVE, main): no WSL, no sysroot.
HOST_WINDOWS = sys.platform == "win32"
NATIVE = False
KPP = os.path.join(COMPILER, "build", "kpp.exe" if HOST_WINDOWS else "kpp")
# SDL3's headers, for the interop snippets that import them: KPP_SDL_INCLUDE (CI sets it to upstream SDL 3.4.18's
# include directory, .github/workflows/ci.yml), else the game's, else the same upstream ones that
# tools\sysroot\sdl.ps1 unpacks (the gate runs it). With none of them those snippets fail to find the header.
SDL_INCLUDE = os.environ.get("KPP_SDL_INCLUDE") or next(
    (d for d in (r"C:\Factorio\libraries\SDL3\include", os.path.join(COMPILER, "build", "sysroots", "sdl3", "include")) if os.path.isdir(d)), "")
EXTRA = ["--cinclude", SDL_INCLUDE] if os.path.isdir(SDL_INCLUDE) else []
# Headers written for the interop snippets themselves (C constructs the system headers lack).
EXTRA += ["--cinclude", os.path.join(HERE, "interop")]
def extra_for(info):
    return EXTRA
OUT = os.path.join(COMPILER, "build", "spec")
SNIPPETS = HERE
DOC = os.path.join(ROOT, "docs", "spec-status.md")
# The clang kpp itself uses (main.cpp's clangPath), for the snippets' own C sources.
# KPP_CLANG, else on Windows an installed Visual Studio's (any edition, asked of vswhere; VS 2022's first).
def find_clang():
    if os.environ.get("KPP_CLANG"):
        return os.environ["KPP_CLANG"]
    if not HOST_WINDOWS:
        return "clang"
    vswhere = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
                           "Microsoft Visual Studio", "Installer", "vswhere.exe")
    try:
        out = subprocess.run([vswhere, "-all", "-products", "*", "-find", r"VC\Tools\Llvm\x64\bin\clang.exe"],
                             capture_output=True, text=True).stdout.split("\n")
    except OSError:
        out = []
    found = sorted((line.strip() for line in out if line.strip()), key=lambda p: "\\2022\\" not in p)
    if not found:
        sys.exit("spec: no clang (Visual Studio 2022's \"C++ Clang tools\" component, or KPP_CLANG)")
    return found[0]

# Asked once, by the first snippet with a C source: --doc builds nothing and needs no clang.
CLANG_FOUND = []
CLANG_LOCK = threading.Lock()
def clang():
    with CLANG_LOCK:
        if not CLANG_FOUND:
            CLANG_FOUND.append(find_clang())
        return CLANG_FOUND[0]
# llvm-dwarfdump, for a Linux --debug-info run's check of each build's DWARF (main, dwarf_error).
DWARFDUMP = None
def find_dwarfdump():
    if os.environ.get("KPP_DWARFDUMP"):
        return os.environ["KPP_DWARFDUMP"]
    beside = os.path.join(os.path.dirname(os.path.realpath(shutil.which(clang()) or clang())), "llvm-dwarfdump")
    if os.path.exists(beside):
        return beside
    return shutil.which("llvm-dwarfdump-19") or shutil.which("llvm-dwarfdump")

def dwarf_error(exe):
    """The first error llvm-dwarfdump --verify finds in a build's objects (EXE.N.o) and its program, or None. (An object
    of a --release build is LLVM's bitcode, for the link's ThinLTO: no DWARF yet, and not read.)"""
    for path in sorted(glob.glob(glob.escape(exe) + ".*.o")) + [exe]:
        with open(path, "rb") as f:
            if f.read(4) != b"\x7fELF":
                continue
        r = subprocess.run([DWARFDUMP, "--verify", path], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=120)
        if r.returncode != 0:
            lines = (r.stdout + r.stderr).splitlines()
            first = next((l.strip() for l in lines if l.strip().startswith("error:")), f"exit code {r.returncode}")
            return f"{os.path.basename(path)}: {first}"
    return None

# --target: the target the snippets are built for (None: this machine's, Windows), the clang flags
# for their C sources, and how a program runs (under WSL for linux).
TARGET = None
C_TARGET_FLAGS = []
SYSROOT_LINUX = os.environ.get("KPP_SYSROOT_LINUX", os.path.join(COMPILER, "build", "sysroots", "linux-x86_64"))
SYSROOT_LINUX_ARM64 = os.environ.get("KPP_SYSROOT_LINUX_ARM64", os.path.join(COMPILER, "build", "sysroots", "linux-arm64"))
QEMU_AARCH64 = os.environ.get("KPP_QEMU_AARCH64", "qemu-aarch64-static")
SYSROOT_FREEBSD = os.environ.get("KPP_SYSROOT_FREEBSD", os.path.join(COMPILER, "build", "sysroots", "freebsd-x86_64"))
# FreeBSD's known failures (freebsd-known-failures.txt): `build area/name  why` for a snippet that does
# not build for FreeBSD yet, `run area/name  why` for one that builds and does not run right. A known
# failure is reported as known, not as a failure; a known one that works fails the run (its line must
# go), and so does a line naming no snippet. The pending snippets are known failures of their own.
KNOWN_FREEBSD = os.path.join(HERE, "freebsd-known-failures.txt")
# macOS (--target macos, macos-x64): the SDK, and the snippets known not to build for it yet (the
# stand-in SDK has no C headers but stdio.h's stand-in: a snippet that imports one is known).
SDK_MACOS = os.environ.get("KPP_SDK_MACOS", os.path.join(HERE, "kpp", "macos_sdk_checked_before_the_build.sdk"))
KNOWN_MACOS = os.path.join(HERE, "macos-known-failures.txt")
# A Mac's own run (run_spec.py on a Mac: the snippets built and run there): macos-host-known-failures.txt,
# `fails area/name  why` for a snippet that does not pass there yet.
KNOWN_MACOS_HOST = os.path.join(HERE, "macos-host-known-failures.txt")
# --via-cpp (kpp's C++ back end): via-cpp-known-failures.txt, `fails area/name  why`, read the same way.
KNOWN_VIA_CPP = os.path.join(HERE, "via-cpp-known-failures.txt")
# A Windows debug build with KPP_BACKEND=tpde (TPDE's functions beside LLVM's, docs/compile-speed.md, "The back end"):
# tpde-windows-known-failures.txt, read the same way (CI's spec job tpde; windows-gnu's under Wine elsewhere).
KNOWN_TPDE_WINDOWS = os.path.join(HERE, "tpde-windows-known-failures.txt")
MACOS_TARGETS = ("macos", "macos-x64")
# Without KPP_SDK_MACOS a snippet that imports C headers, or has a C source, is skipped: the stand-in
# has none.
MACOS_STAND_IN = "KPP_SDK_MACOS" not in os.environ
# A 64-bit Mach-O file's first four bytes (MH_MAGIC_64, little-endian).
MACHO_MAGIC = b"\xcf\xfa\xed\xfe"
# run.sh, written into the FreeBSD bundle: on FreeBSD, `sh run.sh` runs every built snippet (60 s and
# 4 GB of address space each), compares its output, normalised as normalise() does, with its .expected, and ends with one
# summary line; its exit code says the same. A program's exit code is its `// exit:` line's (run.sh's wantexit, which
# the run writes in once the snippets are built), else 0 or 1, as here. known.txt beside it lists the programs expected
# to fail (the run lines and the pending snippets).
FREEBSD_RUN_SH = r'''#!/bin/sh
# The spec snippets built for FreeBSD by compiler\tests\spec\run_spec.py --target freebsd: each runs
# and its output is compared with its .expected (normalised: no trailing spaces, no blank lines at
# either end). A program known.txt names is expected to fail: its failure is "known", and its passing
# fails the run (freebsd-known-failures.txt's line, or the snippet's pending line, must go). The last
# line sums it up: `spec freebsd: ALL PASSED (N pass, K known)` or `spec freebsd: N FAILED (...)`.
cd "$(dirname "$0")" || exit 2
# (copied from Windows, as a CI artifact for one, the programs have lost their executable bit)
chmod +x ./*.elf
normalise() { awk '{ sub(/[ \t\r\v\f]+$/, ""); line[NR] = $0 } END { s = 1; while (s <= NR && line[s] == "") s++; e = NR; while (e >= s && line[e] == "") e--; for (i = s; i <= e; i++) print line[i] }'; }
pass=0; failed=0; known=0
isknown() { grep -qx "$1" known.txt 2>/dev/null; }
# The exit code a program's snippet gives in its `// exit:` line (nothing: 0 or 1). Until 2026-12-03 any code above 1
# failed, so kpp/private_after_attributes and kpp/extern_c_after_attributes, which exit with 3, failed here alone.
wantexit() {
  case "$1" in
@EXITS@    *) ;;
  esac
}
# A test build's arguments: its tests in its own process, so that what they print comes in their order.
ownarguments() {
  case "$1" in
@TESTS@    *) ;;
  esac
}
for exe in *.elf; do
  name=${exe%.elf}
  # (4 GB of address space each: a snippet that allocates until it fails, new_failure_throws_bad_alloc,
  # took the whole VM's memory and the VM with it in CI, run 41638108414)
  ( ulimit -v 4194304; exec timeout 60 "./$exe" $(ownarguments "$name") ) > "$name.out" 2> "$name.err"
  code=$?
  normalise < "$name.out" > "$name.got"
  want=$(wantexit "$name")
  why=""
  if [ -n "$want" ] && [ $code -ne "$want" ]; then
    why="exit code $code, expected $want: $(head -n 1 "$name.err")"
  elif [ -z "$want" ] && [ $code -gt 1 ]; then
    why="exit code $code: $(head -n 1 "$name.err")"
  elif ! cmp -s "$name.got" "$name.expected"; then
    why="output differs: $(diff "$name.expected" "$name.got" | sed -n 2p)"
  fi
  if [ -z "$why" ] && isknown "$name"; then
    echo "FIXED   $name  -- passes: remove its line from freebsd-known-failures.txt (or its pending line)"; failed=$((failed + 1))
  elif [ -z "$why" ]; then
    echo "ok      $name"; pass=$((pass + 1))
  elif isknown "$name"; then
    echo "known   $name  -- $why"; known=$((known + 1))
  else
    echo "FAIL    $name  -- $why"; failed=$((failed + 1))
  fi
done
if [ $failed -gt 0 ]; then echo "spec freebsd: $failed FAILED ($pass pass, $known known)"; exit 1; fi
echo "spec freebsd: ALL PASSED ($pass pass, $known known)"
'''


def program_env(exe):
    # A snippet's program runs with TEMP and TMP in its own build directory (deleted when it passes,
    # kept when it fails): a fixed name in the shared %TEMP% (library/in_file_stream_ignore's
    # kpp_in_file_stream_ignore.txt) collided when two threads' spec runs met there (C, 2026-11-05).
    temp = os.path.join(os.path.dirname(os.path.abspath(exe)), "tmp")
    os.makedirs(temp, exist_ok=True)
    env = dict(os.environ)
    env["TEMP"] = env["TMP"] = temp
    return env

def build_env(info):
    """The environment of a snippet's build: this process's, with what its `// env:` lines add (None: this process's)."""
    return {**os.environ, **info["env"]} if info["env"] else None

def wsl_path(path):
    drive, rest = os.path.splitdrive(os.path.abspath(path))
    return "/mnt/" + drive[0].lower() + rest.replace("\\", "/")

def own_arguments(info):
    """What a snippet's program is run with when no `// test:` line says: a test build (`// kpp: --tests`) runs its
    tests in its own process, so that what they print comes in the tests' order (worker processes print at once)."""
    return ["--jobs", "0"] if "--tests" in shlex.split(info["kpp"]) else []

def run_program(exe, arguments=()):
    if TARGET == "linux" and not NATIVE:
        return ["wsl.exe", "-e", wsl_path(exe), *arguments]
    if TARGET == "linux-arm64" and not NATIVE:
        # (qemu's user mode, the sysroot's dynamic loader and libraries: -L)
        return ["wsl.exe", "-e", QEMU_AARCH64, "-L", wsl_path(SYSROOT_LINUX_ARM64), wsl_path(exe), *arguments]
    return [exe, *arguments]

AREA_TITLES = {
  "language": "Language: statements, expressions, declarations",
  "classes": "Classes and objects",
  "templates": "Templates",
  "library": "Standard library (what std:: converts to)",
  "kpp": "kpp's own features (design.md sections 7 and 8)",
  "interop": "C interop",
  "docs": "The examples of readme.md, docs/differences-from-cpp.md and docs/primer.md, as the pages write them",
}


def header(path):
    info = {"spec": os.path.splitext(os.path.basename(path))[0], "factorio": "", "pending": None, "errors": [], "warnings": [], "no-warnings": [], "run": None, "test": None,
            "exit": None, "kpp": "", "target": None, "arch": None, "this": "", "steps": "", "env": {}}
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("//--- step"):
                break # (a snippet of steps: each step's own expect and error lines are its own)
            m = re.match(r"//\s*(spec|factorio|pending(?: on [\w -]+?)?|error|warning|no-warning|run|test|exit|kpp|target|arch|this|steps|env):\s*(.*)", line.strip())
            if not m:
                if line.strip() and not line.startswith("//"):
                    break
                continue
            if m.group(1).startswith("pending on "):
                # (`// pending on windows: why`: a gap of those targets alone; windows-gnu is Windows,
                # and `windows-gnu` alone names a gap of that dialect)
                here = "windows" if TARGET in (None, "windows-gnu") else TARGET
                named = m.group(1)[len("pending on "):].split()
                if here in named or (TARGET == "windows-gnu" and TARGET in named):
                    info["pending"] = m.group(2).strip()
            elif m.group(1) in ("error", "warning", "no-warning"):
                info[m.group(1) + "s"].append(m.group(2).strip())
            elif m.group(1) == "env":
                name, _, value = m.group(2).strip().partition("=")
                info["env"][name.strip()] = value.strip()
            else:
                info[m.group(1)] = m.group(2).strip()
    return info


def normalise(text):
    # (a test's time in --report varies: that it is a number is what a snippet can say)
    text = re.sub(r'"seconds":-?[0-9][0-9.eE+-]*', '"seconds":0', text)
    return "\n".join(l.rstrip() for l in text.replace("\r\n", "\n").split("\n")).strip("\n")


def where_stopped(r):
    """Where a program that ended as it should not stopped, for its FAIL note: the last line it printed and
    what it said on stderr (an uncaught exception's `unhandled exception of type T: what()`), which its exit
    code alone does not tell: Windows' 0xC0000409 is any abort (library/filesystem_times_links_and_recursion
    in CI on 2026-12-01, where the run kept nothing else)."""
    out = [l.strip() for l in r.stdout.replace("\r\n", "\n").split("\n") if l.strip()]
    err = [l.strip() for l in r.stderr.replace("\r\n", "\n").split("\n") if l.strip()]
    said = next((l for l in err if l.startswith("unhandled exception")), err[-1] if err else "")
    return (f", after `{out[-1][:160]}`" if out else ", before any output") + (f": {said[:300]}" if said else "")


def first_complaint(text):
    for line in text.replace("\r\n", "\n").split("\n"):
        s = line.strip()
        if s and not s.startswith(("files:", "bytes:", "lines:", "tokens:", "symbols:", "errors:", "threads:", "read:", "lex:", "parse:", "index:", "resolve:", "check:", "instantiate:", "codegen:", "clang:", "imports:")):
            return s
    return text.strip().split("\n")[0] if text.strip() else ""


def remove_tree(directory):
    """Deletes a snippet's build directory; a program that just exited may hold its file for a moment."""
    for attempt in range(5):
        shutil.rmtree(directory, ignore_errors=True)
        if not os.path.exists(directory):
            return
        time.sleep(0.2)


def work_name(area, name):
    """A snippet's build directory's name: <area>.<name>, a name of more than 40 characters cut to 32 and
    its SHA-256's first 8 hex digits. Windows' tools open no path of 260 characters or more (MAX_PATH),
    kpp and link.exe whatever LongPathsEnabled says, Python without it: a worktree under
    C:\\kpp\\.claude\\worktrees made build\\spec-debug-info\\<area>.<name>\\<area>.<name>.exe.link.rsp
    260 characters for an 80-character name (thread K, 2026-11-08)."""
    if len(name) <= 40:
        return f"{area}.{name}"
    return f"{area}.{name[:32]}-{hashlib.sha256(name.encode('utf-8')).hexdigest()[:8]}"


# On a Linux host each process of a run may hold this many bytes of memory (watch_memory): a compiler that follows
# something without an end takes all there is within a minute, and the kernel then ends other programs for it. (No limit of
# the process's own: kpp reserves a gigabyte of addresses for each thread's stack, which `ulimit -v` counts.)
MEMORY_LIMIT = 8 << 30
STOPPED = [] # the commands of the processes that held more
def watch_memory(ended):
    """Until `ended` is set: stops each process of this run, a compile server too, that holds more than MEMORY_LIMIT."""
    page = os.sysconf("SC_PAGE_SIZE")
    mark = f"KPP_SPEC_RUN={os.environ['KPP_SPEC_RUN']}".encode()
    while not ended.wait(0.5):
        for pid in filter(str.isdigit, os.listdir("/proc")):
            try:
                with open(f"/proc/{pid}/statm") as f:
                    held = int(f.read().split()[1]) * page
                if held <= MEMORY_LIMIT:
                    continue
                with open(f"/proc/{pid}/environ", "rb") as f:
                    if mark not in f.read().split(b"\0"):
                        continue
                with open(f"/proc/{pid}/cmdline", "rb") as f:
                    command = f.read().replace(b"\0", b" ").decode("utf-8", "replace").strip()
                os.kill(int(pid), signal.SIGKILL)
            except OSError:
                continue # (it has ended, or is another user's)
            STOPPED.append(command)
            print(f"stopped, holding {held / 2**30:.1f} GB of memory: {command}", flush=True)


def run_one(path):
    """Builds and runs a snippet in its own directory, which goes once the snippet passes (or, for
    FreeBSD, once its program and expected output are in the bundle)."""
    area = os.path.basename(os.path.dirname(path))
    name = os.path.splitext(os.path.basename(path))[0]
    work = os.path.join(OUT, work_name(area, name))
    remove_tree(work)
    result = build_and_run(path, area, name, work)
    if any(os.path.join(work, "") in command for command in STOPPED):
        result["status"] = "FAIL"; result["note"] = f"stopped, holding more than {MEMORY_LIMIT >> 30} GB of memory"
    if result["status"] in ("pass", "built", "skip"):
        remove_tree(work)
    return result


def build_and_run(path, area, name, work):
    info = header(path)
    # (`{here}` in a `kpp:` line is the snippet's directory: a path beside it, as a fake SDK)
    info["kpp"] = info["kpp"].replace("{here}", os.path.dirname(os.path.abspath(path)).replace("\\", "/"))
    # (the directory's name says whose; kpp writes files beside it with up to 21 more characters)
    exe = os.path.join(work, "program.exe")
    # (a snippet's own --modules wins: the ones about splitting a program ask for 64 or 128)
    modules = [] if "--modules" in shlex.split(info["kpp"]) else ["--modules", "4"]
    expected_path = os.path.splitext(path)[0] + ".expected"
    # A snippet that prints its own configuration has the release build's output next to the debug one's.
    if "--release" in EXTRA and os.path.exists(os.path.splitext(path)[0] + ".release.expected"):
        expected_path = os.path.splitext(path)[0] + ".release.expected"
    variants = [TARGET, "linux"] if TARGET in ("freebsd", "linux-arm64") else [TARGET, "macos", "linux"] if TARGET in MACOS_TARGETS and NATIVE else [TARGET] if TARGET else []
    # (the first of the variants that has a file: FreeBSD's own over Linux's, which it falls back on)
    for variant in variants:
        if os.path.exists(os.path.splitext(path)[0] + f".{variant}.expected"):
            expected_path = os.path.splitext(path)[0] + f".{variant}.expected"
            break
    # (a target's release output, <name>.linux.release.expected, over both: CI's Linux release run took
    # .linux.expected, the debug build's text, for the snippets that print their configuration)
    if "--release" in EXTRA:
        for variant in variants:
            if os.path.exists(os.path.splitext(path)[0] + f".{variant}.release.expected"):
                expected_path = os.path.splitext(path)[0] + f".{variant}.release.expected"
                break
    result = {"area": area, "name": name, "info": info, "note": ""}
    target = info["target"].split()[0] if info["target"] else None # (`// target: windows (why)`)
    # (windows-gnu is Windows: a snippet about Windows is about it too, and its programs run here)
    on_target = (target or TARGET) == TARGET or (TARGET == "windows-gnu" and target == "windows")
    if TARGET and (not on_target or (TARGET != "windows-gnu" and not NATIVE and (info["run"] is not None or info["test"] is not None))):
        result["status"] = "skip"; return result
    if not TARGET and target not in (None, "windows", "windows-msvc"):
        result["status"] = "skip"; return result
    if info["arch"] and info["arch"].split()[0] != ("arm64" if TARGET in ("linux-arm64", "macos") else "x86_64"):
        result["status"] = "skip"; return result
    if TARGET in MACOS_TARGETS and MACOS_STAND_IN and not NATIVE and imports_c(path):
        result["status"] = "skip"; return result # (the stand-in SDK has no C headers)
    os.makedirs(work, exist_ok=True)
    libs = []
    c_source = os.path.splitext(path)[0] + ".c"
    if os.path.exists(c_source):
        obj = os.path.join(work, "program.c.obj")
        cc = subprocess.run([clang(), *C_TARGET_FLAGS, "-c", "-O1", "-o", obj, c_source], capture_output=True, text=True, encoding="utf-8", errors="replace")
        if cc.returncode != 0:
            result["status"] = "FAIL"; result["note"] = f"its C source did not compile: {first_complaint(cc.stderr)}"; return finish(result)
        libs = ["--lib", obj]
    if info["run"] is not None or info["test"] is not None:
        return finish(run_command(path, info, modules + libs, expected_path, result, work))
    if is_steps(path):
        if TARGET and not (TARGET == "linux" and NATIVE):
            result["status"] = "skip"; return result
        return finish(run_steps(path, info, work, modules + libs, result))
    companions = os.path.splitext(path)[0] + ".files"
    sources = [path, companions] if os.path.isdir(companions) else [path]
    sources += library_roots(path)
    # (macOS with the stand-in SDK: the link deferred, unless the snippet names its own SDK)
    defer = ["--defer-link"] if TARGET in MACOS_TARGETS and MACOS_STAND_IN and not NATIVE and "--sysroot" not in info["kpp"] else []
    try:
        c = subprocess.run([KPP, "--quiet", *extra_for(info), *shlex.split(info["kpp"]), *modules, *libs, *defer, "--exe", exe, *sources], env=build_env(info), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300)
    except subprocess.TimeoutExpired:
        result["status"] = "FAIL"; result["note"] = "compiler timed out"; return finish(result)
    if info["errors"]:
        # A snippet that must not compile: every expected error is in the compiler's output.
        output = c.stdout + c.stderr
        missing = [e for e in info["errors"] if e not in output]
        # (an error of the command line or the target's tools before any source is read is exit code 2:
        # `// exit: 2`)
        want = int(info["exit"]) if info["exit"] is not None else 1
        if c.returncode == 0:
            result["status"] = "FAIL"; result["note"] = f"compiled, but the error `{info['errors'][0]}` was expected"
        elif c.returncode != want and c.returncode in (1, 2):
            result["status"] = "FAIL"; result["note"] = f"the compiler exited with {c.returncode}, not {want}"
        elif c.returncode != want:
            result["status"] = "FAIL"; result["note"] = f"the compiler crashed (exit 0x{c.returncode & 0xFFFFFFFF:X})"
        elif missing:
            result["status"] = "FAIL"; result["note"] = f"no error `{missing[0]}`; the first complaint: " + (first_complaint(output) or "none")
        elif unwanted := [w for w in info["no-warnings"] if w in output]:
            result["status"] = "FAIL"; result["note"] = f"said what it should not: `{unwanted[0]}`"
        else:
            result["status"] = "pass"
        return finish(result)
    deferred = bool(defer) and os.path.exists(exe + ".link.command")
    if c.returncode != 0 or not (os.path.exists(exe) or deferred):
        result["status"] = "FAIL"
        # (exit 2: kpp refused its command line, as an --exe path too long for Windows' tools; it says why)
        if c.returncode not in (0, 1, 2):
            result["note"] = f"the compiler crashed (exit 0x{c.returncode & 0xFFFFFFFF:X})"
        else:
            result["note"] = first_complaint(c.stdout + c.stderr) or "compilation failed"
        return finish(result)
    # A build that reported an error is no pass, whatever its exit code says.
    reported = next((l.strip() for l in (c.stdout + c.stderr).splitlines() if ": error:" in l), None)
    if reported:
        result["status"] = "FAIL"; result["note"] = "the build exited 0 but reported " + reported[reported.find(": error:") + 2:]
        return finish(result)
    missing = [w for w in info["warnings"] if w not in c.stdout + c.stderr]
    if missing:
        result["status"] = "FAIL"; result["note"] = f"no warning `{missing[0]}`"
        return finish(result)
    unwanted = [w for w in info["no-warnings"] if w in c.stdout + c.stderr]
    if unwanted:
        result["status"] = "FAIL"; result["note"] = f"a warning that should not be: `{unwanted[0]}`"
        return finish(result)
    if DWARFDUMP:
        error = dwarf_error(exe)
        if error:
            result["status"] = "FAIL"; result["note"] = f"llvm-dwarfdump --verify: {error}"
            return finish(result)
    if TARGET in MACOS_TARGETS and not NATIVE:
        # Built: its objects and link command (deferred), or a Mach-O executable.
        if not deferred:
            with open(exe, "rb") as f:
                magic = f.read(4)
            if magic != MACHO_MAGIC:
                result["status"] = "FAIL"; result["note"] = f"the link wrote no 64-bit Mach-O executable (its first bytes {magic.hex()})"
                return finish(result)
            # --sanitize address: AddressSanitizer's runtime, a dylib the executable names by @rpath, beside it,
            # where the executable looks (an @executable_path rpath).
            if re.search(r"--sanitize[ =]\S*address", info["kpp"] + " " + " ".join(EXTRA)):
                runtime = "libclang_rt.asan_osx_dynamic.dylib"
                with open(exe, "rb") as f:
                    image = f.read()
                if not os.path.exists(os.path.join(os.path.dirname(exe), runtime)):
                    result["status"] = "FAIL"; result["note"] = f"no {runtime} beside the executable"
                    return finish(result)
                if b"@rpath/" + runtime.encode() not in image or b"@executable_path" not in image:
                    result["status"] = "FAIL"; result["note"] = f"the executable does not load {runtime} from beside itself (@rpath, @executable_path)"
                    return finish(result)
        result["status"] = "built"
        return result
    if TARGET == "freebsd":
        # Into the bundle, beside run.sh: the program as <area>.<name>.elf, and its expected output,
        # normalised (the rest of its build goes with its directory).
        bundled = os.path.join(OUT, f"{area}.{name}")
        os.replace(exe, bundled + ".elf")
        expected = open(expected_path, encoding="utf-8").read() if os.path.exists(expected_path) else ""
        with open(bundled + ".expected", "w", encoding="utf-8", newline="\n") as f:
            f.write(normalise(expected) + "\n" if normalise(expected) else "")
        result["status"] = "built"
        return result
    try:
        r = subprocess.run(run_program(exe, own_arguments(info)), env=program_env(exe), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
    except subprocess.TimeoutExpired:
        result["status"] = "FAIL"; result["note"] = "program timed out"; return finish(result)
    # (`// exit: N` without `run:`: the program's own, as a --target linux run checks it, where `run:` snippets
    # are skipped; ThreadSanitizer's 66 after a report)
    want = int(info["exit"]) if info["exit"] is not None else None
    # (a signal ends it with a negative code here on Linux and macOS: an abort or a crash fails, whatever it
    # printed before, as run.sh's 128 + N fails on FreeBSD and Windows' 0xC0000409 fails)
    if want is not None and r.returncode != want or want is None and (r.returncode < 0 or r.returncode > 1):
        ended = f"was ended by signal {-r.returncode}" if r.returncode < 0 else f"exited with 0x{r.returncode & 0xFFFFFFFF:X}"
        result["status"] = "FAIL"; result["note"] = f"program {ended}" + (f", expected {want}" if want is not None else "") + where_stopped(r)
        return finish(result)
    # (a --tests program names its tests by their files' paths, which a `test:` snippet's own run makes
    # relative: here the snippet's directory is taken out, so that its expected output holds on any machine)
    compare(r.stdout.replace(os.path.dirname(os.path.abspath(path)) + os.sep, ""), expected_path, result)
    return finish(result)


def imports_c(path):
    """Whether a snippet imports C headers (`import "NAME"`), in itself, its .files or its libraries,
    or has a C source of its own."""
    stem = os.path.splitext(path)[0]
    if os.path.exists(stem + ".c"):
        return True
    folder, base = os.path.split(stem)
    files = [path] + [os.path.join(dp, f) for entry in os.listdir(folder) if entry.startswith(base + ".") and os.path.isdir(os.path.join(folder, entry))
                      for dp, dn, fn in os.walk(os.path.join(folder, entry)) for f in fn if f.endswith(".kpp")]
    return any(re.search(r'\bimport\s+"', open(f, encoding="utf-8", errors="replace").read()) for f in files)


def library_roots(path):
    """The kpp options of a snippet's library directories, <name>.library.NAME and <name>.unscoped.NAME."""
    folder, stem = os.path.split(os.path.splitext(path)[0])
    options = []
    for entry in sorted(os.listdir(folder)):
        for kind, flag in ((".library.", "--library-root"), (".unscoped.", "--unscoped-library-root")):
            if entry.startswith(stem + kind) and os.path.isdir(os.path.join(folder, entry)):
                options += [flag, entry[len(stem) + len(kind):], os.path.join(folder, entry)]
    return options


def is_companion(directory):
    """Whether a directory is (in) a snippet's companion: its .files, its .std, or one of its libraries."""
    return any(re.search(r"\.(files|project|std|library\.\w+|unscoped\.\w+)$", part) for part in os.path.relpath(directory, SNIPPETS).split(os.sep))


def run_command(path, info, libs, expected_path, result, work):
    """A `// run:` snippet: `kpp --run` builds and runs it in one step; its exit code is the program's.
    With a <name>.project directory it runs from a copy of that project.
    A `// test:` snippet: `kpp --test` builds its tests and runs them, from the snippet's directory."""
    extra = extra_for(info) + shlex.split(info["kpp"])
    if info["test"] is not None:
        command, cwd = [KPP, *extra, *libs, "--no-server", "--test", os.path.basename(path), "--", *shlex.split(info["test"])], os.path.dirname(path)
    else:
        command, cwd = [KPP, *extra, *libs, "--no-server", "--run", path, *shlex.split(info["run"])], None
        project = os.path.splitext(path)[0] + ".project"
        if os.path.isdir(project):
            cwd = os.path.join(work, "project")
            shutil.copytree(project, cwd)
    try:
        r = subprocess.run(command, cwd=cwd, env=build_env(info), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=360)
    except subprocess.TimeoutExpired:
        result["status"] = "FAIL"; result["note"] = f"kpp {command[len(extra) + len(libs) + 2]} timed out"; return result
    want = int(info["exit"]) if info["exit"] is not None else None
    if want is not None and r.returncode != want or want is None and r.returncode not in (0, 1):
        result["status"] = "FAIL"
        result["note"] = f"exit code {r.returncode & 0xFFFFFFFF}" + (f", expected {want}" if want is not None else "")
        complaint = first_complaint(r.stderr)
        if complaint:
            result["note"] += f": {complaint}"
        return result
    compare(r.stdout, expected_path, result)
    return result


def is_steps(path):
    with open(path, encoding="utf-8") as f:
        return any(line.startswith("//--- step") for line in f)


def server_log_since(since, last):
    """The lines a compile server logged since a time (time.time()) for the builds whose last argument is `last` (the
    server's log names a build by it; other snippets' servers log to the same directory at the same time)."""
    if HOST_WINDOWS:
        logs = os.path.join(os.environ.get("TEMP", ""), "kpp-server")
    else:
        logs = os.path.join(next((os.environ[v] for v in ("TMPDIR", "TMP", "TEMP", "TEMPDIR") if os.environ.get(v)), "/tmp"), f"kpp-server-{os.getuid()}")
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
            with open(log, encoding="utf-8", errors="replace") as f:
                text = f.read().splitlines()
        except OSError:
            continue
        mine, keep = [], False
        for line in text:
            try:
                keep = time.mktime(time.strptime(line[:19], "%Y-%m-%d %H:%M:%S")) + float("0" + line[19:23]) >= since - 1
            except ValueError:
                pass # (a message's second line goes with the line before it)
            if keep:
                mine.append(line)
        if any(line.endswith("the last " + last) for line in mine):
            lines += mine
    return lines


def run_steps(path, info, work, options, result):
    """A snippet of steps: one compile server builds each step's version of the program, each build
    checked against one from scratch (--verify-incremental) and against the step's expectations."""
    text = open(path, encoding="utf-8").read().replace("\r\n", "\n")
    parts = re.split(r"^//--- step:?[ \t]*(.*)$", text, flags=re.M)
    source = os.path.join(work, os.path.basename(path))
    exe = os.path.join(work, "steps.exe")
    # (a step's `//--- file: NAME` sections: files of the program beside it, in a directory given as a source)
    companions = os.path.join(work, os.path.splitext(os.path.basename(path))[0] + ".files")
    has_files = re.search(r"^//--- file:", text, flags=re.M) is not None
    arguments = ["--quiet", *extra_for(info), *shlex.split(info["kpp"]), *options, "--exe", exe, source, *([companions] if has_files else [])]
    # `// steps: incremental`: every step after the first is built from the program the server kept, front end and codegen
    # alike: a server's log line saying otherwise ("not incremental: ...", "codegen in full: ...", "rebuildLLVM declined ...")
    # fails the step, whatever the program printed (a silent fallback to a build from scratch is right and slow).
    # `// steps: incremental in debug builds`: a release build may fall back.
    how = info.get("steps", "").split()
    incremental = how[:1] == ["incremental"] and not (how[1:] == ["in", "debug", "builds"] and "--release" in arguments)
    # `// kpp: --check`: each step is an editor's check (kpp --lsp's), which generates code and writes none: no program runs
    checks = "--check" in arguments
    last_written = set() # (the `//--- file:` files the step before wrote)
    try:
        for i in range(1, len(parts), 2):
            title, body = parts[i].strip(), parts[i + 1]
            step = f"step {(i + 1) // 2} ({title})"
            sections = re.split(r"^//--- file:[ \t]*(\S+)[ \t]*$", body, flags=re.M)
            body, files = sections[0], {sections[k]: sections[k + 1] for k in range(1, len(sections), 2)}
            expect = re.findall(r"^//\s*expect:[ \t]?(.*)$", body, flags=re.M)
            errors = [e.strip() for e in re.findall(r"^//\s*error:(.*)$", body, flags=re.M)]
            logged = [e.strip() for e in re.findall(r"^//\s*log:(.*)$", body, flags=re.M)]
            if "--release" not in arguments:
                logged += [e.strip() for e in re.findall(r"^//\s*log in debug builds:(.*)$", body, flags=re.M)]
            # `// stamps: kept`: the step's files keep the stamps the last build listed (below)
            stamps_kept = re.search(r"^//\s*stamps:\s*kept\s*$", body, flags=re.M) is not None
            # `// stamps: old`: they were written long before the listing, so the next build does not read those left alone (below)
            stamps_old = re.search(r"^//\s*stamps:\s*old\s*$", body, flags=re.M) is not None
            # (the next step's too: the files this one writes are then written ahead of the clock, below)
            following = re.split(r"^//--- file:", parts[i + 3], flags=re.M)[0] if i + 3 < len(parts) else ""
            kept_next = re.search(r"^//\s*stamps:\s*kept\s*$", following, flags=re.M) is not None
            if (stamps_kept or stamps_old) and not has_files:
                result["status"] = "FAIL"; result["note"] = f"{step}: `// stamps:` is for a step's `//--- file:` files"; return result
            if has_files:
                # (its expectations written as empty lines: a step that edits only a file leaves this one as it was; the
                # `// stamps:` line no part of it, so that the file is as the step before wrote it)
                body = re.sub(r"^//\s*stamps:.*\n?", "", body, flags=re.M)
                body = re.sub(r"^//\s*(expect|error|log|log in debug builds):.*$", "", body, flags=re.M)
            with open(source, "w", encoding="utf-8", newline="\n") as f:
                f.write(body.lstrip("\n"))
            if has_files:
                # Each step's files are all of them: one a step leaves out is taken away, one it keeps is
                # written only when its text changes (the server sees an edit where there is one).
                os.makedirs(companions, exist_ok=True)
                for name in os.listdir(companions):
                    if name not in files:
                        os.remove(os.path.join(companions, name))
                written = set()
                for name, content in files.items():
                    target = os.path.join(companions, name)
                    content = content.lstrip("\n")
                    if not os.path.exists(target) or open(target, encoding="utf-8", newline="").read() != content:
                        # `// stamps: kept`: the file takes back the write time it had (its size the same), so its stamp is
                        # the one the last build listed, as a write in the tick of the file system's clock that the step
                        # before wrote it in leaves it (the step before wrote it ahead of the clock: below)
                        before = os.stat(target) if stamps_kept and os.path.exists(target) else None
                        if stamps_kept and (before is None or name not in last_written or len(content.encode("utf-8")) != before.st_size):
                            result["status"] = "FAIL"
                            result["note"] = f"{step}: `// stamps: kept` edits {name}, which the step before did not write, or changes its size"
                            return result
                        with open(target, "w", encoding="utf-8", newline="\n") as f:
                            f.write(content)
                        if before:
                            os.utime(target, ns=(before.st_atime_ns, before.st_mtime_ns))
                        elif kept_next:
                            # The next step keeps this write's stamp: it stands for a write after this step's build read the file,
                            # in the tick of this write, so this build must list the file soon after the write (a server keeps no
                            # stamp written in the 3 seconds before its listing: stampSettled). A server's first start can take
                            # longer (Windows copies kpp and scans the copy, on a loaded machine: CI's release shard, 2026-12-13),
                            # and that listing then rightly kept the stamp, as no write in that tick can follow it. A write time
                            # ahead of the clock by more than any server start (a client waits 120 s for one) is as recent to the
                            # listing as a write just before it, however late the listing comes.
                            ahead = time.time_ns() + 300 * 10**9
                            os.utime(target, ns=(ahead, ahead))
                        elif stamps_old:
                            old = time.time_ns() - 3600 * 10**9 + i * 10**9 # (another than the step before gave it)
                            os.utime(target, ns=(old, old))
                        written.add(name)
                last_written = written
            started = time.time()
            try:
                c = subprocess.run([KPP, "--server", "--verify-incremental", *arguments], env=build_env(info), capture_output=True, text=True, encoding="utf-8",
                                   errors="replace", timeout=300)
            except subprocess.TimeoutExpired:
                result["status"] = "FAIL"; result["note"] = f"{step}: the compiler timed out"; return result
            output = c.stdout + c.stderr
            if logged:
                log = server_log_since(started, arguments[-1])
                missing = [e for e in logged if not any(each in line for each in e.split(" | ") for line in log)]
                if missing:
                    result["status"] = "FAIL"; result["note"] = f"{step}: no line of the server's log says `{missing[0]}`"; return result
            if incremental and i > 1:
                for line in server_log_since(started, arguments[-1]):
                    m = re.search(r"(not incremental: .*|codegen in full: .*|rebuildLLVM declined .*)", line)
                    if m and "codegen in full: no kept session" not in line:
                        result["status"] = "FAIL"; result["note"] = f"{step}: not built from the kept program: {m.group(1)}"; return result
            # (a server that crashed: the client built in its own process, which says nothing of what the server does)
            crashed = next((l.strip() for l in output.splitlines() if "the compile server ended without finishing the build" in l), None)
            if crashed:
                result["status"] = "FAIL"; result["note"] = f"{step}: {crashed}"; return result
            if "--verify-incremental:" in output:
                result["status"] = "FAIL"
                result["note"] = f"{step}: " + next(l.strip() for l in output.splitlines() if "--verify-incremental:" in l)
                return result
            if c.returncode not in (0, 1):
                result["status"] = "FAIL"; result["note"] = f"{step}: the compiler crashed (exit 0x{c.returncode & 0xFFFFFFFF:X})"; return result
            if errors:
                missing = [e for e in errors if e not in output]
                if c.returncode == 0:
                    result["status"] = "FAIL"; result["note"] = f"{step}: built, but the error `{errors[0]}` was expected"; return result
                if missing:
                    result["status"] = "FAIL"
                    result["note"] = f"{step}: no error `{missing[0]}`; the first complaint: " + (first_complaint(output) or "none")
                    return result
                continue
            reported = next((l.strip() for l in output.splitlines() if ": error:" in l), None)
            if checks:
                # (an editor's check writes no program: one without errors is the step's answer)
                if c.returncode != 0 or reported:
                    result["status"] = "FAIL"; result["note"] = f"{step}: " + (reported or first_complaint(output) or "the check failed"); return result
                continue
            if c.returncode != 0 or reported or not os.path.exists(exe):
                result["status"] = "FAIL"; result["note"] = f"{step}: " + (reported or first_complaint(output) or "the build failed"); return result
            try:
                r = subprocess.run(run_program(exe, own_arguments(info)), env=program_env(exe), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
            except subprocess.TimeoutExpired:
                result["status"] = "FAIL"; result["note"] = f"{step}: the program timed out"; return result
            # (the source by its name alone, as a test snippet's run prints it: a step's is built in the work directory)
            got, want = normalise(r.stdout.replace(os.path.join(work, ""), "")), normalise("\n".join(expect))
            if got != want:
                result["status"] = "FAIL"
                result["note"] = f"{step}: printed `{got.splitlines()[0] if got else ''}`, expected `{want.splitlines()[0] if want else ''}`"
                return result
        result["status"] = "pass"
        return result
    finally:
        subprocess.run([KPP, "--stop-server", *arguments], capture_output=True, text=True, timeout=60)


def compare(stdout, expected_path, result):
    expected = open(expected_path, encoding="utf-8").read() if os.path.exists(expected_path) else ""
    if normalise(stdout) == normalise(expected):
        result["status"] = "pass"
    else:
        result["status"] = "FAIL"
        got, want = normalise(stdout).split("\n"), normalise(expected).split("\n")
        for i in range(max(len(got), len(want))):
            g = got[i] if i < len(got) else "<end>"
            w = want[i] if i < len(want) else "<end>"
            if g != w:
                result["note"] = f"line {i + 1}: got `{g}`, expected `{w}`"
                break


def finish(result):
    pending = result["info"]["pending"]
    if result["status"] == "FAIL" and pending is not None:
        result["status"] = "pending"
    elif result["status"] == "pass" and pending is not None:
        result["status"] = "fixed"
    return result


def snippet_files():
    return sorted(os.path.join(dp, f) for dp, dn, fn in os.walk(SNIPPETS) for f in fn if f.endswith(".kpp") and not is_companion(dp))


def windows_runs(info):
    """Whether Windows' own run (no --target: the one docs/spec-status.md lists) builds a snippet of this
    header: one about another target alone, or another processor, is skipped there. These are
    build_and_run's skips for that run, and each such run holds its results against this."""
    target = info["target"].split()[0] if info["target"] else None
    return target in (None, "windows", "windows-msvc") and not (info["arch"] and info["arch"].split()[0] != "x86_64")


def doc_text():
    """docs/spec-status.md's text and its counts, from the snippets' headers alone: a row for every
    snippet Windows' own run builds, pass, or pending with what its `// pending:` line says."""
    assert TARGET is None # (header reads `pending on` for the target: Windows')
    rows = {}
    for path in snippet_files():
        info = header(path)
        if windows_runs(info):
            rows.setdefault(os.path.basename(os.path.dirname(path)), []).append((info["pending"] is None, os.path.splitext(os.path.basename(path))[0], info))
    counts = {"pass": sum(1 for area in rows.values() for r in area if r[0]), "pending": sum(1 for area in rows.values() for r in area if not r[0])}
    lines = ["# What kpp compiles: the specification suite", "",
             "Written by `python compiler\\tests\\spec\\run_spec.py --doc` from the headers of",
             "`compiler/tests/spec/<area>/*.kpp`: one small program per construct, which the suite compiles, runs and",
             "compares with its `.expected` output (`compiler\\tests\\spec.cmd`, and CI for every pull request). A row is",
             "a snippet that Windows' run builds; one about another target alone has none. The Factorio column is the",
             "construct's count in the game's sources (`src`, `CommonUtil`, `Agui`; 7,371 files), so the gaps are",
             "ordered by what the conversion needs. A pending row is a known gap, with what its snippet says of it; it",
             "turns into a failure of the suite the day it starts passing, so its pending line gets removed. CI fails",
             "when this file is not what the headers give: a change that adds a snippet, renames one or edits a header",
             "runs the command above, which builds nothing, and commits the file with it.", ""]
    # (a bar inside a cell, `a || b`, would end the cell)
    cell = lambda text: text.replace("|", "\\|")
    for area in sorted(rows, key=lambda a: list(AREA_TITLES).index(a) if a in AREA_TITLES else 99):
        lines += [f"## {AREA_TITLES.get(area, area)}", "", "| Snippet | Construct | Status | Factorio | Note |", "|---|---|---|---|---|"]
        for passes, name, info in sorted(rows[area], key=lambda r: (r[0], r[1])):
            lines.append(f"| `{area}/{name}.kpp` | {cell(info['spec'])} | {'pass' if passes else 'pending'} | {cell(info['factorio'])} | {cell(info['pending'] or '')} |")
        lines.append("")
    return "\n".join(lines), counts


def write_doc():
    text, counts = doc_text()
    os.makedirs(os.path.dirname(DOC), exist_ok=True)
    with open(DOC, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    return counts


def doc_differences():
    """Where docs/spec-status.md is not what the headers give: a line for each row that is missing,
    left over or not its header's; one line when it differs elsewhere. None when it is."""
    text, counts = doc_text()
    have = ""
    if os.path.exists(DOC):
        with open(DOC, encoding="utf-8") as f:
            have = f.read()
    if have == text:
        return []
    def rows_of(doc):
        return {m.group(1): line for line in doc.split("\n") if (m := re.match(r"\| `([^`]+)` \|", line))}
    want, has = rows_of(text), rows_of(have)
    differences = [f"no row for {name}" for name in sorted(want.keys() - has.keys())] + \
                  [f"a row for {name}, which is no snippet of Windows' run" for name in sorted(has.keys() - want.keys())] + \
                  [f"the row of {name} is not what its header says" for name in sorted(want.keys() & has.keys()) if want[name] != has[name]]
    return differences or ["its text differs beside the rows (the introduction, a heading, the rows' order)"]


DOC_HOW = "python compiler\\tests\\spec\\run_spec.py --doc writes it from the snippets' headers, building nothing: commit it with the change"

# The pages whose examples are the suite's (example_differences), and the area that holds them.
EXAMPLE_PAGES = ["readme.md", "docs/differences-from-cpp.md", "docs/primer.md"]
EXAMPLE_PAGES_NAMED = ", ".join(EXAMPLE_PAGES[:-1]) + " and " + EXAMPLE_PAGES[-1]
EXAMPLES_AREA = "docs"
EXAMPLES_HOW = "put the line, as the page writes it, in the example's snippet in compiler/tests/spec/docs, which the suite builds and runs"


def example_line(line):
    """A line of an example as it is compared: without its trailing comment, its spaces single."""
    return re.sub(r"\s+", " ", re.sub(r"(^|\s)//.*$", "", line)).strip()


def example_differences():
    """Where an example of EXAMPLE_PAGES is not the suite's: a line for each code line of a page's fenced
    kpp block (```cpp or ```kpp) that is no line of a snippet of the docs area or of its .files."""
    area = os.path.join(HERE, EXAMPLES_AREA)
    have = set()
    for folder, _, names in os.walk(area):
        for name in names:
            if name.endswith(".kpp"):
                with open(os.path.join(folder, name), encoding="utf-8") as f:
                    have.update(example_line(line) for line in f)
    differences = []
    for page in EXAMPLE_PAGES:
        inside = False
        with open(os.path.join(ROOT, page), encoding="utf-8") as f:
            for number, line in enumerate(f, 1):
                fence = re.match(r"\s*```(\w*)", line)
                if fence:
                    inside = not inside and fence.group(1) in ("cpp", "kpp")
                elif inside and example_line(line) and example_line(line) not in have:
                    differences.append(f"{page}:{number}: `{line.strip()}` is a line of no snippet of the suite")
    return differences


def apply_known_freebsd(results, whole, path=KNOWN_FREEBSD, bundle=True, part=None):
    """FreeBSD's known failures (macOS's too, path): a known build failure becomes "known", a known one
    that builds "fixed"; known.txt in the bundle (FreeBSD's) lists the run lines and the pending
    snippets that built. Returns the lines naming no snippet (checked on a whole run only), or, for a
    part of a run (part: the snippets of this part, every snippet, whether it is the first part), the
    lines naming none of this part's built snippets among its own, and in the first part those naming no
    snippet at all: the parts together report what a whole run would."""
    known = {}
    if os.path.exists(path):
        for line in open(path, encoding="utf-8"):
            line = line.split("#", 1)[0].strip()
            if line:
                kind, name, *why = line.split(None, 2)
                # (area/name@TARGET: a failure of that target alone, as macos-x64's beside macos)
                name, _, only = name.partition("@")
                if only and only != TARGET:
                    continue
                known[name] = (kind, why[0] if why else "")
    seen = set()
    runs = []
    for r in results:
        key = f"{r['area']}/{r['name']}"
        seen.add(key)
        kind, why = known.get(key, ("", ""))
        if kind in ("build", "fails") and r["status"] == "FAIL":
            r["status"] = "known"; r["note"] = why + (f"; {r['note']}" if r["note"] else "")
        elif kind in ("build", "fails") and r["status"] in ("built", "pass"):
            r["status"] = "fixed"; r["note"] = f"{'builds' if kind == 'build' else 'passes'} now: remove its {kind} line from {os.path.basename(path)}"
        if r["status"] == "built" and (kind == "run" or r["info"]["pending"] is not None):
            runs.append(f"{r['area']}.{r['name']}")
    if bundle:
        with open(os.path.join(OUT, "known.txt"), "w", encoding="utf-8", newline="\n") as f:
            f.write("".join(name + "\n" for name in sorted(runs)))
        # run.sh again, with the exit codes the built snippets' `// exit:` lines give (its wantexit)
        exits = "".join(f"    {r['area']}.{r['name']}) echo {int(r['info']['exit'])} ;;\n"
                        for r in sorted(results, key=lambda r: (r["area"], r["name"])) if r["info"]["exit"] is not None)
        with open(os.path.join(OUT, "run.sh"), "w", encoding="utf-8", newline="\n") as f:
            tests = "".join(f"    {r['area']}.{r['name']}) echo {' '.join(own_arguments(r['info']))} ;;\n"
                            for r in sorted(results, key=lambda r: (r["area"], r["name"])) if own_arguments(r["info"]))
            f.write(FREEBSD_RUN_SH.replace("@EXITS@", exits).replace("@TESTS@", tests))
    if part:
        mine, every, first = part
        return sorted(name for name in known if name not in seen and (name in mine or (first and name not in every)))
    return sorted(name for name in known if name not in seen) if whole else []


def snippet_key(path):
    """A snippet's area/name, as its results and the known-failure lists name it."""
    return f"{os.path.basename(os.path.dirname(path))}/{os.path.splitext(os.path.basename(path))[0]}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--filter", default="")
    ap.add_argument("--jobs", type=int, default=8)
    ap.add_argument("--no-doc", action="store_true")
    ap.add_argument("--release", action="store_true")
    ap.add_argument("--debug-info", action="store_true")
    # --via-cpp: every snippet built through kpp's C++ back end (docs/cpp-backend.md), into build\spec-via-cpp.
    ap.add_argument("--via-cpp", action="store_true")
    ap.add_argument("--target", choices=["linux", "linux-arm64", "freebsd", "windows-gnu", "macos", "macos-x64"])
    ap.add_argument("--shard", default="")
    ap.add_argument("--out", default="")
    ap.add_argument("--snippets", default="")
    # --only A,B: just these snippets, each its path under the snippets' directory (area/name.kpp), as
    # --filter takes a part of one (gate.cmd builds the snippets a change adds or edits for FreeBSD).
    # --only @FILE reads them from FILE, one per line or comma-separated: gate.ps1's list of a change
    # that edits 150 snippets is longer than cmd's 8191-character line (D's gate, 2026-11-08).
    ap.add_argument("--only", default="")
    # --doc writes docs/spec-status.md from the snippets' headers, --check-doc says where it is not what
    # they give: neither builds anything nor needs a compiler, and each says the same on every host.
    ap.add_argument("--doc", action="store_true")
    ap.add_argument("--check-doc", action="store_true")
    args = ap.parse_args()
    global OUT, TARGET, C_TARGET_FLAGS, SNIPPETS, NATIVE, DWARFDUMP
    if args.doc or args.check_doc:
        if args.snippets or args.target or args.filter or args.only or args.shard:
            print("--doc and --check-doc take no other option: docs/spec-status.md is the whole suite's, as Windows' run has it")
            print("spec: FAILED: bad options"); return 2
        if args.doc:
            counts = write_doc()
            print(f"wrote {os.path.relpath(DOC, ROOT)}: {counts['pass']} pass, {counts['pending']} pending ({counts['pass'] + counts['pending']} snippets)")
            return 0
        differences = doc_differences()
        for difference in differences[:20]:
            print(f"docs/spec-status.md: {difference}")
        if differences:
            if len(differences) > 20:
                print(f"docs/spec-status.md: and {len(differences) - 20} more")
            print(f"spec: FAILED: docs/spec-status.md is not what the snippets' headers give ({DOC_HOW})")
            return 1
        examples = example_differences()
        for difference in examples[:20]:
            print(difference)
        if examples:
            if len(examples) > 20:
                print(f"and {len(examples) - 20} more")
            print(f"spec: FAILED: {len(examples)} example line(s) of {EXAMPLE_PAGES_NAMED} that the suite does not build ({EXAMPLES_HOW})")
            return 1
        print(f"spec: docs/spec-status.md is what the snippets' headers give, and the examples of {EXAMPLE_PAGES_NAMED} are the suite's")
        return 0
    # Windows' own debug run of the suite's snippets: the run docs/spec-status.md is about (below).
    windows_debug = HOST_WINDOWS and not (args.target or args.release or args.debug_info or args.via_cpp or args.snippets)
    # A Windows debug build whose modules TPDE compiles (KPP_BACKEND=tpde): its known failures (KNOWN_TPDE_WINDOWS).
    tpde_windows = os.environ.get("KPP_BACKEND") == "tpde" and not (args.release or args.via_cpp) and \
        ((HOST_WINDOWS and not args.target) or args.target in ("windows", "windows-gnu"))
    # On a Linux host the snippets are built for it and run here: kpp's default target is the host's,
    # linux-arm64 on AArch64 (CI's linux_arm64 job: its `// arch:` skips and .linux-arm64.expected files).
    arm64 = platform.machine().lower() in ("aarch64", "arm64")
    if sys.platform == "darwin" and args.target in (None, "macos", "macos-x64"):
        # On a Mac (CI's macos_spec job, thread O 2026-11-13) the snippets are built for it and run here,
        # with the Mac's own SDK (kpp asks xcrun), `run:` and `test:` ones too; output that differs goes
        # in <name>.macos.expected (macos-x64's own first), else <name>.linux.expected.
        TARGET, NATIVE = ("macos" if arm64 else "macos-x64"), True
        sdk = subprocess.run(["xcrun", "--sdk", "macosx", "--show-sdk-path"], capture_output=True, text=True).stdout.strip()
        C_TARGET_FLAGS = ["-isysroot", sdk] if sdk else []
        args.target = None
        args.no_doc = True
    elif not HOST_WINDOWS and args.target in (None, "linux", "linux-arm64"):
        TARGET, NATIVE = ("linux-arm64" if arm64 else "linux"), True
        args.target = None
        args.no_doc = True # (spec-status.md is Windows' run's)
    if args.out:
        OUT = os.path.abspath(args.out)
    if args.snippets:
        SNIPPETS = os.path.abspath(args.snippets)
        args.no_doc = True
    shard = re.fullmatch(r"(\d+)/(\d+)", args.shard) if args.shard else None
    if args.shard and not (shard and 1 <= int(shard.group(1)) <= int(shard.group(2))):
        print("--shard takes I/N with 1 <= I <= N, not", args.shard)
        print("spec: FAILED: bad --shard"); return 2
    if shard:
        args.no_doc = True
    for flag in ("release", "debug_info", "via_cpp"):
        if getattr(args, flag):
            option = "--" + flag.replace("_", "-")
            EXTRA.append(option)
            OUT += option[1:]
            args.no_doc = True
    if args.debug_info and NATIVE and TARGET in ("linux", "linux-arm64"):
        DWARFDUMP = find_dwarfdump()
        if not DWARFDUMP:
            print("--debug-info on Linux: no llvm-dwarfdump to verify the DWARF (KPP_DWARFDUMP names one)")
            print("spec: FAILED: no llvm-dwarfdump"); return 2
    if args.target == "windows-gnu":
        # Windows in the GNU dialect (design.md 17): the bundled toolchain's llvm-mingw, named by KPP_CLANG.
        TARGET = args.target
        if "KPP_CLANG" not in os.environ:
            print("--target windows-gnu: KPP_CLANG names no llvm-mingw clang")
            print("spec: FAILED: no llvm-mingw"); return 2
        EXTRA.extend(["--target", "windows-gnu"])
        C_TARGET_FLAGS = ["--target=x86_64-w64-windows-gnu"]
        OUT += "-" + TARGET
        args.no_doc = True
    elif args.target == "freebsd":
        TARGET = args.target
        if not os.path.exists(os.path.join(SYSROOT_FREEBSD, "usr", "lib", "libc.a")):
            print("no FreeBSD sysroot at", SYSROOT_FREEBSD, "(tools\\sysroot\\freebsd.ps1 makes one)")
            print("spec: FAILED: no FreeBSD sysroot"); return 2
        EXTRA.extend(["--target", "freebsd", "--sysroot", SYSROOT_FREEBSD])
        C_TARGET_FLAGS = ["--target=x86_64-unknown-freebsd14", "--sysroot=" + SYSROOT_FREEBSD]
        OUT += "-" + TARGET
        args.no_doc = True
    elif args.target in MACOS_TARGETS:
        TARGET = args.target
        if not os.path.exists(os.path.join(SDK_MACOS, "SDKSettings.json")):
            print("no macOS SDK at", SDK_MACOS, "(KPP_SDK_MACOS names one)")
            print("spec: FAILED: no macOS SDK"); return 2
        EXTRA.extend(["--target", TARGET, "--sysroot", SDK_MACOS])
        C_TARGET_FLAGS = ["--target=" + ("arm64-apple-macosx11.0" if TARGET == "macos" else "x86_64-apple-macosx10.15"), "-isysroot", SDK_MACOS]
        OUT += "-" + TARGET
        args.no_doc = True
    elif args.target == "linux-arm64":
        TARGET = args.target
        if not os.path.exists(os.path.join(SYSROOT_LINUX_ARM64, "usr", "lib", "aarch64-linux-gnu", "libc.so.6")):
            print("no Linux arm64 sysroot at", SYSROOT_LINUX_ARM64, "(tools\\sysroot\\linux.ps1 -Arch arm64 makes one)")
            print("spec: FAILED: no Linux arm64 sysroot"); return 2
        try:
            r = subprocess.run(["wsl.exe", "-e", QEMU_AARCH64, "--version"], capture_output=True, timeout=300)
        except subprocess.TimeoutExpired:
            print("spec: FAILED: WSL did not answer in 300 s"); return 2
        if r.returncode != 0:
            print("no", QEMU_AARCH64, "in WSL (KPP_QEMU_AARCH64 names one: Ubuntu's qemu-user-static)")
            print("spec: FAILED: no qemu-aarch64"); return 2
        EXTRA.extend(["--target", "linux-arm64", "--sysroot", SYSROOT_LINUX_ARM64])
        C_TARGET_FLAGS = ["--target=aarch64-unknown-linux-gnu", "--sysroot=" + SYSROOT_LINUX_ARM64]
        OUT += "-" + TARGET
        args.no_doc = True
    elif args.target:
        TARGET = args.target
        if not os.path.exists(os.path.join(SYSROOT_LINUX, "usr", "lib", "x86_64-linux-gnu", "libc.so.6")):
            print("no Linux sysroot at", SYSROOT_LINUX, "(tests\\targets.ps1 makes one from WSL)")
            print("spec: FAILED: no Linux sysroot"); return 2
        # (WSL started once first: its virtual machine, stopped when idle, took more than a program's
        # 60 s to start under a pool of programs at once)
        try:
            subprocess.run(["wsl.exe", "-e", "true"], capture_output=True, timeout=300)
        except subprocess.TimeoutExpired:
            print("spec: FAILED: WSL did not answer in 300 s"); return 2
        EXTRA.extend(["--target", "linux", "--sysroot", SYSROOT_LINUX])
        C_TARGET_FLAGS = ["--target=x86_64-unknown-linux-gnu", "--sysroot=" + SYSROOT_LINUX]
        OUT += "-" + TARGET
        args.no_doc = True
    if not os.path.exists(KPP):
        print("no compiler at", KPP)
        print("spec: FAILED: no compiler"); return 2
    if args.only.startswith("@"):
        listed = args.only[1:]
        with open(listed, encoding="utf-8-sig") as f:
            args.only = f.read().replace("\n", ",")
        if not args.only.strip(", \r"):
            print("spec: FAILED: --only @%s names no snippet" % listed); return 2
    os.makedirs(OUT, exist_ok=True)
    # Files directly in OUT are an earlier run's: the FreeBSD bundle, or every build's objects from
    # before the builds had a directory each. A whole run also clears the directories it leaves (a
    # snippet since removed or renamed); one with --filter or --shard clears its own snippets' only.
    only ={s.strip().replace("\\", "/") for s in args.only.split(",") if s.strip()}
    whole = not args.filter and not shard and not only
    for entry in os.listdir(OUT):
        if os.path.isfile(os.path.join(OUT, entry)):
            os.remove(os.path.join(OUT, entry))
        elif whole:
            remove_tree(os.path.join(OUT, entry))
    if TARGET == "freebsd":
        with open(os.path.join(OUT, "run.sh"), "w", encoding="utf-8", newline="\n") as f:
            f.write(FREEBSD_RUN_SH.replace("@EXITS@", "").replace("@TESTS@", "")) # (the exit codes once the snippets are built: apply_known_freebsd)
    files = [f for f in snippet_files() if args.filter in os.path.relpath(f, SNIPPETS).replace("\\", "/")]
    if only:
        files = [f for f in files if os.path.relpath(f, SNIPPETS).replace("\\", "/") in only]
    every = files
    if shard:
        files = files[int(shard.group(1)) - 1::int(shard.group(2))]
    start = time.time()
    ended = threading.Event()
    if sys.platform == "linux":
        os.environ["KPP_SPEC_RUN"] = str(os.getpid())
        threading.Thread(target=watch_memory, args=(ended,), daemon=True).start()
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        results = list(pool.map(run_one, files))
    ended.set()
    elapsed = time.time() - start
    skipped = sum(1 for r in results if r["status"] == "skip")
    # docs/spec-status.md lists what Windows' debug run builds, by windows_runs: each snippet this run built
    # or skipped is held against it (a skip added to build_and_run alone would leave a row of no run).
    skips_bad = [f"{r['area']}/{r['name']} was {'skipped' if r['status'] == 'skip' else 'built'} here, and windows_runs says it is {'one' if windows_runs(r['info']) else 'none'} of this run's"
                 for r in results if windows_debug and (r["status"] != "skip") != windows_runs(r["info"])]
    results = [r for r in results if r["status"] != "skip"]
    stale = []
    if TARGET == "freebsd":
        part = None
        if shard and not args.filter and not only:
            part = ({snippet_key(f) for f in files}, {snippet_key(f) for f in every}, shard.group(1) == "1")
        stale = apply_known_freebsd(results, not args.filter and not only and not shard, part=part)
    elif TARGET in MACOS_TARGETS and not NATIVE:
        stale = apply_known_freebsd(results, not args.filter and not only, KNOWN_MACOS, bundle=False)
    elif TARGET in MACOS_TARGETS:
        stale = apply_known_freebsd(results, not args.filter and not only and not shard, KNOWN_MACOS_HOST, bundle=False)
    elif args.via_cpp and not TARGET: # (the list is the Windows run's: its one line is a snippet of that target alone)
        stale = apply_known_freebsd(results, not args.filter and not only and not shard, KNOWN_VIA_CPP, bundle=False)
    elif tpde_windows:
        stale = apply_known_freebsd(results, not args.filter and not only and not shard, KNOWN_TPDE_WINDOWS, bundle=False)
    for r in results:
        tag = {"pass": "ok     ", "built": "built  ", "known": "known  ", "pending": "pending", "FAIL": "FAIL   ", "fixed": "FIXED  "}[r["status"]]
        line = f"{tag} {r['area']}/{r['name']}"
        if r["status"] in ("FAIL", "pending", "known", "fixed") and r["note"]:
            line += f"  -- {r['note']}"
        print(line)
    counts = {s: sum(1 for r in results if r["status"] == s) for s in ("pass", "built", "known", "pending", "FAIL", "fixed")}
    for entry in stale:
        print(f"FAIL    {entry}  -- {os.path.basename((KNOWN_MACOS_HOST if NATIVE else KNOWN_MACOS) if TARGET in MACOS_TARGETS else KNOWN_VIA_CPP if args.via_cpp else KNOWN_TPDE_WINDOWS if tpde_windows else KNOWN_FREEBSD)} names no such snippet")
    print((f"{counts['built']} built (run.sh runs them on FreeBSD: {os.path.relpath(OUT, ROOT)}), {counts['known']} known not to build, " if TARGET == "freebsd" else
           f"{counts['built']} built for {TARGET} (Mach-O, not run here), {counts['known']} known not to build, " if TARGET in MACOS_TARGETS and not NATIVE else "") + f"{counts['pass']} pass, {counts['pending']} pending, {counts['FAIL']} failing, {counts['fixed']} fixed" +
          (f", {skipped} skipped for {TARGET or 'windows'}" if skipped else "") + f" ({elapsed:.1f} s)")
    # docs/spec-status.md (the headers as a table: doc_text): a whole run of Windows' debug configuration
    # writes it; with --no-doc, and in the first of a run's parts (CI's), it is checked instead, and a
    # stale one fails the run.
    doc_bad = []
    examples_bad = []
    if windows_debug and not args.filter and not only:
        if not shard and not args.no_doc:
            write_doc()
            print("wrote", os.path.relpath(DOC, ROOT))
        elif not shard or shard.group(1) == "1":
            doc_bad = doc_differences()
        # (the pages' examples, with the run that builds their snippets: the whole one, or the first of its parts)
        if not shard or shard.group(1) == "1":
            examples_bad = example_differences()
    for difference in doc_bad[:20]:
        print(f"FAIL    docs/spec-status.md  -- {difference}")
    if doc_bad:
        print(f"        ({'and ' + str(len(doc_bad) - 20) + ' more; ' if len(doc_bad) > 20 else ''}{DOC_HOW})")
    for difference in examples_bad[:20]:
        print(f"FAIL    {difference}")
    if examples_bad:
        print(f"        ({'and ' + str(len(examples_bad) - 20) + ' more; ' if len(examples_bad) > 20 else ''}{EXAMPLES_HOW})")
    for difference in skips_bad:
        print(f"FAIL    run_spec.py  -- {difference} (windows_runs and build_and_run's skips must agree)")
    # The one line that says whether everything passed (a pending snippet passing is a failure: its
    # mark must go), and the exit code says the same:
    #   spec: ALL PASSED (898 pass, 2 pending)
    #   spec: 2 FAILED: types/enum_size, fixed lambdas/capture (897 pass, 1 pending, 1 failing, 1 fixed)
    summary = (f"{counts['built']} built, {counts['known']} known not to build, " if TARGET == "freebsd" or (TARGET in MACOS_TARGETS and not NATIVE) else
               f"{counts['known']} known to fail on this Mac, " if TARGET in MACOS_TARGETS else "") + f"{counts['pass']} pass, {counts['pending']} pending" + (f", {skipped} skipped for {TARGET or 'windows'}" if skipped else "") + \
              (f"; shard {args.shard}" if shard else "")
    bad = [f"{r['area']}/{r['name']}" for r in results if r["status"] == "FAIL"] + \
          [f"fixed {r['area']}/{r['name']}" for r in results if r["status"] == "fixed"] + \
          [f"stale {entry}" for entry in stale] + \
          (["docs/spec-status.md"] if doc_bad else []) + (["the pages' examples"] if examples_bad else []) + \
          (["run_spec.py's windows_runs"] if skips_bad else [])
    if bad:
        shown = ", ".join(bad[:10]) + (f", and {len(bad) - 10} more" if len(bad) > 10 else "")
        print(f"spec: {len(bad)} FAILED: {shown} ({summary}, {counts['FAIL']} failing, {counts['fixed']} fixed)")
        return 1
    print(f"spec: ALL PASSED ({summary})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
