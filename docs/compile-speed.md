# Compile speed on the Factorio source

What kpp costs on the converted Factorio source today, phase by phase, and what a full build is
projected to cost once the source compiles. Measured 2026-10-28 on PC-PRACOVNA (Ryzen 9 9950X,
32 threads, 128 GB), kpp Release build at commit `de690f4`. The C++ numbers it is compared with
are Factorio's own build on the same machine (debug clean 62 s, one-line edit in an ordinary header 16 s,
one-line edit in a header the PCH includes 55 s).

Reproduce: run `programs\factorio\convert.cmd`, copy `programs\factorio\kpp\` somewhere stable
(another thread running convert.cmd rewrites it mid-measurement, which once left a kpp spinning
for 10 minutes on half-written input), then

```
powershell -ExecutionPolicy Bypass -File programs\factorio\measure-speed.ps1 -Tree <the copy>
```

## Measure it yourself

The readme's rows on your own machine, with the kpp you installed: `kpp measure` in a factorio-in-kpp
checkout (`kpp measure --compare D:\Factorio` adds Factorio's own C++ build; getting-started.md,
"Measuring the readme's compile times yourself"; build.md, "kpp measure"). It replaced
tools/measure/factorio-edits.ps1 (8504bacb, 2026-11-02), a PowerShell script that measured the
first three rows the same way and gave the numbers below.

On PC-PRACOVNA (2026-11-02; kpp 0.2.40 packaged from 8ebb9df8, factorio-in-kpp e4cfd9ba, converted
from Factorio 4c178a5b915; 3 rounds, the machine 22 to 99% busy with other worktrees' builds and
Microsoft Defender), kpp alone:

| row | kpp |
|---|---:|
| Edit of one function (and its undo) | 5.1 to 8.8 s (4.4 to 8.4 s) |
| Edit of an inline function used across the game (and its undo) | 5.5 to 10.2 s (5.0 to 10.2 s) |
| Clean build of the game, libraries built | 23.3 to 60.3 s |

These are `kpp factorio`'s times, as the readme's kpp column is. kpp's own line splits each build:
in the edits kpp took 1.0 to 3.5 s and the link 0.6 to 1.7 s; the rest was mostly the check of the
C libraries, now cut (below). A clean build in its own process took 45.1 s once on the same
busy machine (kpp 29.2 s: codegen 14.8 s, clang 8.7 s), against 77 to 94 s through a fresh compile
server, then taken for the server's slower first build; the next day showed most of it to be the
stopped server (below), and `kpp measure`'s clean row is a build through the server, as a user's. The C++
side ran here only with `-DryRun` (its checks against C:\Factorio, which nothing on this machine
edits or touches).

**The leaf edit through `kpp factorio`, phase by phase (2026-11-02).** On a quiet machine (0 to 9% busy
before each build, but for two rounds before the change at 51 and 94%), master's kpp with LLVM's back end in it (as CI's packages have it; a `--debug-info` build such as
`kpp factorio debug` still compiles its modules with clang processes, D found), timed
at each phase from the client's start (a copy with timing points, scratch\build\phase.ps1 and
instrument.py in thread E's scratch), 3 rounds of the edit, its undo and a build with no change:

| phase | before | after the C libraries' check was cut |
|---|---:|---:|
| build.kpp (its description cached) and the toolchain | 0.04 s | 0.04 s |
| the C and C++ libraries' up-to-date check (641 objects) | 1.49 to 2.92 s | 0.11 to 0.13 s |
| kpp through the server: the server's walks 0.2 s, codegen 0.19 to 0.25 s, clang for 1 of 128 modules 0.50 to 0.70 s | 0.95 to 1.78 s | 1.00 to 1.09 s |
| the link (link.exe, incremental) | 0.58 to 1.26 s | 0.54 to 1.26 s |
| build.kpp's after-build step: factorio.exe (108 MB) and its .pdb (218 MB) copied to bin\Debugx64 | 0.57 to 1.03 s | 0.58 to 0.61 s |
| **wall** | **4.21 to 6.01 s** | **2.29 to 3.04 s** |
| a build with no change | 1.66 to 1.68 s (4.90 s the first, the file cache cold) | 0.31 to 0.74 s |

The check read each object's dependency file and asked the file system for the time of every header
it names, about 100,000 times for the same few thousand headers (the SDK's, SDL's); it now asks once
per header per build (project.cpp, upToDate). What is left is kpp and the link (1.5 to 1.7 s, the
readme's earlier figure was these two alone) and the after-build copies, which hard links instead
of copies would make nearly free.

**A stopped server lingered, and the build after it waited (2026-11-03).** `kpp --stop-server`
returned once the server had answered, and the server then returned from its loop and freed the
kept program before it ended: about 4 minutes for the game's (a server stopped at 10:30:35 was gone
only at about 10:34), all the while holding its pipe's name. A build of the same key right after
found the name taken (the pipe is created as the first instance), so no new server could start, and
the client waited for the old one to end and then built in its own process. Every "clean build
through a fresh server" right after a stop measured that. Now a stopped server ends at once
(ExitProcess, nothing freed) and --stop-server waits for its process to end. `kpp measure` on
factorio-in-kpp 3765db6f, this machine 73 to 87% busy before each round: the clean build of the game
122.5 s before (one round), 33.0 and 29.7 s after (two rounds); the whole build of factorio.exe 130.8 s,
then 54.2 and 41.3 s.

## The release edit (2026-10-31)

A release build (ThinLTO, 64 modules) of the game took 64 to 88 s for a one-line edit, against
C++ Release's 23 to 27 s, 60 to 85 s of it the lld link. Scripts in
the codegen thread's scratch (`C:\kpp-sandbox\scratch\codegen\rel`: pair.ps1, imports.py, whatimports.py).

**Why the link cache did not help.** lld's ThinLTO cache keeps a module's back end only while its
own bitcode and every module it imports from are unchanged (the key hashes each imported-from module
whole). Functions went to modules by file and by name, so the short functions ThinLTO imports were
in every module, and every module imported from all 63 others (lld's import lists): the leaf edit
(one module changed) made 64 of 64 new cache entries, and the link ran every back end again.
- Link alone, quiet machine: nothing changed 8.2 s (LTO 3.4 s, PDB 4.1 s); empty cache 62.8 s
  (8.6 s before the back ends, the thin link 1.5 s of it; back ends 47.4 s on 32 threads; PDB 4.1 s).
- `/opt:lldltojobs` on an empty cache: 8 jobs 110.9 s, 16 76.8 s, 32 68.5 s (32 is kpp's).
- The back ends as separate clang processes (distributed ThinLTO, 32 at a time) are slower. Paired,
  3 rounds on a fresh conversion of 4c178a5b915, all 64 back ends (an empty cache): inside lld 50.6,
  54.1, 50.3 s; as processes (lld's thin link alone, the back ends, a plain link of their objects,
  which links: `kpp.init.stdin` was undefined only while the objects were empty) 72.4, 70.6, 59.0 s
  (the last round quiet for both: index 4.1 s, back ends 50.5 s, link 4.4 s). Not adopted. (A first measurement, 25.0 s, was of empty
  objects: clang finds a module in the index only by the path spelled as lld spelled it, forward
  slashes, and otherwise writes an empty object without a word.)
- `-import-instr-limit=0` makes the back ends 16.6 s, but the 45 menu maps run 1.35 times as long
  (12,317 against 9,154 ms); per-module -O2 objects without ThinLTO 1.38 times (12,617 ms).

**Placement by callers (landed).** In a release build each function shorter than 300 lines of
kpp's IR goes where its callers are, as ThinLTO would import it (Emitter::placeShortDefinitions):
called from one module, into that module; from several, into one of 32 importable modules (by its
name; first in the link, so the constants they name are kept from there); from none, it stays. The
callers are found from the definitions' names, through other short functions, thunks and vtables
(ThinLTO imports a vtable and then the functions it names). A definition takes copies of the
constants it names and its static locals with it (only when everything naming them moves with it).
Long functions keep their module. Afterwards most of the 32 other modules are imported from by 0 to
5 modules (before: 63 each); seven still by 19 to 63, for long functions that optimise to a few
instructions (a 1,099-line switch, `InputAction::noData`, becomes a table lookup) and what those
call.

Paired and interleaved (base kpp, then the new one, each through its own server, on one tree; the
machine shared; two runs of two rounds; seconds, wall time from start to linked executable):

| Step | base | placed | back ends run (placed) |
|---|---|---|---|
| clean | 144.3 / 110.9 | 75.7 / 66.1 | 64 |
| no change | 11.9, 12.1 / 9.9, 10.1 | 16.5, 11.0 / 15.5, 13.1 | 0 |
| leaf edit (a short function called from several modules) | 62.2, 64.4 / 61.9, 65.5 | 60.3, 50.7 / 78.9, 64.4 | 64 |
| an edit of a long function (`FireFlame::drawParticlesOnGround`, 1,211 lines) | 126.8, 75.0 / 66.0, 66.4 | 24.3, 22.2 / 23.8, 24.6 | 1 |
| wide edit (`MapPosition::operator+`) | 65.7 / 120.1 | 69.2 / 109.7 | 64 |

The 45 menu maps (bench-menu.py, three rounds interleaved): 8,999 ms base, 8,776 ms placed, no
checksum differs; the executable 63.8 -> 65.0 MB. The release IR is the same at 1, 8 and 32 codegen
threads; the debug build's IR is byte for byte the same as before (it is not placed).

**What is left.** An edit of a short function called from several modules (the leaf edit) still
runs every back end: the 32 importable modules hold thousands of different sets of callers between
them, and each is imported by nearly every module (with the caller sets themselves as the key, 32
or 1,024 groups, the modules importing a group are all 32 for the median function). Tried and
dropped:
- A linkonce_odr copy in each calling module, as C++ has its inline functions: ThinLTO imports the
  copy the link keeps into every module that has another (the IR 727 -> 1,156 MB, worse).
- 256 modules: the long modules' importers fall to a median of 5, but the leaf edit is still all
  256 back ends.
- `available_externally` copies of every short function in each module calling it, with ThinLTO's
  importing off (`-import-instr-limit=0`), on a fresh conversion of 4c178a5b915: no module imports
  from another, and the leaf edit runs 3 back ends, but the IR is 4.5 times as large (753 MB ->
  3.36 GB), a clean build 68 -> 108 s (clang 7.5 -> 54.9 s), the leaf edit's clang 24.1 s and link
  18.8 s (its 5 modules are that much larger), and the 45 menu maps 1.24 times as long (8,614 ->
  10,719 ms, two rounds): the copies inline less than ThinLTO's imports.
What would do it is a cache key per imported function rather than per imported module, which is
LLVM's (computeLTOCacheKey), or many more importable modules (one per file: thousands of modules,
which module assembly would need to scale to first).

**The debug edit loop: a global's constructor emitted again, and four modules per thread (2026-10-31).**
- The wide edit (`MapPosition::operator+`) generated the program in full: `TransportBelt::itemPositionFunctions`,
  a global built at startup from lambdas using the operator, read it, and codegen could not emit a
  global's constructor on its own. Codegen now records how each constructor (`kpp.init.<name>`) was
  emitted, and rebuildLLVM emits the constructors of the globals the server names (those whose
  initializers read an edited or changed name) again, with their lambdas and static arrays, and
  without a second entry in the startup list. A constant global (no constructor) is still codegen in
  full. Through the server on a fresh conversion of 4c178a5b915, paired with master, 3 rounds of the
  edit and its undo: **5.39 to 5.63 s -> 1.90 to 1.94 s** (codegen 3.69 to 3.88 -> 0.26 to 0.30 s);
  `--verify-incremental` the same as from scratch. incremental.ps1 has a step for it.
- A debug build has four modules per thread (128 here), not two: the leaf edit compiles one module
  again. Through the server, 3 rounds: 64 modules 1.60 to 1.91 s (clang 0.50 to 0.61), **128 1.39 to
  1.51 s** (clang 0.29 to 0.30), 256 1.28 to 1.41 s (clang 0.19 to 0.21); the clean build 11.6, 11.4
  and 14.5 s. A release build keeps two (more made its ThinLTO link slower).

**The wide edit built from scratch again, and fixed (2026-11-02, thread A).** Measured on master
773e5ad7 through the server (scratch\resolver\scripts\edloop.py: the game as run.cmd builds it,
edbuild.cmd, on a frozen copy of the conversion of 4c178a5b915 by 6d1e029f, scratch\resolver\ftree;
the leaf and wide edits above, each and its undo, rounds interleaved): the leaf edit stayed
incremental, but the wide edit was a build from scratch, front end and codegen, 19.1 to 87.9 s
(codegen 13.6 to 70.6 s on a loaded machine). The server's log: "not incremental: an instance of a
changed template that only codegen made". a5afc850 (2026-10-31, an hour after the 1.9 s above)
checks the evaluator's copy of an edited plain function again; a copy codegen's evaluator made (a
constant an initializer or a body folds, here one calling MapPosition::operator+) cannot be, and the
build gave up. Bisected on a three-line program (a global `const Pos origin = Pos(1) + Pos(2);`,
then an edit of `Pos::operator+`): a5afc850's parent incremental, a5afc850 and master not. Since
975355ac such a copy is dropped and codegen makes it anew, as for a late instance that read a
change; incremental.ps1 has the step, and each of its steps now fails when the server's log says
it built from scratch or ran codegen in full for a reason the step does not name. After the fix,
3 rounds, the machine 20 to 100% busy (Microsoft Defender scanning the outputs on about 7 cores, two
other worktrees' test runs):

| edit | wall | server: read + parse + walks + report | codegen | clang | link |
|---|---:|---|---:|---:|---:|
| leaf | 2.13 to 4.32 s | 0.05-0.08 + 0.01 + 0.12-0.21 + 0.09-0.20 s | 0.33 to 0.70 s | 0.43 to 0.79 s | 0.75 to 1.37 s |
| leaf undo | 2.54 to 4.82 s | 0.04-0.08 + 0.01-0.02 + 0.17-0.23 + 0.12-0.17 s | 0.41 to 0.76 s | 0.59 to 0.84 s | 0.83 to 0.99 s |
| wide | 4.54 to 7.67 s | 0.04-0.28 + 0.01-0.02 + 0.61-0.96 + 0.11-0.38 s | 0.54 to 0.69 s | 0.72 to 1.19 s | 1.17 to 2.13 s |
| wide undo | 2.98 to 8.43 s | 0.05 + 0.01-0.02 + 0.28-0.33 + 0.12-0.14 s | 0.50 to 0.54 s | 0.79 to 0.99 s | 0.82 to 2.14 s |

The wide edit emits 457 functions in 1 module again. The phases add up to 2 to 5 s less than the
wall time in the loaded rounds (the client, the report, the outputs written and scanned): the
documented 1.4 to 1.9 s were measured on a quiet machine, and the rounds here are not one.

**The clean debug build: 18 s, not 10.7, and mostly the machine (2026-11-02, thread A).** The full
build through a fresh server took 40.1 s once (the first build of the edit loop above, with other
worktrees' tests running). Clean builds into new output directories (scratch\resolver\scripts\clean.py,
modules.py, oldnew.py), interleaved:
- In its own process and through a fresh server, 3 rounds: 19.6, 19.3, 31.2 s and 18.1, 26.2, 31.9 s
  (the third round under load in both). Instantiation's CPU through the server 22.1, 26.6 and 34.4 s
  against 16.8, 17.2 and 25.5 s in its own process: the first server build's extra cost
  shows, but not as the 2 to 3 times recorded before.
- `--modules 64` (the 10.7 s run's) against the default 128, in its own process: 20.1 and 16.5 s
  against 18.4 and 18.0 s (IR 794 MB against 967 MB).
- The 10.7 s build itself (089dcce5, its standard library, factorio-in-kpp d9080751, the C libraries
  then prebuilt .libs: scratch\resolver\scripts\oldbuild.cmd) against master today, in their own
  processes: 18.0 and 16.5 s against 18.0 and 19.2 s (a third round at 96% load left out). So 10.7 s
  does not reproduce on today's machine with the compiler and tree that measured it.
- Today's build, phase by phase (the two quieter rounds): read, lex, imports (cached), parse and
  index 0.5 s; resolve 0.8 s (instantiation 17 s of CPU in it); codegen 9.6 to 9.9 s (967 MB of IR,
  against 7.5 to 7.8 s for 739 MB then: the 8 C libraries compiled as kpp and the program's growth);
  clang 4.0 s (128 modules; 5.2 to 6.0 s for 64 then); the link 2.3 to 3.0 s; the harness's .cmd
  steps (link-settings, c-libraries) 0.1 s. kpp's own part is 11 s, LLVM's (clang and the link) 6.5 s.

**The rebuild times after one home module per global, against FASTBuild (2026-11-02, thread A).**
Paired and interleaved, 09:12 to 09:35: kpp at 96daf50d (base) and at 0998f157 (step2: a debug
build's linkonce_odr globals defined in one module each, docs/codegen-speed.md), each with its own
standard library, on the frozen tree scratch\resolver\ftree (the conversion of 4c178a5b915), the game
as run.cmd builds it (scratch\resolver\scripts\quiet.py over edbuild.cmd: debug, incremental link,
--stub-missing, 128 modules, -j 32), with the 10-30 setup that measured 10.7 s (089dcce5, its standard
library, factorio-in-kpp d9080751: oldbuild.cmd) in every round as the machine's control. **The machine
was not quiet**: no quiet window came in ten minutes of waiting, the total CPU (typeperf, every 2 s)
averaged 76 to 96% in every minute of the clean builds and 33 to 38% during the edits, from other
threads' kpp, clang-cl, lld-link, factorio-test and spec runs.

The edit loop through the server (3 rounds, each edit and its undo; seconds, wall time from start to
linked executable):

| edit | base | step2 | documented (10-31, quiet) | step2's phases (rounds 2 and 3) |
|---|---|---|---|---|
| leaf | 1.44 to 2.14 | 1.41 to 2.00 (1.41 to 1.57 in rounds 2 and 3) | 1.39 to 1.51 | server 0.03 + 0.01 + 0.08-0.11 + 0.09 s (read, parse, walks, report), codegen 0.23-0.28, clang 0.30-0.40 (1 module), link 0.43-0.48 |
| wide | 1.63 to 2.39 | 1.57 to 2.32 (1.57 to 1.62 in rounds 2 and 3) | 1.90 to 1.94 | server 0.03 + 0.01 + 0.13-0.17 + 0.09 s, codegen 0.26-0.27, clang 0.36-0.38, link 0.43-0.45 |

Both edits are back at the documented times, the wide edit below them (its walks and checks 0.13 to
0.17 s after a first 0.54 to 0.74 s); the rest of the wall time, about 0.2 s, is the client and
edbuild.cmd. Step 2 changes nothing here: an edit compiles one module again either way.

The clean debug build, in its own process and through a fresh server (3 rounds each; codegen, clang,
link in parentheses):

| | own process | fresh server |
|---|---|---|
| base | 24.3 (9.1, 6.9, 4.7), 18.6 (6.9, 5.5, 3.7), 22.0 (7.8, 6.4, 4.1) | 21.9 (5.7, 5.6, 7.9), 35.9 (11.1, 10.2, 10.4), 24.6 (9.5, 5.8, 5.5) |
| step2 | 22.6 (9.3, 5.5, 3.6), 24.5 (10.9, 4.9, 5.7), 28.6 (10.1, 7.1, 6.6) | 15.0 (6.6, 3.6, 2.0), 25.5 (9.2, 6.8, 4.9), 18.5 (5.4, 5.2, 5.6) |
| 10-30 setup (10.7 s then) | 18.0 (8.1, 5.5, 1.4), 29.5 (12.5, 9.2, 3.4), 28.2 (10.7, 8.5, 4.5) | |

The control took 18.0 to 29.5 s for what took 10.7 s on 10-30 (its link fails today, unresolved
externals, so its link time is short): the machine, not the compiler, sets these numbers, and the
pairs differ by less than the rounds do. The quietest, step2 through the server, 15.0 s: read, lex,
imports (cached), parse and index 1.1 s, resolve 1.3 s (instantiation 27 s of CPU), codegen 6.6 s,
clang 3.6 s, the link 2.0 s; kpp's part 9.0 s, LLVM's 5.6 s. Clang per module (scratch\resolver\scripts\clangmod.py:
each module of round 1 compiled again on 32 threads, timed): base 150.9 s summed, step2 137.8 s, the
largest module 3.1 s in both (module 18, 16 MB, 14 MB with step 2), the pool's wall time 5.6 and
5.3 s; the 10-30 build's 64 modules 95.5 s summed, the largest 5.6 s.

**With the C and C++ libraries, against FASTBuild.** kovarex measured Factorio's C++ Debug full
rebuild of factorio.exe, every library rebuilt, at 50.4 and 50.6 s on his other machine (same
setup). Here, in the same window: factorio-in-kpp's build.kpp (a sparse clone of 170b8751 without
data\, scratch\resolver\fik; build\clib and build\debug emptied first, `kpp factorio --no-server`,
scratch\resolver\scripts\fikclean.py), which compiles 10 C and C++ libraries from libraries\ with
clang-cl (641 files: SDL, SDL_Mixer, curl, vorbis, opus, opusfile, RE2, imgui, open-vcdiff and the
native shims) and the game with its 9 converted libraries as kpp, and FASTBuild's
`FBuild.exe -clean -summary vs2022-Debugx64-factorio-run` in C:\Factorio\fastbuild (25 libraries,
862 objects; nothing else built with FASTBuild then):

| | total | C/C++ libraries | kpp |
|---|---|---|---|
| kpp base | 52.9, 34.9, 37.4 s | 34.7, 16.5, 18.3 s | 18.2, 18.4, 19.1 s |
| kpp step2 | 33.3, 33.1, 45.5 s | 17.0, 16.7, 24.3 s | 16.3, 16.4, 21.2 s |
| FASTBuild (C++, Debug) | 57.1 s (19 min 28 s of CPU), 82.4 s (25 min 16 s) | | |

The best rounds: kpp 33.1 s against FASTBuild 57.1 s here (and 50.5 s on kovarex's machine). Half
of kpp's time is the C libraries, compiled one library after another (project.cpp's buildLibrary
waits for each library's last file before the next starts, and the game's compile waits for all of
them). All 641 files in one pool, run beside the game's front end and codegen, would hide most of
that behind the game's own 16 s (not measured yet).

## A clean build, phase by phase, and what scales (2026-10-30, night)

A clean build of the game as run.cmd builds it, in a new process and a new output directory (no
object cache, a full link), on a frozen copy of the converted tree (C:\factorio-in-kpp d9080751),
master 089dcce5, the same work at every thread count (`--modules 64`):
scratch\resolver\clean.ps1 -Threads N. The -j 1 time is each phase's work.

| phase | -j 1 | -j 2 | -j 4 | -j 8 | -j 16 | -j 32 | speedup at 32 | efficiency |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| read, lex, imports (cached), parse, index | 1.77 s | 0.97 | 0.78 | 0.59 | 0.55 | 0.53 | 3.3x | 10% |
| resolve | 7.61 s | 4.04 | 2.18 | 1.33 | 1.27 | 1.31 | 5.8x | 18% |
| codegen | 23.36 s | 12.83 | 8.35 | 6.47 | 6.34 | 6.70 | 3.5x | 11% |
| clang -O0, 64 modules | 39.35 s | 19.84 | 10.47 | 5.86 | 4.89 | 4.60 | 8.6x | 27% |
| link (full) | 1.66 s | 1.64 | 1.65 | 1.64 | 1.59 | 1.66 | 1x | serial |
| wall | 74.3 s | 40.0 | 23.8 | 16.3 | 15.1 | 15.2 | 4.9x | |

The same on master 18cb68ba (a template's own walk a task of its own, ab2fcefa; dependent calls left
to the instances, 18cb68ba), -j 32 twice:

| phase | -j 1 | -j 2 | -j 4 | -j 8 | -j 16 | -j 32 | speedup at 32 | efficiency |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| read, lex, imports (cached), parse, index | 1.93 s | 1.18 | 0.76 | 0.58 | 0.54 | 0.53 | 3.6x | 11% |
| resolve | 6.90 s | 3.66 | 2.00 | 1.13 | 0.76 | 0.69, 0.70 | 10x | 31% |
| codegen | 23.24 s | 12.93 | 8.20 | 6.46 | 6.24 | 6.62, 6.58 | 3.5x | 11% |
| clang -O0, 64 modules | 38.79 s | 19.86 | 10.43 | 6.01 | 4.78 | 4.59, 4.51 | 8.5x | 27% |
| link (full) | 1.60 s | 1.71 | 1.62 | 1.61 | 1.61 | 1.59, 1.60 | 1x | serial |
| wall | 72.9 s | 39.7 | 23.4 | 16.2 | 14.4 | 14.5, 14.5 | 5.0x | |

The same on master e8e7a858 (2026-10-31: member initializers' temporaries per member and large
destructions through the helper, bc010f0a; the codegen lock's final answers, b271e804; the instance
static_asserts once per build, 9da239ad; NameSet's shards, e8e7a858), each thread count twice
(scratch\resolver\paired.sh), the two runs within 2% of each other but for -j 1's link (1.54 and
2.01 s):

| phase | -j 1 | -j 2 | -j 4 | -j 8 | -j 16 | -j 32 | speedup at 32 | efficiency |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| read, lex, imports (cached), parse, index | 1.96 s | 1.20 | 0.78 | 0.60 | 0.54 | 0.55, 0.54 | 3.6x | 11% |
| resolve | 7.01 s | 3.75 | 1.98 | 1.19 | 0.80 | 0.70, 0.71 | 10x | 31% |
| codegen | 16.52 s | 10.16 | 6.45 | 4.66 | 4.10 | 4.03, 4.07 | 4.1x | 13% |
| clang -O0, 64 modules | 37.29 s | 19.21 | 10.11 | 5.61 | 3.76 | 3.48, 3.48 | 10.7x | 33% |
| link (full, link.exe incremental) | 1.54 s | 1.69 | 1.68 | 1.56 | 1.55 | 1.56, 1.56 | 1x | serial |
| wall | 64.7 s | 36.3 | 21.3 | 14.0 | 11.1 | 10.7, 10.7 | 6.0x | |

Against 18cb68ba at -j 32: codegen 6.6 -> 4.0 s, clang 4.55 -> 3.48 s (the largest module 35.5 ->
19.5 MB, 739 -> 671 MB of IR), wall 14.5 -> 10.7 s.

Resolve's critical path is still ValueToWidget.kpp, now its 480 plain functions' walks (0.63 s in
all, the two largest 0.11 and 0.06 s, the rest 20 ms or less; its templates are tasks and cheap):
every other file is done 0.31 s in (the C import's walk, 0.2 s, the next longest). Walking plain
functions as tasks too would take it to about 0.35 s, but the evaluator runs a plain function's own
nodes (there is no instance copy), so a static_assert could read a function whose walk runs on
another thread, the race f5787d23 removed for templates; that waits on the templates thread's
answer (it may already happen across files). *Tried once 0f9d932d removed that race:* plain
functions' walks in files over 100 KB as tasks too (those with a lambda in place). Every file is
then walked 0.29 s in, but the resolve still ends at about 0.67 s: its tail is the instance checks
the walks asked for, chains of small tasks (the last, an instance of `makeContainer`, takes 0.03 s
and ends 0.63 s in). Paired, 8 rounds interleaved, front end at -j 32: 0.686 to 0.717 s against
0.698 to 0.731 s, medians 0.693 and 0.716 s: 3%, not worth the concurrency; not landed. The next
lever in resolve is those chains (an instance check that needs another's result waits for it on
its own thread), not the files.

**Clang's largest module: one constructor, and a semantic bug under it (2026-10-30, night).**
Module 28, 37 MB, held `ControlSettings::ControlSettings(const PropertyTree&, KeyboardLayout)`:
25.9 MB of IR, 485,071 lines, 100,648 calls of `String::~String` in 96,730 cleanup pads, for 196
members initialized from default member initializers (`ControlInput toggleMenu{this, "...", ...}`).
Two causes, both in codegen:

- *Temporaries outlived their member's initializer.* `initializeMembers` destroyed the
  temporaries of all bases' and members' initializers at the end of the last one (980 of them on
  the normal path), where C++ makes each initializer a full-expression ([class.base.init] 7) whose
  temporaries die before the next member is built. A destructor with an effect ran out of order
  (spec classes/member_initializer_temporaries_die_per_member: master printed `built 1, built 2,
  ~Noisy 2, ~Noisy 1`), and every member's cleanup chain carried all earlier members' temporaries:
  the chains grew with the member's position, quadratically in all. Each base's and member's
  temporaries are now destroyed when its initializer is done.
- *A class without a destructor of its own was destroyed inline, member by member, wherever one
  was destroyed*: a `ControlInput` (strings in nested values) spelled out about 200 calls in each
  cleanup. A class whose destruction spells out more than 8 calls is now destroyed through its
  destructor helper (`@kpp.dtor.<class>`, already emitted once for the exception runtime); the
  helper's own body spells them out.

The constructor after both: 196 helper calls instead of 100,648 destructor calls. Clean builds,
paired, 2 rounds interleaved (master 0f9d932d and this): IR 739 -> 671 MB, the largest module 35.5
-> 19.5 MB (the median 10.3 -> 9.7 MB), codegen 6.97 and 6.79 s -> 5.71 and 5.63 s, clang 4.74 and
4.66 s -> 3.23 and 3.15 s, wall **15.13 and 14.89 s -> 12.32 and 12.07 s**. The determinism tests
at 1, 8 and 32 threads pass; the game's `--dump-data` checksums are the same as master's build's
(run from a scratch game directory, without test_mod). Of the game's constructors, 1,303 build
temporaries in their member initializers; in 753 such a member is followed by another (its
temporaries now die before the next is built), 383 have two or more (a probe in initializeMembers,
not landed).

**Codegen's scaling: one lock (2026-10-31).** Codegen emits level by level (the program's
functions, then the instantiations they asked for, 17 levels), each on all threads with a barrier
and a serial `collectNextLevel` (0.1 s each at most; 0.6 s in all); before and after the levels
there is little (0.15 s setup, 0.11 s finishing, module assembly 0.33 s on all threads). The levels
are all threads busy to the end (the first thread done 0.04 s before the last), so the time went
into what the threads do. A probe timing every acquisition of the shared recursive lock
(`sharedLock()`, SharedText's appends, NameSet's shards; not landed), -j 32, bc010f0a:

| | acquisitions | contended | waited (all threads) | held (outermost) |
|---|---:|---:|---:|---:|
| sharedLock | 1,304,481 | 579,560 | 102.8 s | about 2.7 s |
| SharedText (the same lock) | 125,711 | 25,985 | 4.2 s | |
| NameSet shards | 512,456 | 7,313 | 0.2 s | |

103 s of the threads' 172 s were waits on one lock held 2.7 s in all: a convoy of short holds, each
emitter's first use of a layout (structFor 342 k), a bit-field answer (173 k), needsDestruction
(119 k), constants (81 k), every definition added (242 k), each taken by 32 emitters in turn, since
each emitter caches what it learned for itself only. More threads, more first uses: 1.03 M
acquisitions at -j 8, 1.30 M at -j 32. *Landed (b271e804):* answers that are final once given
(complete layouts, sizes, needsDestruction, bit-fields, laid-out closures) are published in sharded
maps wherever an emitter already caches them as final and looked up there first; a member without a
width needs no bit-field lookup; thread_local inits and malloc's declaration are remembered per
emitter; definitions, constants and each SharedText have locks of their own. 338 k acquisitions,
45 s waited. An answer is published only by an emitter that holds the shared lock once: the first
try published from any depth, and buildStruct marks a layout complete before it makes its vtables,
so a layout published from inside its own build gave another emitter no vtable slot and a virtual
call became a direct one (`OutStream::writeBytes` unresolved in about 2% of the spec snippets'
builds under load, never in the game's IR hashes). The gate's spec run found it;
`tests\concurrency.ps1` (run_tests: six programs 160 times each at -j 32, 16 at once, against their
-j 1 IR, 14 s) catches it in every program. Paired clean builds, interleaved (bc010f0a and b271e804): codegen at -j 32 5.70 and
5.75 s -> 4.34 and 4.31 s (wall 12.27 and 12.23 -> 10.91 and 10.91 s), -j 16 5.36 -> 4.48 s, -j 8 5.57 -> 5.15 s;
the IR byte-identical at 1, 8, 16 and 32 threads. What is left: the lock is still held about 2 s
of the 3.6 s of levels, mostly building layouts the first time (structFor's 52 k, 0.9 s held), so a
layout per class under a lock (or a once-flag) of its own is the next step, a design change in the
codegen thread's layout code; and the threads' busy time at -j 32, waits taken out, is still over twice
the levels' time at -j 1 (16 cores' SMT, the allocator), which a per-thread arena would show.

**The lock, measured further: what does not help, and what did (2026-10-31).** Three changes
to the lock itself, each the IR the same and concurrency.ps1 green, *none landed*:
- a layout published once *ready* (its vtables made; a flag set at the end of buildStruct) instead
  of only at lock depth 1: structFor's acquisitions 77 k -> 53 k (the depth rule left every layout
  first seen inside another lock unpublished, so all 32 emitters looked it up);
- a spinning recursive lock in place of std::recursive_mutex (the holds average 5 us, a contended
  acquisition waited 470 us: a queue of 31, each handoff a wakeup);
- definitions added to a per-emitter list, taken between levels (the definitions mutex was 12.8% of
  the samples at -j 32).
Paired, 8 rounds interleaved at -j 32 on a machine other threads were loading: codegen minimum 4.57
s (master) against 4.53 s (all three), medians 5.67 and 5.13 s. Nothing on a quiet machine; the
lock is held about 1.6 s of 3.5 s, and handoffs only add to it under load.

So the time was looked for elsewhere, with a sampling probe (not landed: a thread suspends each
emitter every millisecond and unwinds its stack, symbolised from a PDB build; ETW needs an elevated
shell). At -j 1, 3,097 samples over the 18 s of work: the heap 19.7% inclusive (operator new), the
resolver's walker re-typing instance bodies for codegen about 22% (Walker::walkExpr/walkDecl,
declaredTypeOf, typeFunctionFor), TypeTable::intern 8.6%, and two that were plain waste:

- *NameSet's shards* (the names declared, the instantiations requested): a name's shard was
  hash % 64 and the shard's unordered_set buckets by the same hash's low bits, so a shard's names
  fell into one bucket in 64 and every claim walked a chain of long names alike in their prefixes:
  11.7% self time in the hash table. FinalAnswers had copied it. *Landed (e8e7a858):* the shard by
  the hash's top bits. Codegen at -j 1 17.97 -> 16.33 s, at -j 32 4.14 to 4.18 -> 3.99 to 4.00 s.
- *checkInstanceStaticAsserts* ran three times per build, serially, after codegen's last level and
  before clang: 0.17, 0.16 and 0.19 s, each walking all 544 k interned types for the 77 k class
  instances and checking all of them again. *Landed (9da239ad):* the type table lists its class
  instances as they are made, and the calls of one build go on from where the last stopped (codegen
  hands how far it checked to checkerErrors; the compile server's checks of a kept program still
  check all). 0.033 + 0 + 0 s; wall minimum 10.96 -> 10.70 s.

Layouts under the global lock are 1.1% of the samples at -j 1 (structFor's own time; buildStruct is
not in the top 45): building them under locks of their own would shorten the holds at -j 32, but
most of what is left there is the work growing with the threads (the busy time, waits taken out,
1.5 times -j 1's at -j 8 and 3.1 times at -j 32), the heap and the resolver's walks being the
largest parts of it.

Where codegen enters the resolver (the sampling probe at 1 ms, 22,142 samples at -j 1, by the
outermost GlobalScope call under an Emitter frame): about half of codegen's work. callFunction ->
retypeFor 10.7%, instanceBody 15.2% (emitFunction 6.1, trivialDefinition 5.7, callFunction 3.4:
the instances only codegen asks for, typed when it does), emitFunction -> privateInstance 6.1%,
typeOfDeclIn about 9% (signatureOf, emitFunction, callFunction, computeFunctionName), foldConst ->
evaluate 1.9%, findConstructor -> chooseOverload 1.6%. retypeFor is a pack expansion re-typing the
whole function once per element and once more to restore the whole packs (a probe): 20,494 element
retypes 0.50 s, 18,674 restores 0.39 s, 832 elements with the same types as the one before 0.01 s;
typing only the pattern would save at most those 0.9 s of -j 1's 16.5 s, a few hundredths at -j 32.
None of these is a lever at -j 32 alone: what grows there is every part's time with the threads.

**The link: link.exe stays (2026-10-31).** The game's 64 objects of one clean build, each variant
the build's own response file with its link flags replaced, 3 or 4 rounds, minimum (median), in
seconds (scratch\resolver\linkm.py):

| link | plain objects | with --debug-info | exe, PDB |
|---|---:|---:|---|
| link.exe `/INCREMENTAL /OPT:NOREF /DEBUG`, full (run.cmd's first link) | 1.58 (1.77) | 1.84 (2.04) | 109 MB, 136 MB |
| the same, relinking after one object changed | **0.41** (0.43) | **0.52** (0.54) | |
| link.exe `/OPT:REF /OPT:NOICF /DEBUG` | 1.85 (2.01) | 2.18 (2.61) | 76 MB, 74 MB |
| link.exe `/DEBUG:FASTLINK`, incremental | 1.64 (2.38) | | |
| lld `/OPT:REF /OPT:NOICF /DEBUG` (`/DEBUG:GHASH` the same) | 10.22 (11.85) | 11.94 (12.05) | 76 MB, **795 MB** |
| link.exe `/OPT:REF /OPT:NOICF`, no PDB | 1.50 (1.81) | | 76 MB |
| lld `/OPT:REF /OPT:NOICF`, no PDB | **0.76** (0.77) | 0.84 | 76 MB |

lld's PDB holds 638 MB of type records against link.exe's 4 MB (llvm-pdbutil): it merges the
Factorio libraries' types (factorio.lib alone is 770 MB), so any link with a PDB, the one the crash
report names frames from, stays link.exe, and the incremental relink is the edit loop's. lld wins
only without a PDB, which no game build links (run.cmd passes `/DEBUG`; the release build is lld
already, ThinLTO); a small program's link is 0.1 s with either. Nothing changed, so the game and its
crash report are as before. (--debug-info costs about 2 s of a clean build at -j 32, two runs each on
a quiet machine: codegen 4.06 and 4.11 -> 4.73 and 4.78 s, clang 3.43 and 3.40 -> 4.48 and 4.41 s,
the link 1.56 and 1.58 -> 1.80 and 1.87 s, 681 -> 1,022 MB of IR. A first measurement, 13.3 s of
codegen, was taken while other threads loaded the machine.)

**Resolve's tail is contention, not chains: the type table's locks (2026-10-31).** A timeline of
resolveAll (every file and queued task with who queued it, temporary) on the frozen tree, front end
alone at -j 32: all 32 workers are busy until about 0.70 s, then one file's walk (ValueToWidget)
runs alone for about 90 ms; a queued task waits 170 ms for a worker on average, and the queue
chains (a task queuing the next) are 15 deep at most, short and few. The work grows with the
threads instead, the workers' busy time summed: 7.8 s at -j 1, 9.0 at 4, 10.6 at 8, 15.6 at 16,
21.8 at 32 (2.0x at 16, before any core runs two threads). A sampling profiler over the workers
(temporary; scratch\resolver\sampler.cpp) named it: at -j 32, 18% of all samples, a quarter of the
working ones, wait in `TypeTable::intern`'s shard locks (0% at -j 1), then `claimInstance` 3%,
`recordInstanceSubst` 2%. Every intern took its shard's lock, the shared acquire writing the lock's
cache line, and a new type's exclusive one stopping the shard's readers. *Landed:* a thread's
direct-mapped cache of the types it interned (16,384 slots of table id, hash and type, 384 KB) in
front of the shards: a hit takes no lock (a type never changes or goes while its table lives).
Paired, the front end alone (scratch\resolver\fe2.cmd), 6 rounds interleaved on a quiet machine,
resolve at -j 32: master 0.755 to 0.851 s, median 0.773 s -> **0.662 to 0.703 s, median 0.674 s**
(-13%); at -j 1, 3 rounds: 7.54 to 7.68 s -> 7.21 to 7.22 s (-5%). Tried and not kept: 256 type
shards picked by the top bits with a 65,536-slot cache, 0.725 s (1.5 MB a thread: worse than
16,384 slots, the same as 4,096 at 0.674 s); 256 shards for the instance records and their
substitutions on top of the cache, 0.660 s, within the noise. The number of distinct types varies
at -j 32 with or without the cache (384,338, 384,341 or 384,342 in master's own runs; always
384,338 at -j 1): a few types are interned only in some interleavings (not looked into yet; the
report and the IR are the same).

**The debug edit loop through the server, phase by phase (2026-10-31).** A frozen conversion of
4c178a5b915 (scratch\resolver\ftree), the game as run.cmd builds it through one server, -j 32, a quiet
machine (scratch\resolver\ed.sh: thread H's two edits, each and its undo). The server's log now gives
its own phases (`incremental: read the sources, parse the changes, walks and checks again, lexed
again for the report`) and names why codegen runs in full.
- The leaf edit (a string in `AnimationBank::getAnimation`): 1.66 to 1.79 s. Reading the sources
  0.08 s, parsing the change 0.03, walks and checks 0.09 to 0.10 (walksReading 0.01 of it), lexing
  again for the report 0.07; codegen 0.21 to 0.25 (5 functions, 1 module assembled again), clang
  0.51 to 0.53 (that module), the link 0.44; about 0.3 s more in the client and the reports.
- The wide edit (`MapPosition::operator+`'s operands swapped): 6.6 to 6.8 s, of which codegen in full
  4.1 to 4.7 s: `TransportBelt::itemPositionFunctions`, a global initialized with a table of lambdas
  that use the operator, read the edited function, and codegen cannot emit a global's initializer
  again (the codegen thread's: it would make the wide edit about 2.5 s; *landed since*, 1.90 to 1.94 s:
  "The debug edit loop: a global's constructor emitted again" above). The walks and checks were
  0.93 s of it: invalidateReaders built a map of every declared type's readers whether or not one
  needed following (0.45 s), and it and walksReading scanned every unit's recorded names and uses
  (some 20 million) on one thread. Now the map is made only when followed, no name is scanned when
  none changed, and the scans run on all threads, joined in shard order: invalidateReaders 0.79 to
  0.90 -> 0.04 s, walksReading 0.12 to 0.18 -> 0.01 s (every edit), the wide edit's walks and checks
  0.93 -> 0.13 s.
- Found on the way: a member function's body edit took every lookup of its name by name alone (a
  namespace's) for a reader, so a global calling a free `operator+` (the C headers'
  `D3D10_MESSAGE_CATEGORY`) or a free `area` made the edit of `Shape::area()` generate the program in
  full. A lookup by name alone never reaches a member (its callers look it up in its class); a
  friend defined in its class, found by ADL, still counts.

**Clang behind module assembly: nothing to pipeline; the largest module first, 0.2 s (2026-10-31).**
Codegen's module assembly and clang's 64 modules on one clock (a probe, not landed; clean build of
the frozen tree at -j 32, scratch\resolver\pp1.py and ppan.py): assembly takes 0.51 s on all
threads, clang starts 1 ms after codegen returns, and the phase ends 4.39 s after assembly began.
Started as each module is assembled (simulated with each module's measured clang time, 32 at a
time) it would end 0.005 s sooner: the modules are assembled in 0.1 to 0.25 s and the threads are
busy assembling meanwhile. Not built. What ends the phase is the order: clang takes the modules by
index, and the largest (module 39, 21 MB of IR, 2.67 s of clang) waits for a free thread in the
second wave and starts 1.7 s in. Taken largest first (by text size; simulated 0.39 s sooner), 11
rounds paired on a loaded machine (scratch\resolver\paired.sh, IR the same `f9651b8f`), clang
3.22 to 11.1 s, median **3.49 s**, against master's 3.54 to 4.88 s, median 3.69 s: about 0.2 s of
a clean build's 11 to 12. The change (scratch\resolver\lpt.diff: main.cpp's parallelFor over the
modules sorted by size) is the driver's, not landed: under the 0.3 s asked for.

(The function-instance checks' CPU, which the instantiate line reports, grows from 5.3 s at -j 1
to 14.6 s at -j 32 while their wall time stays: contention.) Resolve and codegen stop scaling at 8
threads; clang is the one phase still gaining. Why, phase by phase (as measured on 089dcce5):

- **Resolve: one file is the critical path.** Every file but one is done 0.40 s into the resolve;
  `ValueToWidget.kpp` (728 KB) is walked from 0.05 to 1.32 s, the whole phase (a per-file timeline,
  temporary). Its time is not its instances (none is checked inline) but 18 template functions'
  own generic walks, 50 to 100 ms each, and in them 52 overload resolutions of
  `ValueToWidget::make(*value)` against an overload set of 455 `make`s, 5 to 95 ms each, 1.21 s in
  all (timed around `pickOverload`, temporary): the argument's type is no template parameter the
  walk knows to be dependent, so every candidate, templates deduced, is ranked. *Landed since:* a
  template function's own walk is a task for any free worker (`Impl::DeclWalk`), its statistics
  added to its file's once the workers are done. The first try was not sound: the evaluator ran
  template nodes whose generic walk was still running elsewhere (the templates thread's f5787d23
  runs instances' copies instead), and a signature typed by its walk (`async`'s
  `-> Future<decltype(callable())>`, read by the other `async`'s walk) made the statistics depend on
  the order (2 of 40 runs). A function whose signature has a decltype or a deduced auto is walked
  in place. Checked: the game's report, `--why` and the unresolved names included, the same as
  before in 8 runs; the 64 modules byte-identical; the determinism tests at 1, 8 and 32 threads;
  the spec suite three times at `--jobs 32`; 60 runs of the edit test's program. Paired clean
  builds (master f5787d23 and this, interleaved, 2 rounds): resolve 1.38 and 1.55 s -> **0.89 and
  0.83 s**, wall 16.28 and 15.96 s -> 15.31 and 15.47 s; the front end alone, 8 runs, 0.83 to
  0.88 s against 1.35 s.
- **Codegen** does 23.4 s of work and is no faster than 6.3 s from 8 threads on: serialised on
  its shared lock (above: 4.3 s at -j 32 since b271e804).
- **Clang** is bounded by its largest module: module 28, 37 MB of the 739 (the median is 10.8 MB),
  takes 2.92 s alone and about 4.5 s among 32 others (a median module 0.51 s). Starting the largest
  modules first (measured, 4 rounds interleaved: 4.54 to 4.66 s against 4.61 to 4.71 s) changes
  nothing: it starts in the first wave already.
- **The link**, full, 1.66 s; the edit loop's incremental relink is 0.5 s.

**The levers, by size** (the endgame is 4 to 7.5 s for a debug clean build):

| lever | today at -j 32 | estimate | owner |
|---|---:|---:|---|
| codegen scaling past 8 threads (23 s of work; 16.5 s since e8e7a858) | 6.7 s (4.0 s on e8e7a858) | 1.5 to 2.5 s | the heap and the resolver's walks for codegen (below), then layouts under locks of their own |
| clang: modules of balanced size (split module 28's content; more, smaller modules) | 4.6 s | 1.5 to 2 s | codegen thread |
| resolve: the dependent overload resolutions in ValueToWidget's generic walks | 1.31 s | 0.4 s (next: LuaHelper.kpp, 0.29 s) | templates thread |
| the link: link.exe's incremental first link (lld writes a 795 MB PDB in 10 s, measured below) | 1.6 s | none found | |
| the front end before resolve (index's out-of-line attach, 0.16 s serial) | 0.53 s | 0.4 s | resolver thread |

Together about 4.5 to 6 s, in the endgame's range. The resolver thread's own share is small (the
front end before resolve); its resolve lever is the templates thread's overload code.

The whole game is built the way `programs\factorio\run.cmd` builds it, from a frozen copy of the
converted tree: imports, front end, codegen into 64 modules, clang -O0 per module, and the link
(MSVC link.exe through clang, with `/DEBUG /MAP` for the crash report's names, `/OPT:REF`). The
machine was shared with other threads' builds the whole time (60 to 100% busy before most runs),
so every number is a range over runs and the best of them is the closest to an idle machine.
Master between aecd79b and c088f0d. Wall time is from start to process exit.

| | clean (no objects) | no change | one-line edit, leaf body | one-line edit, widely used inline function | layout of a widely used class |
|---|---:|---:|---:|---:|---:|
| wall | 24 to 36 s | 17 to 22 s | 18 to 20 s | 19 to 29 s | 25 to 32 s |
| read + imports + parse + index | 0.4 to 0.8 s | 0.4 to 0.6 s | same | same | same |
| resolve | 1.3 to 2.3 s | 1.3 to 2.1 s | same | same | same |
| codegen | 11 to 16 s | 11 to 15 s | 11 to 12 s | 12 to 16 s | 11 to 13 s |
| clang -O0 (modules compiled) | 8 to 10 s (64) | 0.1 s (0) | 0.9 s (1 or 2) | 1.3 to 3.3 s (1) | 8 to 10 s (64) |
| link | 3.4 to 6.4 s | 3.4 to 3.7 s | 3.5 to 4.4 s | 3.4 to 6.9 s | 3.8 to 6.4 s |

The edits: a statement added to `BuildEntityAchievement::setup`, the operands of
`MapPosition::operator+` swapped, a field added to `Entity`. The C++ build: 62 s clean, 16 s for
an ordinary one-line edit, 55 s for one in a header the PCH includes.

Until c088f0d no rebuild reused a single object: the IR named local classes and some struct types
by the order they were reached, so every module's text changed from run to run ("0 unchanged");
the codegen thread fixed that (408a881, 9102b77, c088f0d), and now the no-change rebuild compiles
nothing and an edit compiles only the modules whose text changed. What an edit costs now is the
front end and codegen run again in full (13 to 17 s) plus the link; the endgame (2.5 to 4.5 s for a
one-line edit) needs both of them to stop being proportional to the program:

- **Codegen, 11 to 16 s**, measured inside with temporary timers: about 7 s emitting functions on
  all threads, 0.4 s finishing, **4.5 s assembling the 64 module texts on one thread**, and about
  3 s freeing its own state before it returns. Single-threaded (`--codegen-threads 1`) it is 23 s,
  so the parallel part scales only 1.7x so far.
- **The IR is 1.75 GB in 64 modules against 0.6 GB in one**, and **843 MB of the 1.75 GB are
  destructor helpers** (`kpp.dtor.*`): 2,598 distinct helpers defined 170 k times, in every module
  that destroys such an object (13 MB in the one-module build). Defined once in a home module, as
  instantiations are, the IR roughly halves, and with it clang's work and the serial assembly.
- **One function is a quarter of clang's critical path.**
  `ControlSettings::ControlSettings(const PropertyTree&, KeyboardLayout)` is 875 k lines of IR with
  482 k calls of `String::~String`: every cleanup path destroys again every member built before it,
  so the cleanups grow with the square of the members. Its module is 95 MB (the median module is
  24 MB) and takes clang 7.5 s alone, most of the clean build's 8 to 10 s of clang. Chained cleanups
  (each landing pad continuing into the previous one's) make it linear. (Reported to the codegen
  thread with the two items above.)
- **clang per module:** a median module (24 MB) compiles in 1.3 to 1.6 s at -O0 on a loaded
  machine. That is the floor of an edit's compile with 64 modules; smaller modules (256, once the
  destructor helpers are no longer copied into each) would put it near 0.3 to 0.4 s.
- **The link, 3.4 to 6.9 s,** is the largest single item of an edit once the rest is incremental.
  The same objects linked four ways on the loaded machine: link.exe as today 9.8 to 13.1 s,
  link.exe without `/DEBUG /MAP` 6.0 to 8.5 s, lld without them 2.4 to 4.8 s, lld with `/DEBUG`
  15.7 to 21.4 s. An incremental link (link.exe `/INCREMENTAL`, which `/OPT:REF` rules out) is the
  next thing to measure for the edit loop; the names the crash report needs could come from the
  map file alone. (Done: an incremental relink is 0.5 to 0.6 s with the PDB, "The link in the edit
  loop" below.)
- **Process exit freed everything for about 5 s** after the link: aecd79b ends the process without
  freeing (paired, three alternating runs: last output line to exit 4.6, 5.3, 4.8 s -> 0.3 s each;
  wall median 30.3 -> 26.8 s). Codegen's own 3 s of freeing inside `generate` is the same fix there.
- **Imports, 0.65 to 1.4 s before:** reading the cached import and checking the headers' stamps
  took 0.02 s; lexing its 10 MB on one thread 0.3 to 0.6 s (34 MB/s: 119 k distinct identifiers to
  intern); parsing 0.07 s. ecca9df lexes it in 256 KB pieces on all threads (tokens identical to
  one lex: 1,287,194 tokens, 0 mismatches): imports **0.66 to 0.72 s -> 0.16 to 0.22 s**, four
  paired runs. What is left: the parse of the import, 0.07 s on one thread, and the pieces'
  interning.

Memory: the front end peaks at 1.6 GB of working set, front end and one-module codegen at 2.0 GB,
so a process that keeps all of it between builds fits easily.

## Design: inlining trivial functions in kpp (proposed 2026-10-29, for the coordinator's OK)

**Why.** A debug build compiles its 64 modules at -O0, where clang inlines only `alwaysinline`
functions and only within a module. A template instance lands in the module its name hashes to,
a plain function in its file's module, so nearly every call to a library accessor crosses
modules and stays a call. Reading through a UniquePtr costs 2.5 to 2.7 times a raw pointer in a
debug build: with `[[forceinline]]` it was still 2.60x, and only
`--modules 1` brought it down to 1.20x. The same holds for every small accessor. In the game's IR,
249,485 of its 2,166,822 call sites (11.5%) call a trivial function: one basic block of at most
12 instructions and no call (`python compiler/bench/trivial_calls.py headline.ll`, master 819c0fb).
The most called are `forward` 19,771 and `move` 16,574, the two owners' `operator->` 9,931 and
8,983, Vector's `end`/`begin` 5,577/5,343, `[]` 3,993 and `size` 3,861, and the NamedBool and ID
constructors 5,577 and 5,184. design.md section 2 chose this fix on 2026-10-28 as option (4):
kpp inlines them itself when it emits IR. ThinLTO, option (1), already serves release builds.

**What qualifies.** It is decided once per function instance, from its typed body, and cached in
the shared state. The decision depends on nothing but the body, so the IR stays deterministic.
- `move` and `forward` always: they are identity casts, a pointer in and the same pointer out.
  codegen already does that in one narrow case. Step 1 makes it every call.
- A direct call: no virtual dispatch, no function pointer. The callee is not `[[noinline]]`, not
  imported from C, not variadic, and not on the current inlining stack (depth at most 3).
- Its parameters are scalars, pointers or references, and so is its result, or it returns void.
  A class by value needs a copy and a destruction, and a class result needs the caller's slot.
- Its body is one statement, `return E;` or `E;`, with no locals.
- E holds only these: parameters, `this`, fields reached from them (`this->items`,
  `this->p->x`), constants, built-in operators on scalars and pointers, built-in subscripts,
  scalar and pointer casts, and calls to functions that qualify themselves. It holds no
  overloaded operator that does not qualify, no temporary that needs destroying, and nothing
  that can throw.
- Step 3 adds constructors whose body is empty and whose member initializers copy parameters or
  constants into scalar members, of a class with no base or member that needs constructing
  (NamedBool, ID).

**Where.** In codegen's callFunction, which every direct call goes through, before the call is
emitted. The callee's expression is emitted in the caller as its default arguments are emitted
today: under the callee's template arguments and class (ArgsScope, currentClassTy), and with its
names looked up in the callee's own context (typingContext). The arguments are evaluated first,
in order, exactly once, then bound to the parameters as values, a reference parameter as its
address. `this` is bound to the object's address, adjusted to the declaring base as for a call.
No alloca and no store are needed, since a parameter that qualifies is only read. The callee's
function is still emitted when its address is taken or a call to it does not inline. A
`--no-inline` switch keeps every call, for comparisons and to bisect a suspected miscompile.

**With `--release` (ThinLTO).** LLVM inlines these anyway, importing across modules. kpp's
expansion comes before LLVM in both builds, so the IR has one shape and there is one code path.
LLVM has less to import and inline, which should cost a little less link time; run time should
be the same within noise. Both are measured below.

**With debug information (Visual Studio, later).** No debug information is emitted today, since
the PDB carries function names only, so an inlined accessor drops out of a crash stack, as it
does in a release build. When kpp emits line information, the instructions of an inlined body
carry the callee's own locations, with an `inlinedAt` pointing at the call: the DILocation
chain LLVM's inliner writes. The PDB then gets S_INLINESITE records, which Visual Studio shows
as a frame of the trivial function. Stepping into the call enters the accessor's line, and the
call stack and the locals window show it, as for MSVC's own inlined code. The inlining keeps
the callee's nodes for this, the same nodes that give an error inside an inlined body the
callee's line. `--no-inline` remains for a build that wants real calls in the debugger.

**How to measure each step** (A/B against a base built at the same master):
1. Static: trivial_calls.py on the headline's IR. Its 249,485 call sites should fall by those the
   rule accepts, and the IR bytes and the function count are reported next to them.
2. A micro-benchmark: `compiler/bench/uniqueptr/deref.kpp` in a debug build. The read is 2.5 to
   2.7x a raw pointer today and should come close to the 1.2x of `--modules 1`.
3. Containers: `compiler/bench/stdlib/run.cmd` in debug and release builds, against std
   (stdlib-performance.md's table).
4. Compile time: the headline's codegen seconds and wall time, and the release link. Inlining
   adds work at call sites, and the emitted functions do not get fewer.
5. The game: a menu simulation's update time in a debug build,
   `factorio.exe --benchmark <data/base/menu-simulations/X.zip> --benchmark-ticks N`, with and
   without `--no-inline`.
6. Correctness:
   - a spec of inlined accessors (argument order and side effects, reference parameters, `this`
     through a second base, a call that does not inline next to one that does);
   - the spec suite and the determinism check;
   - `--dump-data` still gives the C++ checksums.

**Order.** Step 1 is `move` and `forward` (over 44,000 call sites with all their instances, which then go too).
Step 2 is one-expression getters and setters. Step 3 is trivial constructors. Each lands
measured. Codegen owns callFunction, so the work is codegen's or done with its review.

**Measured** on one converted tree with the commands above, each step against a base built at
its merge-base (the steps before it) and against `--no-inline`; game builds and benchmark runs
interleaved between the builds compared, since the machine is shared.
- Step 2 (1f2c533), against `--no-inline`: deref.kpp's read 1.17x a raw pointer in a debug build
  (3.02x), the debug containers up to 0.76x, 32,474 fewer functions, the headline's codegen 5.5 s
  (7.3 s), the game's build within noise, the menu simulation's fastest tick 0.33 to 0.38 ms
  (0.46 to 0.51 ms).
- Step 3, against step 2 (base e4c218a): the headline inlines 41,331 constructor calls of 6,260
  constructors (ID<QualityPrototype> 1,553, MapTick 1,317, ID<ItemPrototype> 658, Vector2 578,
  agui::GuiDirection 532); 6,390 constructors are no longer emitted (246,491 -> 240,101
  functions; 278,965 with `--no-inline`), and 5,633 calls left the cleanup pads of the invokes the
  inlined calls were. The IR grows 553.6 -> 556.4 MB. Call sites to a trivial function
  (trivial_calls.py) 89,969 -> 65,138 (249,602 with `--no-inline`). Debug containers, interleaved
  best of 7 against step 2: vector.push int 0.93x, string.find char 0.77x, hash.int insert 0.95x,
  fasthash.String lookup 0.95x, the rest within 2% except string.concat 1.07x, whose IR did not
  change (code placement); release within 2%; deref.kpp unchanged (1.29x against 1.27x). Game
  builds, two interleaved rounds: codegen 6.81 and 6.65 s against 6.71 and 6.78 s (7.27 and
  7.42 s with `--no-inline`), clang -O0 4.63 s against 4.53 s in the quiet round; the link (3.7 to
  12.5 s) varied with the game directory more than with the compiler. The menu simulation
  (train-junction, 300 ticks, three runs of each build) stayed within its run-to-run noise
  (average 0.70 to 0.90 ms for all three). `--no-inline`'s IR is the base's byte for byte,
  `--dump-data` gives the C++ checksums, and the unit tests package builds with the same 56 errors.

## Design: the persistent compiler (approved 2026-10-29; step 1 landed)

Goal: a one-line edit costs what the edit touches, not what the program is, with output
byte-identical to a clean build of the same sources. Today's edit costs 13 to 17 s of front end
and codegen before clang and the link; the target is under 0.2 s for an edit inside a function
body, so that clang's one module and the link are what is left.

**The process.** `kpp` with the same arguments as today becomes a thin client: it finds a server
for this (kpp binary, working directory, arguments) by a named pipe whose name is a hash of the
three, starts one (`kpp --serve ...`, detached) if there is none, sends the request and streams
back stdout, stderr and the exit code. `--no-server` builds in-process as today. The server holds
everything a build makes: files (text, tokens, syntax trees), the symbol table, the global index,
the resolved program (types on the nodes, bound declarations, class and function instances),
codegen's per-function results, the module texts and their hashes. It exits after an idle hour,
when its binary changes, or on `kpp --stop-server`. Anything the server cannot handle
incrementally (a new or removed file, a changed option, stdlib or C headers changed, an error it
did not expect) is a full rebuild inside the server, which is never slower than today.

**What changed.** Each build stats every input (4,134 files: a few milliseconds; a directory
watcher later) and re-reads files whose size or time changed; a file whose content hash is
unchanged is unchanged. A changed file is lexed and parsed again (under 1 ms for a typical file),
and its new tree is compared with the old one declaration by declaration, by a hash of each
declaration's tokens with its body's tokens hashed apart. Every change is one of two kinds:

- **Body-only:** only the bodies of functions changed, and none of those bodies can change
  anything outside itself: not a template or a member of one, not a function whose return type is
  deduced, not constexpr/consteval, no local class whose name escapes. This is the common edit,
  and the fast path.
- **Interface:** anything else (a signature, a class's members or bases, a template's body, a
  global's initializer, a new or removed declaration, a using).

**The fast path.** The new body's subtree is moved into the existing FunctionDecl, so every
pointer the rest of the program holds (to the declaration, its parameters, its class) stays
valid; the tokens after the edit shift by a known count and offset, and one walk over that
file's tree moves their indices (the tree of one file: microseconds). Then:

1. The resolver checks that one body again (the walk of one function in its file's scope; the
   per-file state it needs, usings and the file's scopes, is kept), which claims any new
   instances as today; the instance tasks run as in a clean build.
2. Instances nobody requests any more are dropped: each request is recorded with its requester
   (body or instance), and after the check the instances are marked from the program's own
   functions; what is not reached is out of the program, as it would not exist in a clean build.
3. Codegen emits that function again, and the functions of the new instances. Each function's
   result is kept: its IR text, the functions and globals it asked for, the layouts it used. The
   set of functions emitted is the closure of the requests from the program's functions, so it
   is recomputed from the kept request lists without emitting anything else.
4. The module of each changed function is assembled again from the kept texts (one module, not
   64, and never on one thread for all), hashed, compiled by clang if its hash changed, linked.

Expected for a leaf body edit: stat and re-parse 0.01 s, check 0.01 s, emit and assemble one
module 0.05 to 0.1 s, then clang on one module (0.3 to 1.5 s by module size) and the link.

**Interface changes.** The resolver records, per function body and per instance, what it looked
up: each name as (scope, identifier), including the scopes that came up empty (a new declaration
of that name could change the result, and with order-independent symbols it can come from any
file), the classes whose members it searched, and the declarations whose definitions it used
(a class's layout facts, a template's body, a deduced return type, a constant's value). Codegen
records the layouts each function used. A changed declaration invalidates what recorded it or
its name; invalidated bodies are checked again and invalidated instances rebuilt, transitively,
and then everything continues as on the fast path. Declarations themselves change identity only
when their file's declaration list changes; then that file is indexed again (its entries
removed from the global index, the new ones inserted) and everything that recorded a name it
declares or declared is checked again. A changed class layout invalidates every function that
used it, so the layout edit above is close to a clean build in codegen and clang (C++: 55 s);
that is expected, and the target there is a clean build's speed, not the fast path's.

**Correctness, checked rather than trusted.**
- Every incremental build can be checked against a clean one: `--verify-incremental` builds
  clean in the same server after the incremental build and compares stdout, stderr and every
  module's IR byte for byte, reporting the first difference.
- A new test (tests/incremental.ps1, in run_tests) applies a fixed series of edits to the test
  programs, and when present to the headline tree (body edits in 50 functions chosen by a fixed
  seed, a signature change, a new overload in another file, a field added to a class, a file
  added and removed), each through the server and with `--verify-incremental`.
- The determinism check stays as it is: the clean output does not depend on threads or timing,
  and the incremental output must equal it.

**Order of work**, each step landed and measured on its own:

1. The server and client, with a full rebuild for every request. No speed gained yet, except the
   process start and the C import kept in memory; it fixes the protocol, the server's lifetime,
   and `--verify-incremental` (trivially true at this step).
2. Recording the dependencies (resolver lookups, instance requesters, codegen's per-function
   results). Measured: the cost to a clean build, which must stay within a few percent.
3. The fast path for body-only edits, with the incremental test's body edits.
4. Interface edits through the recorded dependencies, starting with the cheap and common ones
   (a new overload, a changed signature), the rest still a full rebuild in the server.
5. Parallel module assembly and smaller modules (with codegen), and an incremental link.

**Decided (review, 2026-10-29).** The server is opt-in (`--server`) until interface edits work
(step 4); the client starts a server itself, which exits after an idle hour. Anything the server
cannot prove local is a full rebuild inside it, `--verify-incremental` must be byte-identical to
a clean build, the incremental test covers at least a body, a signature and a layout edit and a
new file, and a server never builds with state from another kpp binary, stdlib, flags or input
set (they are in its key, or hashed and checked per build).

### The compile server: protocol (step 1, as built)

- `kpp --server ARGS` is a client; `kpp ARGS` without it builds in its own process as before.
  `kpp --stop-server ARGS` stops the server of ARGS; `kpp --stop-all-servers` (`kpp
  --stop-all-servers`, in a project's directory too) stops every server of this user, of any
  arguments and any kpp: each runs from its `%TEMP%\kpp-server\kpp-server-KEY.exe` (named so in a process list; KEY.exe before 2026-11-17), which it finds them by.
- **Key:** FNV-1a of kpp's version and commit (`kpp --version`'s), the kpp binary's path, size and write time, the working directory
  (lowercased) and the arguments, all but `--msvc-diagnostics` and `--verify-incremental`. The
  server writes each diagnostic's place marked (`\1path:line[\2column]\3`), and the client prints
  it as its own `--msvc-diagnostics` asks (renderDiagnostics, source.hpp): kept errors and a
  replayed build's output serve Visual Studio's builds and a terminal's alike. Errors sort as a
  build without a server writes them (plainDiagnostic). One server per key, on the named pipe
  `\\.\pipe\kpp-server-KEY` (one instance, local clients only). Another binary, directory or
  argument list is another server, so a server never serves a build it did not start for; the
  files' contents and the stdlib are read again on every build at step 1, and from step 3 on are
  checked by hash on every build. The version and commit are there since 2026-11-21 (kovarex: Visual Studio's
  builds of a newly installed kpp kept reaching the old kpp's server, which did not know qualifiednameof, until he
  ended it by hand): no client reaches another kpp's server whatever the two files' stamps are, and the installer
  stops every compile server and language server its kpp.exe started before it replaces the files
  (tools/release/kpp.iss, PrepareToInstall). servers.ps1 checks both kinds of other kpp (KPP_SERVER_VERSION_TEST
  stands in for another version of the same file).
- **Starting:** a client that finds no pipe copies kpp to `%TEMP%\kpp-server\kpp-server-KEY.exe` (Windows
  locks a running executable, and kpp must stay rebuildable; a copy already there is used only when its size and
  write time are the client's kpp's, which CopyFile keeps, else it is deleted and made again) and starts the copy as
  `kpp-server-KEY.exe --serve KEY ORIGIN STAMP` (ORIGIN the kpp the client ran, STAMP its size and write
  time, as the key has them) in a new process group with a console of its own and no window
  (CREATE_NO_WINDOW), in the client's directory, inheriting no handles; it then waits
  for the pipe while that process runs, up to 120 s, saying so on stderr after 10 s ("kpp: waiting for
  the compile server this build started (process N), 10 s so far"), and 20 s for a server it did not
  start. The pipe is a server's first work, so the wait is its process's start alone, which a loaded
  machine stretched past the 20 s a client waited until 2026-11-12; the client then made the same full
  build in its own process and left the server cold, to make it again at the next build (H, beside
  other work). The server's log gets how long it took ("client: connect: reached, 0.02 s after
  starting the server"), and a stop waits as long for a server that is still starting. (It was started without a console, DETACHED_PROCESS, until a small
  program's edit through the server measured slower than a new process: every cmd, clang and link a
  build starts was then given a console of its own, about 30 ms each. A 10-line program, a body
  edit per round, 10 interleaved rounds (C:\kpp-sandbox\scratch\resolver\small): master d98f13b9's server 186 to
  194 ms, with the console 116 to 128 ms; a new process 146 to 157 ms.) A second server for a key fails to create the pipe
  (FILE_FLAG_FIRST_PIPE_INSTANCE) and exits, so racing clients share one. A client that reaches no
  server, or loses it before the answer, says so on stderr and builds in its own process; a project's
  build (Project/Build.cpp), whose link and report follow kpp's build, in a kpp process of its own, as
  `--no-server` builds. (Until 2026-12-06 in the project build's process, whose end a build's end is,
  buildDone's exit: no link, exit code 0, and the executable the one before, as OpenTTD's after an edit
  to a class whose build from scratch ran its server out of memory on a machine of 15 GB.)
- **Request:** `KPS1`, a u32 kind (1 build, 2 stop, 3 query); for a build the kpp path the client ran
  (argv[0]: the stdlib is found next to it, not next to the copy), the working directory, the
  arguments (u32 count, then each) and the environment block (UTF-16, as
  GetEnvironmentStringsW returns it). A string is a u32 byte count and the bytes. The server sets
  the directory and replaces its environment with the client's (TMP holds the C import cache, LIB
  and INCLUDE are clang's link's, KPP_CLANG...). A query (`kpp query`, [ide.md](ide.md), "Code queries",
  2026-12-02) is a build's request whose directory is the project's folder and whose arguments are the
  cell's options (`--configuration C`, then `--target T` and `--set NAME=VALUE` as given), followed by the
  tool's name and its arguments (a JSON object). The server answers it from the program it checks for
  queries, kept between them (buildInThisProcess, as `kpp --lsp` checks): the answer's text in stdout
  frames, then its exit code. Its log has a line for each (`query N: TOOL ARGUMENTS`, `query N done`).
- **Answer:** frames of a u8 type (1 stdout, 2 stderr, 3 exit code, 4 the server's process id,
  sent first), a u32 count and the bytes, ending with the exit code's frame. The build's stdout and stderr (the CRT streams, descriptors
  1 and 2, and the standard handles clang inherits through system()) are pipes that two threads
  forward as frames, so clang's own messages reach the client too.
- **One build at a time,** on a new thread with the compiler's stack (1 GB reserved, as every thread's), so that thread-local
  state (the resolver's, the evaluator's) starts as in a new process. When the build is done
  (where a process now exits without freeing), the server sends the exit code and lets the client
  go, then frees what the build made; a client arriving meanwhile waits for the pipe.
- **Lifetime:** the server exits after an hour without a request, once ORIGIN's size or write
  time differs from STAMP or ORIGIN is gone (a rebuild or an install: its clients have another key,
  so nothing reaches the old server again, and it would hold its memory for the rest of the hour;
  checked every 2 s between builds, a build under way is finished), on a stop request, or when it
  crashes. A server of a project's cell also exits, at the same checks, when its configuration is one more
  than the project's build.kpp.user keeps (maxConfigurationsInMemory, 2 by default) and the one used least
  recently: when a configuration was used is when its servers' records, `KEY.args`, were last written, which
  each server does as a build starts and ends and every 2 s during one (docs/build.md, "build.kpp.user").
  It logs each of these, and each build's start and exit code, to
  `%TEMP%\kpp-server\KEY.log` (a crash's exception code and address from its crash handler).
  The processes a build starts are in a job that ends with the server (kill on close), so nothing
  of a dead server's build goes on writing. A client that loses its server before the exit code
  waits for the server's process to end (ending it after 30 s), says so on stderr with the read
  error and the log's last line, and builds in its own process. (A run_tests flake of the first
  version: the fallback's link found the executable still locked, LNK1104, by the server's link;
  checked since by killing a server in the middle of a full-game build: the client waited, said
  why, and built the game itself.) A tool that waits for the client's whole
  process tree (PowerShell's `Start-Process -Wait`, a job object without breakaway) waits for the
  server too; the client asks for breakaway from its job and falls back to staying in it.
- **Checked by** tests/incremental.ps1 (in run_tests): a copy of tests/incremental is built through
  one server and by a new process after each edit (a body, a signature, a class's layout, a new
  file, the file removed); stdout, stderr (timings masked) and the IR must be identical and the
  server's program must print what the step expects. tests/servers.ps1 (in run_tests): a server
  exits within 20 s of its kpp being written again, --stop-all-servers stops two servers of
  two programs (the servers of a TEMP of the test's own), and a client waits for a server whose pipe
  comes 21 s late (KPP_SERVER_START_DELAY_MS, the server's test delay). tests/project.ps1 (usersettings) and
  CI's Linux step "a project's configurations within build.kpp.user's limit": the servers of the configuration
  used least recently exit, and no other.

Step 1's numbers (full game as run.cmd builds it, frozen tree, no-change rebuild, three
alternating pairs on the shared machine): fresh process 19.4, 23.1, 19.2 s; through the server
20.4, 24.4, 18.9 s. The same, as expected: the server still builds everything. stdout and stderr
equal a fresh process's apart from timings. Two of the six runs, fresh and through the server
alike, compiled one or two modules again: a temporary's number in one function differs from run
to run (`Vector<...ChunkSet...>::emplace_back`, reported to the codegen thread); the object cache
recompiles those modules, the output is unaffected otherwise.

### Step 2: the dependencies recorded (as built)

A **unit** is one piece of the resolve whose result is kept: a function's or a global variable's
walk outside any other unit (its body, its initializer), a declaration's declared type (what
`declaredTypeOf` caches on the declaration), a function or member instance's walk (its
InstanceRecord), a class instance's check, and a scope's relations (its bases, using-directives
and using-enums). Each records, while it runs, into a list of its own (`RecordInto`, a thread-local
pointer; nested units record into theirs, so that what a cached result's computation read belongs
to that result, not to whoever computed it first):

- **names:** every symbol looked up in any scope, found or not (`Scope::find`, the one place every
  lookup passes). By symbol alone: invalidating by (scope, symbol) would be finer, but recording
  the scopes too cost 1.3 -> 2.1 s of resolve at 32 threads. A lookup visiting a chain of scopes
  is recorded once.
- **uses:** the declarations whose declared types it read (cached or not), the scopes whose
  relations it used, the instances it requested (claimed, built or not).

Several threads may record into one unit (a declared type two threads compute at once): each into
its own part, appended to the unit under a small lock when its part ends; the lists are deduplicated
when read, not when recorded (sorting 10 M entries as they arrive cost about a second of resolve).

Only a compile server's builds record (`GlobalScope::recordDependencies`, on when `servingBuild()`;
`KPP_DEPENDENCY_STATS=1` records in any build and reports the counts): a build in its own process
would only pay for them. Cost, master and the branch run at the same time (so that both see the
same load from the rest of the machine), front end at `-j 1`, frozen tree:

| | resolve, branch / master (median of the pairs) |
|---|---:|
| recording off (a build in its own process) | 1.011 (5 pairs: 0.995 to 1.033) |
| recording (a server's build) | 1.108 (4 pairs) |

Recorded on the headline tree: 264 k walks, 348 k declared types, 389 k instances, 2,972 scopes'
relations; 3.8 M names and 6.0 M uses (before deduplication, after the repeats dropped as they
come). Class instances record nothing of their own yet (their member bodies are instances, which
do). The counts vary by a few hundred out of millions from run to run, as the instance requests
do: probes and partial answers on the instance being built reach different reads. A unit may thus
record more than it needs in one run than in another, which costs invalidations, never
correctness; step 4 checks every incremental build against a clean one (`--verify-incremental`)
before relying on the recorded uses.

### Step 3 in three pieces, and what 3c needs from codegen

- **The watched listing** (E, 2026-11-05, reviewed by thread A; `KPP_NO_WATCH=1` lists every build): a
  server keeps each source directory's listing and brings it up to date by its change notifications
  (source.cpp, collectFilesWatched; ReadDirectoryChangesW on a thread per directory, watched before it
  is listed). A file written is stamped again alone (from its directory's entry, as the listing); a
  file or directory added, removed or renamed, lost notifications (an overflow; `KPP_WATCH_LOST=1`
  in the tests) or a watch that ends list it again. A read that completed before a build is recorded
  before that build lists (the build waits for the watch's thread); a directory renamed away and
  replaced is seen by its identity (volume and file index), checked each build; a watched directory
  deleted closes its handle at once, so it can be made again. `KPP_WATCH_CHECK=1` lists every build
  too and fails it on any difference (incremental.ps1, servers.ps1, watchstress.ps1 set it). The
  game's edit build listed its 3,500 files in 37 to 68 ms, about 1 ms watched; watchstress.ps1: 500
  rounds of a write and a server build at once, every processor busy (idle-priority spinners), and 150
  with a normal-priority spinner per processor: none stale and none missed. Linux, macOS and FreeBSD have no
  watch yet: each build lists every root, its stamps appended to those of the roots before it. Until 2026-12-06
  each root's listing cleared them first, so a build's stamps were the program's alone beside paths that begin
  with the standard library's, and a file's text came from the kept build by the stamp of the file as many places
  after it as the standard library has files: an edit to a program of more files than that was replayed as
  unchanged, silently (kovarex/OpenTTD's 1,172 files, every edit missed); ci.yml's linux_host and macos_host build
  a program of 500 files after such an edit.
- **3a** (resolver thread, landed): a request whose inputs are all as the previous build's is
  answered with that build's stdout, stderr and exit code, nothing built. The inputs: every
  source file's path and text (the stdlib's and the configuration's included), the environment
  (TMP, which holds the C import cache, LIB, KPP_CLANG...; not Visual Studio's own VSTEL_*, ServiceHub*
  and VsPerMonitorDpiAwarenessEnabled.*, which change with each of its builds or devenvs and no build
  reads, 2026-11-05: until then no build from Visual Studio was a replay), the stamps of the C headers the import
  read (headersUnchanged), and the outputs (`--exe`, `--emit-llvm`) at the size and time the build
  left them; the arguments, the directory and the kpp binary are the server's key already.
  `--verify-incremental` (not part of the key) then builds from scratch in the same server, its
  output into files, and compares: stdout and stderr with timings, rates, wait counts, the
  interned types' count, `(cached)` and the object cache's "N unchanged" masked, the exit code, and
  what was written (the IR file's bytes, or an executable's module hashes; the executable carries
  the link's time). A difference is an error naming the first differing line, also in the server's
  log. The server answers a build when it is done and frees it on its own thread, serving the next
  request meanwhile (freeing the full game took about 10 s, and the next request waited for it).
  Full game as run.cmd builds it, frozen tree: a build in its own process 17.6 s; through the
  server, the first 21.5 s, then no-change rebuilds **0.17 s and 0.16 s**; with
  `--verify-incremental` 34 s (the replay and a build from scratch), "the same as from scratch".
  tests/incremental.ps1 repeats each of its six steps through the server with
  `--verify-incremental` and checks in the server's log that all six were replays, verified.
- **3b** (resolver thread, landed): the server keeps the whole build (`Build` in main.cpp: files,
  tokens, trees, the symbol table, the resolved program, the statistics; the report lines it cannot
  recompute) instead of freeing it, and a request whose files changed inside function bodies only
  is built from it. How:
  1. **Which bodies changed.** Each changed file is lexed and parsed anew; its function bodies
     (`{` to the matching `}`, in namespaces, classes and enums) are paired with the kept file's in
     the text's order; outside the bodies the two token streams must be the same token for token,
     and a body that differs must be eligible: not a template's or a class template's member, not
     constexpr or consteval, no `auto` or `decltype` before it (a deduced return type types callers
     elsewhere). (The file once had to have no parse errors and no checker errors in the kept build;
     since "Edits with errors stay incremental" below, a parse error inside a body and a checker
     error some walk reported are taken.)
  2. **The graft.** The kept file takes the new version's tokens and text. Every node it keeps is
     pointed at them: a diff of the two token streams (Myers', between the common prefix and
     suffix; given up past 4,000 edits) maps each old token to its new place, and a walk over every
     node of the file (`forEachNode`, ast_walk.cpp, which follows what InstanceCopier copies)
     rewrites each token index a node holds (`remapNodeTokens`). Each changed function then takes
     its body from the new parse, whose arena the kept build keeps (`Build::grafts`); the body's
     declarations and literals are made the kept file's, and their parent the kept function. The
     declaration objects, which the rest of the program points at, stay; the kept instance
     statistics' places in the file move with its tokens. A new body with a `(name) op x` cast to
     rewrite (finishIndex's work) is not grafted. (The first version appended the new bodies'
     tokens after the kept ones and parsed them there: a statistic's "first at" could then fall
     out of the text's order, and the new bodies' declarations had no parent. The walk and the
     token map are what step 4 builds on.)
  3. **The check.** The changed files are walked again (their recorded reads forgotten first). The
     result is used only if the walk made no instance and reused none that only codegen had made
     (`late` records) and every instance the old bodies requested and the new ones do not is still
     requested by some other unit (step 2's recorded uses). Otherwise the request is built from
     scratch, and the kept build (changed by then) is dropped. A crash in the server now logs its
     stack (module offsets, and names when kpp has a PDB): the graft's first version crashed in
     codegen, a literal still naming the new parse's file, found that way.
  4. **The reports** are what a build from scratch prints: the lexer's counts from lexing every
     file again into a symbol table of its own (the kept one holds earlier versions' identifiers
     too, 0.07 s), the parse counts the new parse gave, the resolve's statistics from the kept
     per-file statistics with the changed files' replaced and the instance statistics as they were
     at the end of the resolve (codegen instantiates more afterwards). Then codegen, in full.
  `--verify-incremental` checks these builds as it checks replays. The edit test has two body
  edits of one file in a row (the second through the kept token order) and checks in the server's
  log that both were built this way and verified. Full game, frozen tree, through one server, each
  edit verified "the same as from scratch": a statement added to `BuildEntityAchievement::setup`,
  that file back, two conditions swapped in the same function, and back. Times without
  `--verify-incremental`: **resolve 0.06 to 0.14 s** (1.3 to 2 s in a build from scratch), the
  wall time 17.5 to 26 s, now all codegen (10 to 16.5 s), clang (one module, 1 s) and the link
  (4.6 to 5.4 s): what 3c and the link are for. A body edit of `MapPosition::operator+` is not
  eligible (constexpr) and was built from scratch, as expected.

### Step 4: interface edits (first kind landed: whole functions)

**What edits there are.** The game's own history (C:\Factorio, read only, scratchpad
editkinds.ps1 and declkinds.ps1): of the last 400 commits, 360 change C++ sources; 37% change
function bodies only (step 3b's kind), 56% change declarations, 7% add or remove files. Of the
changed lines outside function bodies, function declarations are 28% and function definition heads
12%, data members and variables 9%, class heads 3%, template lines 1% (braces and other lines the
rest). So the first kind is whole functions: added, removed, or changed in their signature.

**Through the server before step 4** (full game, frozen tree, machine loaded): a body edit
resolved in 0.06 s; a new member function 2.2 to 2.4 s, a signature 2.6 to 4.0 s, a class layout
3.3 to 4.4 s, a template body 3.1 to 3.2 s, a constexpr body 3.9 s, a new file 3.6 s: all built
from scratch.

**How whole functions are taken (landed).** A changed file that is not body-only is compared with
the kept version through the token map: a kept function whose tokens all have places side by side
at a new function's is the same; the others are removed, the new functions not paired are added,
and every token gone or new must be a removed or added function's (anything else changed: from
scratch). Each must be a plain function: no template or template's member, not virtual, no
constructor, destructor, operator or conversion, not constexpr, no deduced return type, no class or
enumeration in its body (what reads such functions without a lookup: layouts, vtables, traits), and
none of an enumeration's generated members (str(), fromStr() and the others span the enumeration from
`enum` to its `}`: one removed or added is the enumeration's own text edited, its underlying type or
an enumerator's value, which sizes, static_asserts and code read through the type; until 2026-11-21
such an edit kept the old declaration, a stale "Unsafe enum saving." in the game and the old values in
its code). Then:
- the removed functions are taken out of the index (`GlobalScope::unindexFunction`: their scope's
  entry, or their class's out-of-line definitions) and their walks' records dropped;
- the file's kept nodes are pointed at the new tokens (as in 3b), the added functions grafted into
  the kept declarations they belong to (found by the token map; member lists rebuilt in token
  order), and indexed (`indexFunctions`: out-of-line definitions attached by finishIndex's own code,
  now `Impl::attachOutOfLine`; one matching no declaration, or an object declaration to decide, is
  built from scratch); merged overload sets are made again from the entries as they are now;
- what read the functions' names (step 2's records, by symbol) or a removed function's declared
  type is found (`invalidateReaders`): declared types forgotten and followed, the files whose walks
  read them walked again with the changed file; an instance, a class instance or a scope's relations
  that read one makes it a build from scratch; the 3b checks follow (nothing instantiated anew).
- The index line's entry count is the index's own plus what the functions added and took out.

Full game through one server with `--verify-incremental`: a member function added to
`BuildEntityAchievement` (and taken out again) built this way, "the same as from scratch", resolve
0.9 to 1.0 s (finding the readers scans every recorded read; the walk itself is one file). A
signature change of `BuildEntityAchievement::getPrototype` was built from scratch: instances read the
name `getPrototype` (names are recorded by symbol, step 2, so every `getPrototype` counts). The edit
test adds a signature change, an overload added (that changes which function another file calls)
and taken out, each built this way and checked against a new process's build.

**A template's body (landed 2026-10-30).** A changed body of a function template or of a class
template's member (inline or out of line; not constexpr, no deduced return type) is a body edit
(3b) whose instances are checked again: in a server's build every instance record keeps how it was
checked (`InstanceRecord::Recheck`: a function instance's task, or a class member's walker set-up)
and every instance walk keeps statistics of its own (e9762e60). `recheckInstancesOf` copies each
instance of a changed template from the new body and walks it again, its statistics and what it
reads replacing its old ones; the kept total is made again from every walk's own. It is a build from
scratch when an instance of the template is one only codegen made, when one deduces another return
type, when the checks make an instance anew (endRewalk) or when an instance the old bodies asked for
is asked for by nothing now. The kept file's instance copies are pointed at the new tokens with its
nodes (`forEachInstanceCopy`), those of the changed templates excepted (they are replaced).
Codegen then runs in full: rebuildLLVM emits again the functions it is given and those whose record
holds a changed body, but an instance's record does not hold its own template's body, so an
instance of a changed template kept its old code (the edit test's server-built program printed the
old value until the driver sent such builds to full codegen). Proposed to the codegen thread: an
instance's emission notes its template's definition (`noteInlined(original)`), after which the
driver can let codegen follow. The edit test edits a function template's and a class template
member's two-statement bodies (a trivial one is inlined into main and hid the stale instance).
Full game through one server with `--verify-incremental` (frozen tree, the run.cmd arguments,
scratchpad game-verify.cmd): a statement added to `OptionalFundamental<T>::load` (an out-of-line
member, 6 explicit instances) and taken out again: resolve 0.67 and 0.65 s (2.0 s from scratch),
codegen in full 9.9 and 15.9 s (7.1 s in the first build; the machine was shared), 5 modules
compiled again, each "the same as from scratch".

**A constexpr or consteval function's body (landed 2026-10-30).** What depends on such a body is
what the compile-time evaluator computed by running it, so that is recorded: wherever the evaluator
runs a body (a call, a member call for a place, a constructor's body), the current unit records a use
of the definition (`USE_RanBody`, through `ranBody`, which also calls codegen's `ran` hook: the
place calls and constructor bodies did not tell codegen before). Two caches answer without running
anything (a class instance's static member's value, `memberConstants`, and the specialisation
picked for known arguments): each entry keeps the bodies its computation ran and replays them to
every asker it answers. A run outside any unit while recording is remembered (`ranOutside`). A
changed constexpr body is then a body edit (3b) whose ran-readers go through `invalidateReaders` as a
changed name's readers do: the walks that ran it are walked again (their files) and emitted again;
it is a build from scratch when an instance, a class instance, a scope's relations or a declared type
ran it (an array bound, a constant template argument: what it typed may be a layout), or the body
ran outside a unit; the cache entries that ran it are dropped. A constexpr template's body takes
both paths (its instances checked again too); a deduced return type is still a build from scratch.
Two fixes on the way: a unit's repeated uses were dropped by address alone, so the run of a body
right after its function's declared type (one address, two kinds) went unrecorded (now by address
and kind); and a file walked again keeps the checker errors its old walk found (they are kept by
text, not by unit), so a file with errors is no longer walked again here (a build from scratch:
the edit test's static_assert made to fail and fixed again showed the stale error, and
`--verify-incremental` reported it). The edit test edits `limit()`, run by a constexpr local and a
static_assert in another file, then makes that static_assert fail and pass again.

Full game (the converted tree of C:\factorio-in-kpp d9080751 frozen in scratch, run.cmd's
arguments, scratch\resolver\game-verify.cmd), through one server with `--verify-incremental`, each
"the same as from scratch": `oppositeSide` (CliffOrientation.kpp, a plain constexpr function) edited
and back: 1 file walked again, codegen 4 functions, 1 module; `AreCreatedInOrder` (a constexpr
template two achievements' static_asserts run) edited and back: 3 files walked again, codegen in full
(a template's body); `BoundingBox::emptyValue` edited and back: 2 files walked again, codegen in full
(a global's initializer reads it). Wall time of the `oppositeSide` edit and back twice without
`--verify-incremental`: **3.6, 2.6, 2.6, 2.6 s** to a linked game (resolve 0.60 to 1.15 s, most of
it finding the readers in every recorded read; codegen 0.12 to 0.26 s; clang 0.63 s; link 0.46 s).
The same edits with master d98f13b9's kpp, which builds a constexpr body edit from scratch in the
server: 12.8, 17.0, 19.9, 21.8 s (resolve 2.2 to 4.0 s, codegen 8.1 to 15.7 s), run one after the
other on the shared machine.

**Every template's body is one the evaluator may have run (fixed 2026-11-08).** kpp's evaluator runs any
function, constexpr or not, so a changed body went through `invalidateReaders` only when marked
constexpr: a template's body that is not (the stdlib's `Vector::insert`) had its instances checked
again, but a walk of another file that ran it, through a plain function there, kept the old body's
answer (thread K: after a stdlib edit, a constant's error stayed in every server build, and
`--no-server` gave 916; the same path keeps a stale value). Every changed template body now takes
the ran-readers path (`constantBodies`); a plain function's copies already did (`withBodyCopies`).
Spec kpp/server_template_body_run_at_compile_time_edited, whose template is in a file of its own:
the step runner takes `//--- file: NAME` sections, and writes a step's expectations as empty lines
so that an edit of the other file leaves the program's file unchanged (else that file is walked
again at every step, which hid this). Found with it: a build that fails with the checker's error
after codegen assembled changed modules compiles none of them, and the next build, whose module
text is the failed build's (a static_assert taken out again), kept the object from before the edit:
the server's program printed 8 where 12 is right. Such a build's modules are now assembled again by
the next (`unassembledAgain`, as codegen's own errors already did; their hash files decide which are
compiled). Spec kpp/server_build_after_an_error_compiles_what_it_left.

**A silent stale layout in the whole-function edits (fixed 2026-10-30).** `struct Holder {
decltype(pick(1)) value; int after; }` and `pick`'s return type changed from int to long long: the
server's build kept `Holder` as `{ i32, i32 }` and `sizeof(Holder)` 8, a build from scratch gives
`{ i64, i32 }` and 16 (only `--verify-incremental` said so). Two holes. A `decltype(expr)` in a
declaration's type takes expr's type from the declaration's own walk, so its declared-type unit
records nothing and the walk's reads never reach the cached type; and a followed declared type could
be a data member's or a global's, which codegen reads as a layout or a global without any recorded
use. Now a reading walk whose declaration's type comes from it (`decltype`, a deduced `auto`, in a
variable's type or a function's signature) is a build from scratch, and a followed declared type
must be a function's, a parameter's, a template parameter's, an alias's or a function's local's
(else from scratch); layouts that change go through codegen's `changedLayouts` once step 4 takes
them. The edit test's step "return type edit (a data member is declared with it)" fails with master's
kpp and passes now.

### Design: step 4 for class layouts (draft, 2026-10-30; codegen's half for the codegen thread's review)

**What is recorded today.** Codegen's per-function record (`Shared::Definition`) keeps `inlined`
(the bodies a function's text holds: inlined callees, constant folds' bodies) and `types` (the
`%struct` names its text mentions). It does not keep the layouts it used: a size, a field's or a
base's offset, a vtable slot are folded into constants without naming the struct. In the resolver,
a class's member list is read by position (aggregate initialisation, traits, the evaluator's
`constLayouts`, reflection) in about 43 loops, none recorded; by name, every member lookup is
recorded (step 2, by symbol).

**Measured first: who depends on a class.** A temporary probe over the headline tree's recorded
reads (frozen game tree, `KPP_DEPENDENCY_STATS=1`), per class: the class instances whose arguments
mention it, the function and member instances that read the class's name or one of its data
members' names, and the walks and declared types that do:

| class | class instances mentioning it | instances reading its names | walks | declared types |
|---|---:|---:|---:|---:|
| BuildEntityAchievement | 10 | 0 | 32 | 27 |
| AchievementStats | 5 | 0 | 367 | 253 |
| AssemblingMachine | 0 | 4 | 779 | 306 |
| Inserter | 10 | 100 | 2,512 | 405 |
| Character | 16 | 55 | 2,553 | 1,034 |
| ElectricNetwork | 1 | 874 | 2,320 | 128 |
| Recipe | 2 | 1,074 | 984 | 45 |
| Chunk | 35 | 964 | 3,294 | 553 |
| MapPosition | 140 | 1,509 | 6,327 | 3,221 |
| TransportLine | 22 | 112,973 | 1,369 | 406 |

Names are recorded by symbol, so a member named `position` or `type` is read by everything reading
any `position`. With today's rule (an instance that read a changed name is a build from scratch),
almost no layout edit, and few signature edits (`getPrototype`, above), could stay incremental. So
the order of work:

1. **Instances checked again instead of a build from scratch.** An instance whose recorded reads meet
   a change (a name, a declared type, a body it ran) is copied and walked again through its
   `InstanceRecord::Recheck` (as a changed template's instances are, `recheckInstancesOf`), with the
   same checks after (no new instance, none dropped, the same deduced return type). A class
   instance's check likewise, once it keeps how it was checked. This serves signature edits now.
   *Landed for function and member instances:* `invalidateReaders` hands them to
   `recheckInstancesOf`; and a reading walk whose declaration's type the walk gives (decltype, a
   deduced `auto`) is compared after the walk (`forgetTypesFromWalks`, then `typeOfDecl`) instead of
   being a build from scratch, which only a changed type now is. The edit test's overload added and
   removed (an instance, `viaScale<double>`, calls `scale`) are checked again so, and its signature
   edit stays incremental beside an `auto` function reading `combine`. On the game a signature edit
   of `BuildEntityAchievement::getPrototype` is still from scratch: 1,826 instances read the symbol
   `getPrototype`, 506 of them made by codegen (`late`) and 328 of kinds with no `Recheck` yet
   (generic lambdas' call operators, functions codegen has typed through `typeFunctionFor`,
   variable templates). Next, either those kinds checked again, or names recorded with the class
   they were found in (most of the 1,826 read another class's `getPrototype`).
   *Then names recorded with their class (landed):* a lookup in a class's scope records the symbol
   with that scope (`memberName`: the scope's id and the symbol in one 64-bit entry of the unit's
   `names`, so a unit's record is the size it was and a build in its own process pays nothing); a
   lookup in a namespace's or an enumeration's scope, or one that finds a using-declaration (whose
   target is looked up elsewhere and cached), records the symbol alone. A changed member of class X
   is read by the symbol-alone records, and by the records of X and of every class derived from X
   (`nameReaders`); a member whose class cannot be told (`X::f` not attached) by every class's.
   Measured on the frozen game tree, the front end at -j 32, master's kpp (07b19720) and this one
   interleaved, 4 rounds (scratch\resolver\memmeasure.ps1): a build in its own process 1.32 to 1.35
   s of resolve and 1,705 to 1,708 MB peak, both alike; a recording build (a server's) 1.85 to 1.89
   s with master, 1.86 to 1.91 s with this, 11.8 M names recorded against 16.9 M, peak 2,012 to
   2,044 MB against 1,969 to 1,988 MB (sampled every 50 ms). Readers on the same recorded reads,
   by symbol and by class:

   | change | instances | walks |
   |---|---:|---:|
   | `BuildEntityAchievement::getPrototype` | 1,320 -> 0 | 3,383 -> 13 |
   | TransportLine's 27 data members | 112,972 -> 2 | 1,271 -> 144 |
   | Inserter's data members | 99 -> 5 | 2,415 -> 141 |
   | MapPosition's data members | 172 -> 24 | 1,791 -> 451 |
   | `Character::update` | 141 -> 0 | 413 -> 1 |

   Through the server the `getPrototype` signature edit now meets 5 instances instead of 1,826,
   all 5 made by codegen with no `Recheck` (the next step, (a) above); still from scratch until then.
   The edit test's two classes with a member `reading` check: an edit of `Gauge::reading` checks
   nothing that reads `Meter::reading` again.
   *Then the instances codegen made (landed):* one that read a change is taken out of the instance
   table, with every instance codegen made whose check used it (transitively), its statistics and
   its copy's failed static_asserts; codegen, which then runs in full, asks for it again and it is
   made anew, as in a build from scratch. The old record is kept (`droppedInstances`), so that no
   address a recorded read names becomes another record's. An instance that can be neither checked
   again nor dropped now fails the incremental build before any file is walked again (the attempt
   that failed this way after walking 3,383 readers' files took 18 s before the build from
   scratch). The edit test's `Panel::scaled<int>` (a member template defined out of line, called with
   explicit arguments: codegen makes it) is dropped and made anew when `Panel::base` changes.
   The `getPrototype` signature edit and back on the game, paired, 3 rounds interleaved
   (scratch\resolver\game-time.ps1; each through its own output directory): this kpp's server
   **10.44 to 10.77 s** to a linked game (resolve 1.05 to 1.11 s, codegen in full 7.8 to 8.1 s, one
   module compiled, the incremental link); master cddf99aa's server, which builds it from scratch
   after the attempt, 31.8 to 34.9 s; a new process building from scratch 10.14 to 10.33 s (resolve
   1.35 s, codegen 6.8 s). Every such build verified the same as from scratch. What is left is
   codegen: it runs in full when an instance was checked again or dropped (its rebuild takes
   program functions, not instances), and in the server 1 s slower than in a new process.
   *Then codegen (landed):* recheckInstancesOf reports the templates of the instances it checked
   again or dropped (`instancesOf`), and rebuildLLVM emits again every instance of them and every
   function that inlined one; a dropped instance is made anew by its first use there. The edit
   test's overload added and removed and its `Panel::base` edit now let codegen follow (12 builds
   instead of 9, each verified the same as from scratch). On the game (the 4c178a5b915 conversion),
   a data member added to `MergeRequest` (7 instances read it, 1 layout changed) and removed again
   through the server: 66 functions emitted again, codegen 1.1 s instead of 5.3; all 64 modules'
   IR the same as a build from scratch's of the edited source, and the build back the same as the
   first. Paired with the parent commit's kpp (codegen in full), 3 rounds interleaved
   (scratch\codegen\merge-pair.sh 3, another thread building meanwhile): the edit 4.8 to 9.3 s
   against 9.1 to 10.8 s, the build back 5.2 to 6.7 s against 9.8 to 14.2 s.
2. **The resolver's half of a layout edit.** A changed file whose differences are data members of
   non-template classes (added, removed, a type or a default initialiser changed; no virtual, base,
   union or typed-union change): the members grafted and indexed as whole functions are; every
   unit that read the class's name, an old or new member's name, or a declared type mentioning the
   class (or a class holding it by value or as a base, transitively) is walked or checked again
   (1); the evaluator's caches keyed by a type mentioning those classes are dropped
   (`constLayouts`, the trait answers, the specialisation cache, `memberConstants`); the positional
   reads (the 43 loops) record `USE_ClassMembers(class)` so that a unit reading a member list
   without a name is found too. The classes go to codegen as `changedLayouts`.
3. **Codegen's half, `rebuildLLVM(..., changedLayouts)`.** Proposed for the codegen thread:
   - `Emitter::structFor` is the one place a layout is used: while a function is emitted it notes
     the canonical class (`layoutsNow`, as `inlinedNow`), kept in its `Definition` as `layouts`.
     Constant folds through the layout hooks pass through it too.
   - The closure of the changed classes: every `StructInfo` whose `fieldTypes` or `bases` hold one
     (by value), transitively; their `StructInfo`s are dropped (`structs`, `structsByType`, the
     emitters' `layoutCache`, the type lines).
   - Emitted again: every definition whose `layouts` meets the closure, and the first-use items keyed
     by those classes (vtables and their thunks, `vtablesIn`; typeinfo and descriptors,
     `descriptorText`; destructor helpers, `emittedShared`; globals of those types). Until those
     first-use items have owners, a changed class that has any of them is a decline (codegen in full).
   - Until it lands, the server runs codegen in full for a layout edit (the resolver's half alone
     already saves the resolve from scratch).

**Member lists read by position, recorded (landed, the first piece of 2).** The 46 loops over a
class's member list go through `membersRead`, which records `USE_ClassMembers(class)`. The caches
computed from member lists or by the evaluator (`constLayouts`, the trait answers,
`memberConstants`, the specialisation cache) keep everything their computation recorded, names and
uses (`CollectUses`), and replay it into each asker they answer (`replayUses`): a cache hit was a
read nobody recorded (the trait answers and `constLayouts` read members' declared types too). A
change forgets the cached answers whose reads it meets (`forgetCachedAnswers`). Every declaration
walked outside any unit is now a unit of its own, not only functions and variables: a namespace's
or a class's static_assert, an alias, an enumeration with its values. Their reads were recorded by
nobody, so an edit they read left them unchecked: the edit test's new step makes a namespace-scope
static_assert in another file fail by a return type edit, and master's server answered it without
the error (`err differs`). A member list read outside any unit while the files are resolved
(`membersReadOutside`; class instances' member tasks read their templates' lists so) makes an edit of
that class's data members a build from scratch.

Measured on the game's recorded reads, the units reading a class's member list by position: none
for BuildEntityAchievement and Inserter, 1 to 4 for Character, AssemblingMachine, Recipe,
ElectricNetwork and AchievementStats, 3 walks for TransportLine and Chunk, 1,534 instances and 2,144
walks for MapPosition (a value type every aggregate and constant builds); no class instance reads
one. Cost, master 07b19720 and this interleaved, the front end at -j 32 on the frozen game tree: a
build in its own process 1.323 to 1.345 s of resolve against 1.328 to 1.347 s, peak the same
(1,707 to 1,710 MB: every recording helper returns on one static flag first); a recording build
1.894 to 1.978 s against 1.854 to 1.904 s, names 11.8 M -> 19.5 M (the caches' replays), uses
7.2 M -> 8.4 M.

**The caches' replays taken once per unit (2026-12-06).** A cached answer's collected reads were
replayed into the asker's unit at each hit, and a unit dropped a repeated name only when it was the
one taken last (`lastName`, `lastMember`). OpenTTD's recording build (the fork's committed tree,
kovarex/OpenTTD's branch kpp) took 977 M names, 2.6 M of them different within their units, and
6.0 M hits of the specialization cache replayed 877 M of them: its network command dispatch table
(146 commands by 27 callbacks) converts written names that name specializations
(`std::tuple_element_t<Tcb, decltype(_callback_tuple)>`, CallbackArgsHelper's arguments), which
`typeOfTypeDecl` matches through that cache since 2026-12-01. The walk of `_cmd_dispatch` took
165.7 M names over 871 different ones, and each of about 1,600 instances of
MakeUnpackNetworkCommandCallback about 400 k over 150 to 200. Each thread now keeps, in 4,096 slots,
the last name and the last replayed list (known by its storage) that its current unit and collection
took (`Recent`): the unit and the collection are numbered (`RecordInto`, `CollectUses`; one ending
gives the one around it its number back, and what that one took is still in its list), and what they
took already is not taken again. A cached answer's list is never moved or freed while a build runs
(node containers, `emplace`; `forgetCachedAnswers` runs between builds), so no other list has its
storage. The record is the same: each unit's sorted names and uses, c82422ba against this, the front
end at -j 1, 183,013 units, none differs. On OpenTTD's tree (fork e9d71a8, 4 cores and 15 GB;
kpp/build-bench.sh's kpp-record and kpp-server phases, c82422ba and this interleaved), clean debug
builds:

| | c82422ba | this |
|---|---:|---:|
| names recorded | 977.2 M | 3.5 to 3.6 M |
| recording, in its own process (`KPP_DEPENDENCY_STATS=1`, 2 rounds) | 48.6 to 50.9 s | 40.2 to 40.9 s |
| its resolve | 19.3 to 19.6 s | 10.1 to 10.4 s |
| its peak | 10.6 GB | 2.6 GB |
| through the compile server (3 rounds) | 47.4 to 49.1 s | 39.2 to 40.5 s |
| the compile servers after it (peak) | 10.5 GB (10.6) | 2.4 GB (2.6) |
| recording nothing, in its own process (5 rounds) | 38.1 to 40.8 s | 38.4 to 41.5 s |
| its resolve | 9.3 to 10.3 s | 9.7 to 10.5 s |

A build that records nothing runs the same code but for `CollectUses` numbering its collections
(`takeName` is a function of its own in Linux's build). The game's front end (wube/kpp-factorio
84e3b64c3f7, `kpp --check` of what factorio-test builds, recording, 2 rounds each interleaved):
names 92.5 M -> 9.5 M, uses 23.9 M -> 23.0 to 23.1 M, peak 8.4 -> 7.2 GB, resolve 9.8 to 10.9 s
against 10.0 to 10.7 s. This kpp's compile server on OpenTTD, `--verify-incremental`, each edit made
and undone: two function bodies (GetNormalGrowthRate's, the Clamp template's) and a function that 14
other files call given a parameter more (SndPlayTileFx, `bool = false`: 15 files walked again), each
build the same as from scratch.

**The resolver's half of a layout edit (landed, the second piece).** A changed file whose differences
are whole functions and data members (`functionsOnly`): a kept data member whose tokens, its `;`
included, all have places side by side at a new one's is the same, the others are removed and the
new ones added, each of a plain class (no template, union, typed union or closure; not static, an
alias or a friend; one declarator: `plainDataMember`). The members are taken out of the class's
scope and the kept member list (`unindexMember`, with their walks' reads) and the added ones grafted
in and indexed (`indexMembers`). What read them: their names in the class (and the classes derived
from it), the removed members' declared types, and every unit that read the class's member list by
position (`USE_ClassMembers`; a containing class's layout reads it through the replayed caches); a
class whose list was read outside any unit, a class instance or a declared type that read it, is a
build from scratch. The classes go to `Build::changedLayouts`, which codegen's
`rebuildLLVM(changedLayouts)` lays out again (c0cc0bdf). The edit
test's layout step (a member added to `Shape`) and a member added to `Plain`, which a namespace-scope
`isTriviallyCopyable<Plain>` static_assert in another file reads by position only (it fails then,
as from scratch), are built from the kept program through each server.

Full game: `uint32_t extraCount = 0;` added to `BuildEntityAchievement` and taken out, with
`--verify-incremental`: each "the same as from scratch", resolve 0.75 and 0.77 s, one file walked
again, codegen in full, 5 modules compiled. Edit to linked game, 3 rounds interleaved
(scratch\resolver\game-time-layout.ps1): this kpp's server 10.32 to 10.61 s (resolve 0.76 to 0.81 s,
codegen 7.6 to 7.9 s); master cddf99aa's server, from scratch, 16.3 to 17.7 s; a new process 10.47 to
10.56 s. As for the signature edit, codegen in full is what is left.

**Generic lambdas' call operators checked again; names by position (landed).** A generic lambda's
call operator the resolve made keeps how it was made (its closure type and arguments, in a server's
build), and one that read a change is copied from the lambda and walked again
(`runLambdaInstance`), as a function instance is. Adding one to the edit test exposed an older gap:
the code names a function's local types by their tokens (`f::__lambda_58_0@285`, `TypeTable::toString`),
the parser numbers lambdas in the file's order (`__lambda_<file>_<n>`), and codegen names static
locals, catch filters and static initializer lists by their tokens; an edit earlier in a file moves
them, so a build from scratch names them otherwise, while the server kept the unchanged functions'
code (`--verify-incremental` reported the module, master's server too). Now `remapKeptFile` gives a
kept closure the name the new parse gives the lambda at its new place, emits again a kept
non-template function whose position-named static locals, catch filters or initializer lists moved,
and runs codegen in full when a kept local type moved or was renamed (codegen's session keeps the
types' names) or a template's position-named entity moved (its instances are not emitted again
alone). The edit test's lambdas.kpp: a lambda added before another moves and renumbers it.

**A lambda's closure named by its number alone; an edited function's closures keep their names
(2026-11-02, thread A).** F's VS Code test on the game (docs/editors.md): typing `SystemUtil::` in
Main.kpp's main checked in 0.6 s with its error, the undo in 11.3 s. Not the error: any edit that
moved a lambda generated the program in full. The closure's name carried its token
(`main::__lambda_58_0@285`), so a line added above it in its function renamed it, a line added above
its function made `remapKeptFile` run codegen in full ("a local type moved"), and even an edit that
left it in place gave the function's new walk a new closure type, which `irTypeName` named `.2` beside
the old one: a first use added to the shared declarations, `rebuildLLVM` declined. (The error's build
was fast because its emission stopped before main's lambdas; the undo emitted them.) Now a closure is
named by the parser's number alone (`main::__lambda_58_0`, unique in its file; `TypeTable::toString`),
only a renamed one makes `remapKeptFile` run codegen in full, a function emitted again hands its
closures' names, and those of the types made from them, to its new walk's (`rebuildLLVM`), and a type
line the shared declarations hold as it is adds nothing. Paired on the game (factorio-in-kpp e4cfd9ba,
`scratch\resolver\scripts\undopair.py 3`, `kpp factorio --check` through each compiler's server,
interleaved, the machine shared with other threads): the undo 9.4 to 12.0 s with master 77d13d13
(rebuildLLVM declined, the program generated in full), 2.3 to 4.3 s with the change (1 module
assembled again, 2 functions emitted again; the server's build 0.5 to 0.9 s, the rest `kpp`'s project
mode, which an editor's `kpp --lsp` does not run); the error's check 3.8 to 4.6 s and 2.5 to 4.4 s.
The edit test (tests\incremental.ps1) gets the steps, each failing with master's compiler: a line
added above a capturing lambda in its function, a codegen error typed there, the error taken out, and
an edit above a kept function with a lambda and back. Still from scratch: an edit of a function with a
generic lambda (`[](auto v)`): its new walk makes a new call operator instance ("the new code
instantiates what the old did not").

**Names carry numbers, not places (2026-11-10, thread B).** kovarex's one-line edits took about 6 s on
obyvak against `kpp measure`'s 1.2 s, the server's log saying "codegen in full: a local type moved (its
name is its place)". A local class's or enumeration's name carried its token (`f::Local@2045`), so did a
static local's (`.2051`), a catch filter's, a static initializer list's and a class specialization's
(`/spec2045`): a token added above any of them in its file ran codegen in full (a local type, or a
template's static local, `try` or braced list) or emitted their functions again. Of 83 converted game
files given a one-token edit in their first function body (scratch\codegen\prof\survey.ps1, the files
picked toward those with local types), master ran codegen in full for that alone in 39 (median 5.8 s
from the edit to a checked build) and was fast in 29 (2.6 s). Now a class or enumeration declared in a
function, an anonymous one and a specialization carry their number in their file in the parser's order
(`f::Local@6c1f0e2a_3`, `ClassDecl::number`, after the file's tag as a lambda's closure has it), a static local
its number in the function at file or class level it is written in, and catch filters and static lists
the order their function's emission meets them (`FunctionState::namedPlaces`). `remapKeptFile` runs
codegen in full only for a renumbered one (a lambda or a local type added or removed above it in its
file), with the message "a lambda or a local type was renumbered".

With `--debug-info` a kept function's text holds its lines, and an edit that moved them (a whitespace
edit too) left them stale unless codegen happened to run in full: `--verify-incremental --debug-info`
reported the difference on a three-function program. `remapKeptFile` now lists the kept functions whose
tokens' lines moved and `rebuildLLVM` emits them again for that alone (`movedLines`: not their callers,
since inlined code carries no lines of its callee), and the program's entry with main's line
(`emitEntry` replaces its definition). A member function of a class declared in a function is emitted
again with that function when the function's walk read an edited name or its lines moved: its own
record, which the function's emission again did not reach (the edit test's new step: its undo kept a
call that a build from scratch inlines). A file with a `union enum` (261 of the game's 3,929) was never
incremental: its generated `tag()` has no `{` for `collectBodies` to pair; such a body is compared as
text with the rest now.

Measured with scratch\codegen\prof\edit-ab.ps1: `kpp factorio debug --verbose` through the compile server
on a factorio-in-kpp checkout (3af5801a8, from C:\Factorio 4c178a5b915), a line `;` added at the top of
the first function body and taken out again, three rounds of each, master 3263a40bf's kpp then the
change's, both without LLVM inside; the machine was shared with other threads' gates, so these are
indications. From the edit to a linked game: AtlasBuilder.kpp 13.4 to 17.6 s with master (codegen in
full, a local type moved), median 15.3, and 3.8 to 6.2 s with the change, median 4.8 (8 modules assembled
again, 79 functions emitted again, most for their moved lines); ChartRenderer.kpp 5.2 to 6.1 s, median
5.35, and 2.4 to 5.6 s, median 2.5 (16 modules, 106 functions); SegmentedUnitAI.kpp, which has a union
enum, 7.5 to 8.0 s, median 7.8 (not incremental), and 3.4 to 5.0 s, median 3.9 (70 modules, 128
functions: its moved lines reach template instances in many modules).

Still in full: an edit read by a function the server cannot emit again on its own, a declaration
without a body (`BodyGraft.cpp`'s walksReading loop: "the walk of X::operator== read an edited
function", 7 of the 83 files; thread F's probe of 2026-11-10 found defaulted operators, an out-of-line
constructor's declaration and an explicit instantiation), and a lambda or local type added above
another in its file.

**What an edit leaves of a lambda's closure (2026-11-10, thread B; thread F's find).** An edit of
`Entity::getDump` left the game unable to link (exit 1120: `InnerSetupHelper<...>::load` and `setup`
unresolved), with master's kpp before and after 735baab72. EntityWithOwner's constructor reads `getDump`,
so the server emits it again, and `rebuildModules` dropped what had been made for its lambda's closure as
an old closure's: among it the virtual functions of `SimpleLoadHelper::Setup<closure>`'s local polymorphic
class, whose layout stayed, and with it the vtable in the modules that use it, so nothing asked for those
functions again. A function emitted again with the body it had (a reader of an edited name, moved lines, a
global's constructor) keeps its closures' types, so what was made for them stays now (the driver passes the
bodies it replaced, `replacedBodies`). For a writer whose body was replaced, a member of a polymorphic class
made for the old closure whose layout stays declines the rebuild (codegen in full) instead of a module that
does not link. F's steps on the game (scratch\codegen\prof\linkfail-b.py: a line added at the top of
getDump, twice, put back, then nothing changed) link now, at 2.3, 2.2, 1.9 and 0.1 s. Spec
classes/polymorphic_local_class_of_a_template_made_for_a_lambda; tests\incremental.ps1 edits a function such a
lambda reads (built from the kept session) and the lambda's writer (in full, with the reason).

**An edit read by a declaration without a body (2026-11-10, thread B).** A constructor's name is its
class's, so every walk that names the class reads an edited constructor, the defaulted operators' among
them: declarations without a body, for which the server ran codegen in full ("the walk of
MapPosition::operator== read an edited function": 7 of the survey's 83 files, and thread F's probe). Now
such a reader's out-of-line definition is emitted again, a defaulted function as its record says, and a
deleted or pure one has no code; an explicit instantiation (its template's definition is what is found)
still runs codegen in full. The survey's edit of those 7 files and Surface.kpp (`kpp factorio debug
--check` through the server): 6 are built from the kept session in 1.15 to 1.63 s, where they took 4.7 to
9.3 s; WireConnectorID.kpp and Surface.kpp stop at the next reason, a constant global that read the edited
function and has no constructor to emit again ("the global WireConnectorID::allValues read an edited
function, and it has no constructor to emit again"). tests\incremental.ps1: positions.kpp's Spot, a
constructor written outside its class beside a defaulted operator==, edited and back. Seen on the way and
not changed, the same program but not the same IR as a build from scratch: a constructor or a template
whose body turns trivial is inlined by a build from scratch while the server's code keeps the call (a
constructor's callers name the class, not the constructor; a template's instance stays defined), checked
by running a program through five such edits of a template with an explicit instantiation.

**Positions in code, in every build (2026-11-11, thread B; the sanitizer thread's report).** Code holds
source positions: an assert's line and column, a check's, a switch's or a typed union's stop, a test call's
"called from here", a caller location's (`caller`). Without `--debug-info` nothing emitted a kept function
again when an edit above it moved them, so its assert said the line it had before the edit
(`--verify-incremental: ... what it wrote differs` on a spec's step with an assert added); with it, only
the functions whose own tokens moved were (`movedLines`). Now each definition records the positions its
code holds (`Shared::Definition::positions`: file and line, its lambdas' and inlined callees' included, a
global's constructor its own), `remapKeptFile` gives codegen each edited file's kept lines before and after
and the lines whose tokens' columns changed (`MovedPositions`, every build), and `rebuildLLVM` emits again,
with the body it had, whatever holds a position whose line or column moved: a function, an instance, a
lambda's writer, a global's constructor (anything else declines the rebuild). In an unoptimized build for
Windows the lines are constants of the file's assert line section whether or not it has `--debug-info`
(`Shared::patchableLines`, `Emitter::lineOperand`; a caller location's and a test call's line too), so a
module whose code is the same but for them is patched, not compiled (the patch reads an object without
CodeView too); a column moved, or a release build, compiles it. Every position codegen takes through
`Emitter::lineColumnOf` is recorded, so `--sanitize undefined`'s and `overflow`'s checks (a position in
most arithmetic) take the same path, and so does a trivial callee holding one: a5d03f7d8 keeps such a
build from emitting trivial callees in their callers for this reason alone, and with them emitted there
(tried with a local switch) the caller that inlined a moved check is emitted again and patched, and the
server's 22 specs pass under `--sanitize undefined,overflow` either way. Specs
kpp/server_moved_positions_without_debug_info (an assert, a template instance's assert and a caller
location, then the asserting function indented further: columns alone),
kpp/server_moved_positions_in_lambdas_local_classes_and_globals,
kpp/server_moved_positions_of_checks_and_test_calls (each of the three fails without the re-emission and
passes with `--debug-info` and in release too) and kpp/server_moved_positions_of_sanitizer_checks.

**A generic lambda's call operator made anew in an edit (2026-11-02, thread A, step 1).** The new
walk's lambda is a new closure type, so its call operator for its arguments is a new instance, and
the old lambda's is one nobody asks for: the rewalk counts the new one apart (`rewalkLambdas`, not
"instantiates what the old did not"), takes the old one out of the table with its statistics and
errors (GlobalScope::dropUnusedLambdaInstances), and counts the instances' statistics again; a
contribution made during a rewalk is the resolve's, not codegen's (`late`); codegen hands a closure's
name back by its writer too (a generic lambda's operators are instances). The edit test: a line added
above viaLambda's generic lambda and taken out, both incremental (each a build from scratch on master).
Not yet the game's usual case: a lambda passed to a template (`Util::sort(best, [](const auto& a,
const auto& b) {...})` in ExpansionPlanner) makes that template's instance for the new closure type
too (`sort<..., closure>`), a function instance that still means a build from scratch, generic lambda
or not: step 2 takes any new instance and drops the ones nobody uses.

**New instances in an edit; the old lambda's instances dropped (2026-11-02, thread A, step 2).** A
rewalk may make any instance (a call of a template with a new type, `applyTo<closure>` for an edited
function's new lambda): a build from scratch makes it too, and the report counts it in (each record
notes what it added to the counters, `InstanceRecord::counted`, the rewalk lists what it made,
GlobalScope::rewalkCounts; a rewalk's statistics are the resolve's, not codegen's). What the old walks
asked for that no root reaches now (every walk, the declarations' typing; one parallel pass over the
recorded uses, then a walk of what each instance asked for: 0.4 s on the game) is dropped when each one
was made for a lambda's closure (its call operator, an instance with a closure among its arguments, a
member of such a class instance), with its statistics and errors; the report's counts lose what it
added. Anything else nobody asks for is still a build from scratch ("an old body's instance nobody else
asks for": the recorded dependencies need not hold every use codegen makes, as the edit test's
class-template-argument-deduction step showed). Codegen drops what it emitted for the old closure (an
instance whose arguments name a closure whose writer is emitted again: not emitted again, its name
released from the requested set and every emitter's answers, so that the new closure's instance of
that name is made by its first use; nor its call operator). Paired on the game (factorio-in-kpp e4cfd9ba,
`scratch\resolver\scripts\undopair.py 3 --edit src/AI/ExpansionPlanner.kpp:400:...`, a line added above
`Util::sort(best, [](const auto& a, const auto& b) {...})` and taken out, `kpp factorio --check`):
master (4fc2cf32) 45 to 105 s a check (built from scratch: "the new code instantiates what the old did
not"); with the change 1.8 to 2.0 s (the server's build 1.6 to 1.8 s, the walks 0.4 to 0.5 s, 2 modules
assembled again, 12 functions emitted again). The edit test: a line added above a lambda passed to a
function template and taken out, both incremental (each a build from scratch before).
B's review: the searches for a closure in a type stopped at 8 levels, codegen's answering "no old
closure" there (an instance kept and emitted again for a closure that no longer exists). Now each walks
the type's whole DAG once (memoized, no depth limit), and every instance made for a closure whose lambda
the edited file no longer has is dropped whether or not a recorded request led to it (a class instance
ten holders deep is no one's), with codegen's layouts of the types made from it (its struct count is a
build from scratch's). The edit test: a lambda held ten `Hold<...>` deep, a line added above it and
taken out (2.1 to 2.3 s a check on the game's ExpansionPlanner edit afterwards).

**Any instance the old walks made and no one asks for now is dropped; a new type is no first use
(2026-11-02, thread A).** The restriction to closures' instances went: the edit test's step it was for
(a class template argument deduction, `Boxed<int>` become `Boxed<long long>`) had failed because a
class instance made during a rewalk was marked codegen's (`late`), fixed since. So a rewalk drops what
it no longer asks for whatever it is, and what the old walks' declarations asked for (a removed local's
typing, `Boxed extra(2.5)`, records with the local, not the walk) counts among the old requests (a
declaration the file no longer has is no root; its recorded requests are taken). Codegen: the resolver
hands it the class instances it dropped (their layouts and names go, as an old closure's do); a type
line of a new name (`Boxed<long long>`, laid out first by the edit) goes into the shared declarations'
text where it sorts among the type lines and the type index is made again, no longer "first use(s)
added to the shared declarations, the program generated in full" (a module takes the type lines it
names: only those naming it change); and a layout only the dropped definitions used, which no
definition, layout or closure uses now, is dropped (a build from scratch never lays it out, nor counts
it; a layout's field held in an array counts as held, `RowCell cells[2]`, B's review). The edit test: the class template argument deduction step incremental (it was a build from
scratch), and a local of a class instance the program did not have added and taken out (codegen in full
before).

**A function made on demand that an edit leaves unreached is dropped (2026-11-25).** The resolver drops
an instance nobody asks for; codegen kept the function it had emitted for it (only an instance made for
an old lambda's closure went, and one made trivial). So an edit that took out the last call of a function
template's instance, or of a member function of a class template's instance, left that function in the
server's build: the program right, its code not a build from scratch's (`--verify-incremental`: "what it
wrote differs"). Found through the debug information's member function lists (docs/debugging.md), whose
test stopped calling one. The resolver's records do not decide what goes (they need not hold every use
codegen makes, above); codegen's own texts do. A function made on demand (`Shared::requested`: a
template's instance, a member function of a class template's instance, a defaulted function, a local
class's member function, a C header's inline function) is in a build from scratch when a text that build
emits names it. So once a rebuild has emitted its functions, it takes the names its dropped texts used
that no definition emitted now uses, and when one of them is such a function it asks every text what
reaches what (`unreachedOnDemand`: each definition's recorded names, the owned entries, the modules' own
declarations, the shared texts, the startup list, and the vtables of the classes that are laid out: a
class's layout is what asks for the functions its vtables name, so a destructor defaulted in a
polymorphic class is made when the class is laid out, constructed anywhere or not). Reached is what a
text of no such function names, and what a reached one's texts name: a function that names itself, or
two that name each other, are not reached by that. The unreached ones go in a rebuild of their own that follows at once (`rebuildLLVM`), as
a removed function does: with their lambdas' operators, their static locals, the instances made for their
closures and the layouts only they used, and their names released, so that a later use makes them anew.
The first rebuild assembles no module, the second those that either changed. The pass over every
definition runs only when a name was lost: an edit that keeps the calls it had asks nothing. The other
half is checked in every run of the specification (with the barrier check, `KPP_CHECK_BARRIER`): a build
from scratch has no function made on demand that its texts do not reach, or the server would drop what a
build from scratch makes. Specs kpp/server_instance_member_function_no_longer_called,
kpp/server_function_template_instance_no_longer_called,
kpp/server_unreached_instance_takes_what_only_it_named (an instance only the dropped one called, a
recursive one, a pair, one with a static local), kpp/server_unreached_instance_with_lambdas and
kpp/server_unreached_instance_holding_a_function_object; each failed at the step that stops calling,
with the compiler of 87b8d9481.

What the question costs, and what it cost at first. The game has 265,404 definitions, 170,574 of them
functions made on demand, with 1.35 million recorded names. As first written (0a3de6dd2) every lost name
asked every text: 0.095 to 0.099 s of a build that takes 1 to 2 s from the edit to the linked game, whether
the function then went or was still called from elsewhere, which is the usual case of a call taken out.
Timed phase by phase, 0.039 s of it filled a `std::unordered_map` of the 170,574 names on one thread, and
0.018 s read the shared texts on one thread (mostly `declare` lines, which name no use). Three changes
(2026-11-25): a first test, one pass over the names of the program functions' texts (80,270 of the
definitions) with the few candidates, since one that such a text names is reached whatever else names it
(0.005 s); the names' numbers in an open table filled by hashes taken on the threads (0.039 s -> 0.001 s),
the shared texts and the vtables in the threads' step, a `declare` line skipped by its first word (the
whole question 0.096 s -> 0.039 s); and the rebuild that drops what the question found asks nothing again
unless it dropped more than that (what the first pass reached, the dropped ones did not reach). Measured
with master's compiler and this one in turn, two rounds each, the same edits of the game as an edit loop
makes them (a function appended to src/Util/StringUtil.kpp that uses instances nothing else has, stops
using them, uses `std::Vector<int32>`, stops, uses the first again, and goes; `heavy.cmd --exclusive`, the
server's log): a call taken out whose function is still called from a program function 0.095, 0.098 s ->
0.005, 0.005 s (that build 1.08, 1.08 s -> 1.01, 0.98 s), one whose nine functions go 0.097, 0.097, 0.099,
0.097 s -> 0.044, 0.043, 0.043, 0.044 s (those builds 2.03, 2.01 -> 2.00, 1.95 s and 1.84, 1.81 -> 1.76,
1.76 s). The same edits with `--verify-incremental`: each build the same as from scratch. Spec
kpp/server_instance_still_reached_after_a_call_goes holds the three answers apart (still called from a
program function; still called from other instances only; called by a dropped instance and by one that
stays): it passed before these changes too.

With `--debug-info` a second thing stayed: the debug definition of a class that an edit stopped using. A
build from scratch defines the classes that are laid out (Emitter::homeDebugClasses); a rebuild dropped
the layout of a class nothing used any more and kept its definition in its home module. The definition
now goes with the layout, and the home is assembled again; a class laid out again by the same build (an
edited function's lambda held in a class instance, which has the name it had) is defined again, its home
assembled only when the definition changed. Specs kpp/server_class_no_longer_used (failed with
`--debug-info` before) and kpp/server_class_instance_no_longer_used (failed in every configuration: its
member functions stayed too).

**A polymorphic class instance that nothing uses any more: codegen in full (2026-11-25).** The virtual
functions of a polymorphic class template's instance stayed when an edit stopped using the class. Its
vtables name them, in the layout's own text and in the entry of each module that stored them, both
texts of no function made on demand; and their definitions use the layout in turn: the member functions
and the tables kept each other. After `Square<int64>` went from main the server's build had three things
a build from scratch has not: the definition of `Square<int64>::area() const`, the instance's
destructor helper in the shared definitions and its name's string in the shared declarations (the
module's text no longer carried the table itself, and the program was right). Now a rebuild notes the
polymorphic class instances whose layout a dropped text used and that no definition emitted now uses,
as it notes the lost names, and asks the same question about them (`unreachedOnDemand`'s asked
layouts): such a layout is used when a text of no function made on demand, or a reached one's, uses it
(a definition's recorded layouts), names one of its tables, or is the layout of a class that holds it;
only then do its vtables name their functions. One that a program function's text uses is answered by
the first test. One that no text uses is not taken apart piece by piece (its tables in the modules, the
helper, the string in the shared declarations would each need a rule): the rebuild declines, "a
polymorphic class instance that no text uses any more", and the program is generated in full, as for a
polymorphic class's changed layout. Spec kpp/server_polymorphic_class_instance_no_longer_used (the
instance constructed, then gone; only laid out by `sizeof`, then gone); a polymorphic class that is no
template needs none of it (its member functions are the program's own). Under `--verify-incremental`
the step after a difference can fail to link, and that failure is the comparison's: its build from
scratch has left its objects where the kept session takes its own for compiled.

**A polymorphic class instance the resolver takes out: codegen in full too (2026-12-01).** The question
above is asked of the layouts still laid out, and the server's front end can take the instance itself
out first: once no walk asks for it (`GlobalScope::dropUnusedInstances`) its layout and its name go
(`droppedClasses`), as a build from scratch has neither, and the rebuild never asks about it. A walk asks
for a class template's instance where it checks one of the instance's member functions: the one a call
names (`b.area()`), and since 2026-12-01 the constructor each construction chooses (`Square<int64>
b(4);`, `Walker::demandConstructor`). Then `Square<int64>` gone from main took its layout with it and
left its tables in the modules that stored them, its member functions and its destructor helper, as
before the change above, and the next build that used it took `Square<int64>::area() const` for made:
an undefined symbol at the link. Now a rebuild whose dropped classes hold a polymorphic one with tables
declines as well, "a polymorphic class instance that no text uses any more". Specs
kpp/server_polymorphic_class_instance_no_longer_used (red once constructions checked their constructor)
and kpp/server_polymorphic_class_instance_called_by_name_no_longer_used (the member called by name:
red before that too).

**A module gives up the tables no text of it asks for (2026-11-25).** A module is given a class's
vtable when a text emitted in it stores the vtable's address (a constructor's code, an object built
in place), and a descriptor with it or when a cast names one (`Emitter::useVtable`, `useDescriptor`:
an entry of the module's own declarations each, kept from build to build). When that text went and
the class stayed laid out, the entry stayed. A debug build's pieces carry only the declarations their
texts reach, so nothing showed there; a release build's module is written with all of them, and its
server's build had a vtable where a build from scratch has none (`--verify-incremental`: "what it
wrote differs"; the program right; older than the changes above, found beside them). Now each module
remembers who asked: for every table, the functions whose emission asked for it, by their names'
hashes (`Shared::tableUsers`). A rebuild takes a dropped text's asking back (one emitted again asks
again), and when the module is assembled a vtable that no function asks for goes from its
declarations, and a descriptor that no function asks for and no table that stays names
(`dropUnusedTables`, beside the literals'), with the module's record of it, so that a later use gives
it again. Spec kpp/server_class_no_longer_constructed_keeps_no_vtable_release (a release build: two
classes that are no templates, built in place and through a constructor), and the steps of
kpp/server_polymorphic_class_instance_no_longer_used in which the instance is only laid out, which
failed in release for this alone.

Left as it was: a helper of the shared definitions (a destructor's, a copy's) whose last use an edit
takes out stays, where no polymorphic class instance went with it.

**Codegen in full in the server, 1 s slower than in a new process: the old session's freeing.**
`runCodegen` freed the kept codegen session before generating anew, on the build's own time:
1.01 to 1.07 s on the game (timed around `build.codegen.reset()`, 4 builds). The replaced session is
now kept (`Build::retiredCodegen`) and freed once the build has answered its client. The layout edit
above, edit to linked game, interleaved, 4 builds each: this kpp's server **9.03 to 9.15 s**
(codegen in full 6.27 to 6.40 s) against a new process building from scratch 10.46 to 10.65 s
(codegen 6.73 to 6.85 s): an incremental build with codegen in full now beats a build from scratch.

### Step 5b wired: codegen's kept session in the server (on since 661f017)

The kept Build holds codegen's session (`Build::codegen`, declared last so it is destroyed before
the program it points into), filled by a server's build from scratch (`generateLLVM(..., keep)`). An
incremental build hands `rebuildLLVM` what changed: the functions whose bodies 3b replaced, the
functions step 4 added and removed, the functions whose walks read a changed name (step 4's
readers), and every program function whose walk read an edited function's name (its callers:
codegen inlines trivial bodies). It runs codegen in full instead when an instance read an edited
name (an instance's code may hold the body), a global's initializer read one, a module's object or
hash file is missing (an unchanged module is not assembled again, so it has no text to compile), or
rebuildLLVM declines. The IR report counts each module's bytes as last built for the modules not
assembled again; clang skips them.

Full game, a body edit of `AchievementAccessor::getStateInternal` through one server: resolve
0.071 s, **codegen 0.253 s**, clang 0.55 s (one module), link 4.3 s. `--verify-incremental` found
the IR and the modules the same as from scratch but the report's function count lower (by 7 per
rebuild: reported to the codegen thread), so the codegen rebuild was first on only with
`KPP_REBUILD_CODEGEN=1`. Codegen fixed the count and stopped assembling modules that come out the
same (661f017); the rebuild is on by default since. The same edit then, the edit and back twice
through one server: **wall 7.7, 6.5, 5.1, 5.5 s** to a linked game (resolve 0.08 to 0.13 s,
codegen 0.10 to 0.12 s, one module assembled and compiled in 0.6 to 0.8 s, the link 3.7 to 5.7 s);
with `--verify-incremental` each "the same as from scratch", 246,491 functions. The link is now
most of a body edit. A body edit of `BuildEntityAchievement::setup` runs codegen in full: instances
read the name `setup` (names are recorded by symbol). The edit test verifies the executable's
builds too now, checks that codegen rebuilt from its session, and turns a trivial getter called from
another file into two statements with a new value (an inlined body must not stay in its callers).

### Codegen's session kept across errors (2026-10-31)

Codegen kept its session only after a build without errors. Any error meant codegen in full,
and so did the next build: the language server's check took 6 to 13 s to show an error typed
into a game function, and as long again to clear it. Now a session survives errors that came from
a program function's own emission (`Emitter::error` records the function; level 0, not an
operator on demand, a global's constructor or a shared text; a template's instance since
2026-11-20, below). Every later build
emits those functions again, so each error is given again at its current line or goes, and one
emitted again only for its error must fail again (else codegen in full: an error that went
without a change is one that a mark of something emitted once hid). Lambda operators marked
emitted without a definition are emitted again by their writer. A build with errors assembles no
module. It notes the modules that changed (`Shared::unassembled`), and the first build without
errors assembles those too. The session is not kept when a failure is remembered for every use (a
layout's, a closure's, a global's, a destructor helper's), a lambda got a placeholder type, or
the IR is assembled despite errors (`--keep-going`; `--check` no longer does that, since it
writes nothing). Codegen errors carry a column with `--diagnostic-columns`, a member access's at
its member's name.

The game (kpp2, a fresh conversion of 4c178a5b915), the language server's check arguments
(`--server --quiet --diagnostic-columns --check`, debug, `--keep-going --stub-missing`), an int
initialised from `nullptr` (a codegen error, no checker error) typed into
`AnimationBank::getAnimation` and removed, 3 rounds, master and this kpp interleaved
(`scratch\codegen\rel\errpair.ps1`):

| | master | kept across errors |
|---|---|---|
| the error typed | 6.16, 7.54, 6.40 s | 0.83, 1.07, 0.76 s |
| the error fixed | 11.84, 12.80, 13.01 s | 0.73, 0.75, 1.16 s |

With `--verify-incremental`, both are the same as from scratch. `incremental.ps1` has the
steps: an error typed into `frameSize`, another file's body edited while it stays, then the
fix. The executable prints the other edit's value, so the module changed meanwhile was
assembled.

Not covered yet: an undeclared name is a checker error too ("'x' is not declared"), and the front
end does not build a file with checker errors from the kept program ("the file has checker
errors"). The checker keeps its errors as text, not by the walk that found them. A removed
string literal's only use leaves its definition in its module (the IR is then 120 bytes larger
than from scratch, and `--verify-incremental` says so). That holds without errors too.

### An error typed into a template's body (2026-11-20)

kovarex: the game's incremental `factorio-test debug` took 13 s where an edit took under 2 s. The
edit had an error, and two things made a build with an error the slow kind. `--keep-going` (the
game's debug builds passed it, from its bring-up) assembles the IR despite errors, so codegen keeps
no session across them: the build with the error and the build after the fix are both codegen in
full (8.3 and 8.1 s for an error typed into a plain function's body; without the flag 0.5 and 1.1
s). The game's build.kpp dropped it. The second was an error in a template's body, a special case
of the server's three ways to follow an edit:

- **A plain function's body** is walked again by itself: nothing else reads it but its callers'
  code, which codegen emits again when it inlined the body.
- **A template's body** is not one function but its instances, each a copy of the body walked with
  its arguments (`recheckInstancesOf`). What a walk of an instance gives other code is more than a
  plain function gives: the type its first return statement has (an `auto` function's return type,
  which its callers' walks used), the statistics of the names it could not resolve (each kept with
  a place in the body), and codegen's emission of it at the depth where a caller asked for it.
- **Anything else** (a declaration, a class's layout) is followed through what read it, or the
  build is from scratch.

An error in the body changes each of the three, and each made the build one from scratch, or
codegen in full:

1. *"an instance of a changed template deduces another return type"*. `return undeclared;` has no
   type, so the instance's deduced return changed, and callers typed by the old one would be
   stale. That holds only for an `auto` function; `i32 pushContainer(...)` declares its return
   type, and its callers never read the deduction (`instantiateFunction` asks the body only for an
   `auto` one). The comparison is now made only where callers read it: an `auto` return type
   (not a trailing one) or a generic lambda's call operator.
2. *"an instance's statistic names a place in a replaced body"* (the build after the fix). The
   error build kept the unresolved name's place, a token of the body; the fix replaced the body,
   and its tokens with it, so the place had nowhere to move. Such a place is now marked lost
   (`GlobalScope::lostStatsPlace`); it belongs to an instance of the changed template, which is
   checked again and whose statistics are replaced, so none is left after the walks. One that is
   left (some walk not checked again named it) still makes the build one from scratch
   (`GlobalScope::instanceStatsPlaceLost`).
3. *Codegen's "rebuildLLVM declined (an error: (one following from a checker error))"*. A session
   was kept across an error only from a program function's own emission: the next build emits that
   function again by its name. An instance's error was "unattributed", as no later build could
   emit it again on its own: its failed emission left no definition to find it by. `Emitter::error`
   now records an instance's own emission with how it was emitted (its `Instantiation`: the
   template, the arguments, the module that asked, the depth; `Shared::erroringInstances`), and
   the next build emits each again at its depth. One emitted again only for its error (its
   template unchanged) must fail again, as a program function must. Codegen in full when the
   template was removed (or declared in a replaced body) or the instance is trivial now (a build
   from scratch inlines it and may define it nowhere). One made for an old lambda's closure goes.

The game (kpp-factorio kpp be8d40a without `--keep-going`), `kpp factorio-test debug`, the server
built once, `return 1;` in `LuaHelper::pushContainer` (52 modules of instances) made `return
undeclaredProbe;`, then restored (`scratch\buildspeed\cycle.ps1`, one round each):

| | before | now |
|---|---|---|
| the error typed | 5.7 s (codegen in full) | 3.0 s |
| the error fixed | 9.8 s (codegen in full: no kept session) | 2.4 s |
| with `--keep-going`, as the game had it | 13.2 s, 12.9 s (not incremental, then not incremental) | |

`incremental.ps1`'s steps 95 to 102 (built from scratch before, each failing the step): the error
typed into `twice<T>`, another file edited while it stays, the fix, a return of another type
(`short`), a call of a function declared nowhere and that function defined in a new file (the
template unchanged: its instance read the name and is checked again), each the same as from
scratch (`--verify-incremental`).

### Codegen's record of the bodies a function holds (2026-10-30)

Each function's definition in the session records the definitions (as written: an instance's
template's) whose bodies its text holds besides its own, its lambdas' included: the trivial callees
and constructors inlined into it (`inlineCall` calls `Emitter::noteInlined`), and every body the
interpreter ran for one of codegen's constant folds (`ConstHooks::ran`, called by `constRun`); with
it, how the function was emitted (its Instantiation: an instance in the module that asked for it).
rebuildLLVM emits again every function whose record holds a changed or removed body, instances
included, in the build's level order (the functions of depth d after all of depth d - 1, with the
first uses those asked for), and takes the emitters' verdicts on which callees are trivial again (a
stale one kept a getter edited into two statements inlined). `inlinedIdentity` (move, forward)
records nothing: what it emits does not depend on the body. The server keeps passing an edited
function's callers: one that only called it inlines it once an edit makes it trivial, and codegen
knows only the callers that inline. With the record, the server's "an instance read an edited name"
rule is no longer needed for inlining (an instance that holds the body is in the record); whether
to narrow it is the resolver thread's call.

A returned lambda's call operator that its first caller emits (`emitCallOperatorOnDemand`: the
writer never makes the private copy's closure, RenderParameters::getScreenPositionFunction's) went
into that caller's module and belonged to it; the callers of one level are emitted at once, so
which one was first was a race, in the build as in a rebuild (KPP_CHECK_REBUILD=7 moved
getScreenPositionFunction's operator from module 40 to 62). It is now placed in its writer's module
and belongs to the writer, and rebuildLLVM emits it again on its own once its writer is emitted
again.

Measured on master 165b365 with this (full game, 240,101 functions after inlining step 3):
KPP_CHECK_REBUILD every 50th program function (1,424) emits 1,884 again in 0.294 s, every 7th
(10,168) 14,409 in 2.077 s, all 71,176 76,497 in 3.629 s; each time no module assembled again, all
64 assembled from the kept state equal to the build's, the function count the build's. Through one
server (scratchpad srvcheck.sh), the getStateInternal edit, its revert and the edit again: codegen
0.132, 0.257 and 0.102 s, one module, each "the same as from scratch". The headline IR at -j 1 and
-j 32 is the same; the game's --dump-data checksum is C++'s (486241314) and the 19 menu maps run.

**Homes that depend on the definition alone (2026-11-03, thread D).** What a first use emits went to
its first user's module, and users in two modules emitted at once (instances of one level) moved it
between runs: in two builds of the game, drawEntities' sort comparator `operator()<GamePair<...>,
...>` was once in object 175, once in 216. A generic lambda's call operator for its arguments and a
lambda's function-pointer thunk now go to the module their name hashes to, as an instance does
(NameHome). A lambda's call operator goes beside the plain function it is written in, to that file's
module as above, whether its closure's first writer emits it or a caller on demand (lambdaHome; a
lambda written in another lambda counts, since the parser hangs its closure under the function).
With no plain function it goes to the module its name hashes to: a template's lambda; a default
member initializer's, which each constructor writes; a default argument's, which each call site
writes. Both paths take the home from the lambda alone, so whichever is first, the operator is in
one module. The game's IR grew 0.32% as run.cmd builds it (709,197,896 to 711,487,966 bytes;
714,848,640 with every operator in its name's module) and 0.23% in the project's debug configuration
(1,082,266,378 to 1,084,743,969). Leaf edits of EntityPrototypeFilters::buildMapping (55 lambdas)
through the server rebuild the same modules as with master's kpp: a string in it 1, one nested
lambda's body 1, an empty line above all its lambdas none. The times are the same within the load's
noise (3 paired, interleaved rounds during other threads' gates; the quietest pairs 0.81 against
0.84 s and 0.79 against 0.80 s). run_tests' concurrency check builds a generated program with 1,000
of each case at -j 1 and twice at -j 32 with 8 modules and compares every module's hash file; with
the code before, all 8 modules differed.

### Edits with errors stay incremental (2026-10-31)

Errors as you type (`kpp --lsp`, [ide.md](ide.md), "The language server as built") check the
program after every change, and a program being typed has errors most of the time. The server's
incremental paths took none: a kept file with checker errors was built from scratch (a walk could
not take back the errors it had reported: they were kept by text), and so was a file that did not
parse. On the full game that made fixing an error 12 to 23 s and taking out a half-typed line 30 to
44 s. Now:

- **A checker error belongs to the unit that reported it.** The resolver keeps each error with the
  units that reported it (the walk unit, an instance's check, a declared type's computation: the
  dependencies `RecordInto` records into, `reportingUnit`). A unit walked or checked again takes its
  errors back first (`forgetWalks`, `recheckInstancesOf`, a declared type forgotten:
  `Impl::forgetErrorsOf`) and reports what it still finds; an error another unit reported too stays.
  A cached answer whose computation reported an error reports it again to every later asker (it is
  collected with the answer's reads, `USE_ReportedError`, and replayed), so a walk answered from a
  cache does not lose it. Only an error reported outside any unit (the index's, a class instance's
  static_assert) still makes its file's walk a build from scratch (`unitlessErrorIn`). The layout
  static_asserts a unit met go with it too.
- **A body that does not parse is grafted with what the parser recovered.** The parser recovers
  inside a block up to its closing brace, so when every parse error of the new text is inside a
  function body that the parser ended at its closing brace (`errorsInBodies`), the declarations
  around it are what they were, and step 3b takes the file: the body is grafted with its
  `ErrorStmt`s, the file's parse errors are the new text's, and the build reports them and generates
  no code, as a build from scratch does. The same holds for a kept file with such errors, so the edit
  that fixes the line is a body edit too. A parse error outside bodies (a declaration half typed)
  is still a build from scratch; so are lexical errors.
- **What a build without code changed is emitted by the next one.** A build that generates no code
  (parse errors, a clash) leaves codegen's kept session behind (`Build::codegenBehind`); the next
  build carries its changed bodies and globals over to `rebuildLLVM`, and runs codegen in full when
  it changed what codegen cannot follow as such (functions added or removed, layouts, instances).
  With no code generated, no function
  counts as emitted for the errors either (`setCodeGenerated`), as in a build from scratch.
- **Reading.** The server reads only the files whose stamp (last write time and size, from the
  directory listing) is not the kept build's, and no editor's overlay stands for; each file's hash
  is made as it is read (on every thread) and kept, and the replay's fingerprint mixes the hashes.
  The C import's header stamps are checked once per build, on every thread (they were checked twice,
  one at a time: 40 ms each on the game). With `--quiet` nothing is lexed again for the report.
  `--verify-incremental`'s build from scratch reads every file.
- **Two scans on every thread.** A body edit scanned every instance record of the program twice,
  one shard at a time (`withBodyCopies`, a5afc850, and `forEachInstanceCopy` in the graft): 113 and
  76 ms on the game, now 12 and 8 ms.

The edit test has five steps more: an undeclared name typed in a body and fixed, and a line half
typed in a body together with a body edit in another file, the line taken out (the other file's edit
is emitted then: the server's program prints it), and that edit back; each through both servers
with `--verify-incremental`, all incremental.

Measured with F's language server client on the full game (scratchpad `lsp\measure.py`, the frozen
4c178a5b915 tree, run.cmd's sources; `--check-each-change`, each request timed from the change to
its answer; base a5afc850 against this change, two interleaved rounds each):

| check after | base | new |
|---|---:|---:|
| a body edit (a statement added and taken out, three times each) | 0.73 to 0.81 s | 0.39 to 0.44 s |
| typing `this->` on a line of its own (the body does not parse) | 5.8 to 12.6 s | 0.31 to 0.40 s |
| taking that line out again | 30.5 to 44.5 s | 0.49 to 0.72 s |
| an undeclared name typed | 8.1 to 17.6 s | 7.7 to 8.8 s |
| the undeclared name taken out | 11.9 to 23.3 s | 8.5 to 10.8 s |

The front end takes every one of these incrementally now (0 builds from scratch in either round).
The two error rows are codegen's: `rebuildLLVM` declines a program with an error ("codegen does not
support an unresolved name"), and a codegen with errors keeps no session (codegen.cpp, `keepTexts`),
so the error and its fix are each a codegen in full; that is the codegen thread's part. Of a body
edit's 0.4 s, codegen's rebuild of the module is about 0.25 s.

With the codegen thread's 006315e6 (codegen keeps its session across errors) as well, master
d336a43e, one round on the same tree: a body edit 0.37 to 0.44 s, an error typed 0.35 to 0.37 s, the
error fixed 0.37 s, `this->` typed 0.17 s, the line taken out 0.35 to 0.42 s; no codegen in full
and no build from scratch in the session.

### The link in the edit loop (2026-10-30: incremental, 3.8 s -> 0.5 s)

A first try under load (the machine 40 to 100% busy) showed no gain from `/INCREMENTAL` and added
nothing. Measured again on a quiet machine (1 to 36% busy), the game's 64 objects as run.cmd
builds them, every variant in each round (scratchpad link\measure.ps1, measure2.ps1, measure3.ps1:
response files differing only in the flags, run from programs\factorio). Seconds per round:

| link | rounds | exe |
|---|---|---:|
| link.exe `/OPT:REF /DEBUG /MAP` (run.cmd until now) | 3.52 3.87 3.97 4.98 4.26, 3.56 to 3.99 | 67 MB |
| the same with `/OPT:NOICF` | 2.37 2.42 2.30 2.54 2.55, 2.13 to 2.94 | 80 MB |
| link.exe `/OPT:REF /OPT:NOICF /MAP`, no PDB | 1.79 1.89 2.19 2.03 2.42 | 80 MB |
| lld `/OPT:REF /OPT:NOICF /MAP`, no PDB | 0.99 to 1.43 (13 runs) | 66 MB |
| link.exe `/INCREMENTAL /OPT:NOREF /DEBUG /MAP`, full (no .ilk) | 2.16 1.94 2.20 2.43 2.21 | 113 MB |
| the same, relinking after one object changed | **0.58 to 0.73** (8 runs, 1.19 the first) | 113 MB |
| the same without `/MAP` | **0.44 to 0.63** (8 runs) | 113 MB |

"One object changed": module 17 recompiled from its `.ll` with one function added, alternating
with the original each round, so every relink saw a different object (touching the file's time
alone relinks as fast). Identical-function folding was 1.5 s of the 3.8 s; a debug link no longer
folds (`/OPT:NOICF`), which also keeps every function at an address of its own, so a crash report or
a debugger never names a folded twin. The incremental relink beats lld without a PDB (1.0 s) and
keeps the PDB, so the crash report keeps naming functions from it and the debugger has it: naming
them from the map instead (the lld route) loses both and is slower. Copying the 113 MB executable
to bin\x64 takes 0.04 s.

What landed: `kpp --incremental-link` (a debug build's link with `/OPT:NOREF /INCREMENTAL`;
`/INCREMENTAL` rules out `/OPT:REF`, so the executable keeps the functions nobody calls; a release
build with it is an error). run.cmd links with it and without `/MAP` (nothing read the map), and no
longer deletes kpp\run\factorio.exe before a build, which made every link a full one: whether the
build linked is the link's own line in build.txt (`+ link ... (exit 0)`). The first build after a
clean one is a full link (2.2 s); every later one relinks what changed.

In the loop itself (run.cmd, a statement added to `BuildEntityAchievement::setup` and changed each
time, the converted tree of 10-29 23:31, one module recompiled), every other link was a full one at
first: 0.44, 2.43, 0.48, 2.03, 0.60, 1.75, 0.45, 2.31, 0.44 s. `/VERBOSE:INCR` said why: "10 (out
of 1035) modules have changed", then "undefined symbol '_Avx2WmemEnabled' has alternate name;
performing full link". run.cmd rebuilt native\factorio-native.lib on every build (3.0 s), and the
library came out a few bytes different each time. native\build.cmd now builds nothing when its
inputs are as at the last build (native\stamp.ps1: the C:\Factorio commit and a hash of every file
in native\; 0.25 s): the links after that were 0.52, 0.47, 0.46, 0.42, 0.45 s (the first one,
after the library changed, 1.84 s). Wall time of run.cmd for the edit, build and `--version` run:
11.9 to 14.1 s (the front end and codegen in full are most of it; the compile server's
incremental build is the way past that).
- **3c**: codegen keeps each function's result and rebuilds only what an edit changed. The codegen
  thread owns codegen's half (its queued work on destructor helpers, cleanups and module assembly
  reshapes the same structures); the interface the server needs:

```
// What emitting one function produced, kept between builds (one per emitted function: a function
// of the program, an instance, a lambda's call operator, a destructor helper...).
struct FunctionResult
{
  std::string ir;                          // its definition (and nothing that depends on other functions' order)
  std::vector<FunctionKey> requested;      // the functions it asked for (calls, address-of, vtables it needs)
  std::vector<const Ty*> layouts;          // the class layouts it used (fields, sizes, vtables)
  std::vector<const Decl*> globals;        // the globals it read or defined
  std::vector<std::string> errors;         // its errors, as a clean build reports them
  uint32_t module;                         // where it goes
};
// FunctionKey: what names a function across builds. A FunctionDecl* of the program (the fast path
// keeps the declaration objects, moving only the bodies), or the resolver's instance record (kept
// too) for an instance; the server gives codegen these, never pointers it re-creates.

class CodegenSession                       // lives in the server between builds
{
public:
  CodegenResult build(...);                // today's generateLLVM, keeping every FunctionResult
  // An incremental build: the functions whose bodies changed (re-emitted), the classes whose layout
  // may have changed (every function that used one is re-emitted). The functions emitted are the
  // closure of the requests from the program's functions, recomputed from the kept lists: new
  // requests are emitted, functions nobody requests any more are dropped.
  CodegenResult rebuild(const std::vector<FunctionKey>& changedBodies, const std::vector<const Ty*>& changedLayouts);
};
// CodegenResult as today, plus which modules changed: the server writes and compiles only those
// (the object cache already skips a module whose text hash is unchanged; this skips assembling it).
```

  The requirement on all of it: a module's text is a function of the set of FunctionResults in it
  and the types they use, in an order that does not depend on how they were reached, so that a
  rebuilt module is byte-identical to the same module from a clean build (`--verify-incremental`
  checks it on every incremental build in tests/incremental.ps1).

  **Measured by:** the incremental test's edits, and on the full game through the server a leaf body
  edit (`BuildEntityAchievement::setup`) and a widely used inline function's body
  (`MapPosition::operator+`), each against a no-change rebuild: codegen's time (target under 0.1 s
  for the leaf), the modules rebuilt (one), the wall time to a linked game, and
  `--verify-incremental` byte-identical.

### Edit pieces: an edited file's program functions in an object of their own (2026-11-22)

kovarex (2026-11-22): a body edit of a game test built in 2.6 s, "it should be sub 2 seconds". Where it went (factorio-test
debug, kpp 35345c734, timings written by the server at each step): 0.04 s reading, 0.06 s the walks, 0.12 s to codegen,
0.2 to 0.5 s codegen, 0.1 s the natvis, 0.7 s compiling the edited file's module's program piece (a 3.6 MB object: the
program functions of the 39 files in that module), then 0.7 to 1.0 s of link.exe's incremental link (0.36 s with no
object changed), and 0.2 s before the build. 512 modules made the pieces smaller but the clean build slower.

A compile server's debug build in pieces gives each file its builds edit (its bodies or whole functions) a program piece
of its own: output module 2M + e, after the instance pieces, in the order the files were first edited, at most 64
(CodegenOptions::editPieces, the driver's serverEditPieces). The file's program functions' definitions stay in their
module's texts; its module's program piece leaves them out (programPieceText's edit), and the edit piece is assembled
from them alone as a program piece is, its other names declared. The first edit of a file compiles its module's program
piece once more (without the file) and the new piece; every later edit of it compiles the small piece alone. A build from
scratch in the same server (one that is not incremental, --verify-incremental's) has the same pieces, so its outputs are
the same; a new server has none.

Measured on factorio-test debug, the same edit of tests/TestWireDraging.kpp made and taken back, quiet as Visual Studio
builds: 2.1 to 2.7 s before (kpp 1.2 to 1.6 s, link 0.7 to 1.1 s), 1.6 to 2.0 s after (kpp 0.6 to 0.8 s, link 0.7 to
1.06 s; the edit piece's object 0.86 MB), each build with --verify-incremental "the same as from scratch". With both
changes of the day, the whole build as Visual Studio runs it: a body edit 1.4 to 2.0 s (the first edit of a file 5.0 s,
its piece made), a test added or removed 2.6 to 2.7 s (10.6 to 15.1 s before 35345c734).

### Classes added or removed whole: fixture tests (2026-11-27)

kovarex (2026-11-27): a fixture test (`test Name : Fixture`) added, renamed or removed built the game's tests from scratch,
10 to 15 s. The parser declares a class for each (`class __kpp_fixture_S : public Fixture { ... void __kpp_body() BODY };`,
parseTest), and a class added or removed was "a change outside whole functions and data members". 1,054 of the game's
8,886 tests are fixture tests (319 of them GameViewFixtureWithAudio's).

A class of a namespace (the file's top level, a namespace's, a suite's) now comes and goes whole (BodyGraft's
functionsOnly):
- A kept class is one whose head (its first token to its `{`) and end (its `}` to its `;`) have places, side by side, at a
  new class's; its members are paired as before. A class not paired is removed or added with all of its tokens, its
  members with it, when it is a plain class (plainClass): written `class X ... { ... };` alone; no template, union, typed
  union, explicit type, file-private, friend or `when`; no nested type, static or deprecated member; every member
  function defined in the class (no out-of-line definition to attach) with no template, `auto` or `decltype`; its name
  declared nowhere else in its namespace (a forward declaration, a clash); not a scoped library's top-level class.
- The resolver takes it out (unindexClass: its entry, its scope and its member functions' local types' scopes in the
  index's counts, the walks of the class and of its members, their declared types' records, its scopes in the relations'
  list) and indexes the new one (indexClasses).
- What read its name (by symbol) is walked again and declared types that read it are followed, as for a function's name;
  a data member's or a global's declared type that read the same name anywhere (a class `Pair` beside std::Pair) makes it
  a build from scratch. Its member functions are added and removed functions for codegen; its layout goes as a dropped
  class instance's does.
- The instances that only the removed declarations' walks and declared types asked for go (GlobalScope::instancesUsedBy,
  with what the file's old walks asked for, to dropUnusedInstances): a removed fixture test's `__kppRunFixture<its class>`.
  A plain function removed left them in the index until then, counted in the report.

Three more things a fixture test's class needed:
- The diff (tokenMap) took a test added before another for the other's first token (`class`, or `void` for a plain test:
  the common prefix), so the other was taken out and added again. The runs of added and removed tokens now slide along the
  equal tokens around them to where declarations begin and end, and to meet a neighbouring run (alignToDeclarations): a
  friend function added before its class's `}` is that function now, not a changed class.
- Every fixture body is `void __kpp_body()`: one header, so its lambdas' tag (the parser's beginNumbering) was the first
  free one in the file's order, and a fixture test added above another renamed the other's lambdas ("a lambda or a local
  type was renumbered", codegen in full). A function's tag now takes in the names of the classes and namespaces it is in.
- A polymorphic class's type descriptor named its name through a string literal of the shared declarations, and the
  vtable of a class that declares no destructor names its destructor helper (`@kpp.dtor.X`, implicitDestructor), a shared
  function: either one new was "first use(s) added to the shared declarations", codegen in full. The descriptor's name is
  a constant of its own in the descriptor's entry (`@"typeinfo.X.name"`), and a destructor helper a rebuild writes first
  goes to its home module as a build from scratch's end puts it (weak_odr, declared by the modules that name it). A dropped
  layout's helper goes with it: a removed fixture class's, and its base's once nothing else destroys one.

Measured on factorio-test debug (kpp-factorio d9282947c45, the compiler of a0e29c729), quiet as Visual Studio builds, in
tests/TestAudioMusic.kpp, whose tests are all GameViewFixtureWithAudio's and have lambdas: a fixture test added between
the first two, its body edited, it renamed and removed, one added at the suite's end and removed, each build through one
server with --verify-incremental "the same as from scratch", none of them "not incremental", "codegen in full" or
declined. The same edits through a server without the check, three rounds each:

| edit | before (from scratch) | now |
|---|---|---|
| a fixture test added | 10 to 15 s | 2.44 to 2.45 s (4.09 s the first time: the file's edit piece made) |
| renamed | 10 to 15 s | 3.24 to 3.31 s |
| removed | 10 to 15 s | 2.90 to 2.95 s |
| a fixture test's body edited | | 1.66 to 1.70 s |
| nothing changed | | 0.22 s |

The server's own part ("walks and checks again" in its log): 0.2 s for an addition, 0.51 to 0.66 s for a rename or a
removal, which also drops the instances only the removed test asked for (dropUnusedInstances, a pass over every unit's
recorded uses; not timed apart); codegen assembled 27 to 47 modules. The game's tests on the last build: 9,586
tests, 5 failed, each needing what the data it ran with (C:\Factorio's, e66c75eaf3d of 2026-11-17, older than the
branch's tests) does not have: test-rotated-animation (three LuaRendering tests), car-with-deconstruction-alternative,
and core's prototype-info.lua for the new RotatedAnimationPrototype (LuaPrototypeInfo_CoversAllPrototypeTypes).

Specs: kpp/server_class_added_removed_renamed and kpp/server_fixture_tests_added_removed_renamed, whose header
`// steps: incremental` fails a step the server did not build from the program it kept; incremental.ps1's class steps.

### Design: codegen's results, home modules and module assembly (codegen thread, for review, 2026-10-30)

One structure for 3c and for the codegen items above (the destructor helpers copied into every
module, the 4.5 s serial assembly, the 3 s teardown), so that each step lands on its own and the
last one is the server's `rebuild`.

**Where the IR goes today** (the game as run.cmd builds it, master fb0ce0e, over the 64 module
files): 1,760 MB in all. 843 MB are the `kpp.dtor.*` helpers, 14 MB the other linkonce_odr helpers
(thunks, kpp.nodtor), 563 MB the modules' own function definitions, 123 MB type definitions, 72 MB
declarations, 39 MB constants, 21 MB comdat lines, 85 MB the rest (globals, startup lists).

**What emitting a function produces today.** Its definition goes into `bodies[k]`, k a hash of its
IR name modulo the module count; the texts are lists of entries sorted at the end, which is why
the output no longer depends on the threads. Besides its definition a function leaves *first-use
effects*, written by whichever function reaches them first and owned by nobody: a layout (`structs`),
a global and its startup constructor (globalForOnce, into `decls` or `moduleDecls[k]`), a constant
(one per module and content, `moduleConstants`), a vtable (per module, `vtablesIn`), a helper
(`emittedShared`: the destructor thunks, pointer-to-member thunks, the dyncast helper), a lambda's
call operator or an instance (the worklist). Helpers go into `shared`, which every module gets
whole; types and external declarations into `decls`, which every module gets filtered;
`moduleText` then scans each module's whole text for `@names` to add `declare` lines. Two
consequences: the copies (helpers and types in all 64 modules), and that no function's output can
be replaced alone, since what it caused first belongs to no one.

**Proposed: everything emitted is an item with a stable name, and every item records what it uses.**

```
struct Item                     // kept between builds by the CodegenSession
{
  std::string name;             // IR name: a function's, a global's, a helper's, `%struct.<hash>`, a constant's content hash
  Placement placement;          // Own (a function, in module hash(name) % N), Home (one definition in module
                                // hash(name) % N, declared where used: helpers, globals, vtables, typeinfo),
                                // Private (a copy in each module that uses it: constants, type definitions)
  std::string text;             // its definition, nothing order-dependent in it (as today's entries)
  std::string declare;          // what a module that uses it but does not hold it writes (Home and Own)
  std::vector<std::string> uses;     // the items its text names (calls, constants, types, globals, helpers)
  std::vector<FunctionKey> requested; // the functions it asked to be emitted (today's worklist entries)
  std::vector<const Ty*> layouts;    // the class layouts it read
  std::vector<std::string> errors;   // as a clean build reports them
  const Decl* decl;             // for a function: its declaration (and the instance's arguments), for rebuild()
};
```

A function's FunctionResult (the 3c interface) is its Item; a first-use effect becomes an Item of its
own the first time any function names it, and every function that names it lists it in `uses`, so
it stays as long as anyone uses it. An item's text is a function of its name and the program, never
of who reached it first (true today for constants and helpers; globals' startup constructors need
their temporaries numbered from zero, which globalFor already ensures).

**Module k** is then a pure function of the items: the header; the Private items used by module k's
items, sorted; the Home items whose home is k, sorted; a `declare` for every Home or Own item used in
k and held elsewhere, sorted; k's Own items, sorted. The `uses` lists replace the scan of the text
for `@names`, and each module is assembled on a thread of its own once emission is done (64
independent jobs instead of 4.5 s on one). The helpers stop being copied: **843 + 14 MB become about
13 MB**, defined once in their home modules (linkonce_odr stays, harmless). Type definitions become
Private items written only where used (123 MB today, every type in every module). Expected: the IR
from 1.76 GB to about 0.85 GB, clang's work and the assembly roughly halved, and smaller modules
possible (256 instead of 64) once a module no longer carries a fixed 15 MB of helpers.

**rebuild(changedBodies, changedLayouts)** on these items: drop the Items of the functions whose
declaration is in changedBodies (all of its instances, and the lambdas and local classes inside it:
their names carry the enclosing instance's mark and token, so a body edit renames them and the old
ones go unreached) and of every item whose `layouts` meets changedLayouts; emit those again through
the same emitter as a clean build, so an item's text cannot depend on the path; then recompute the
reachable set from the roots (the program's non-template functions, startup functions, vtables'
slots) through the kept `uses` and `requested`, without emitting what is kept; emit new requests,
drop unreached items. A module is assembled again when the set of item names it holds or uses, or
one of their texts, changed; the server compiles the modules whose text hash changed (the object
cache already skips the others).

**Notes on the interface above.** `FunctionKey` as the resolver's records works: codegen keeps
`decl` and the instance's arguments in each Item and maps the server's keys to the Items of that
declaration; inside codegen the IR name stays the key (stable while the declaration and its types
are). Layouts are recorded as canonical class types (canonicalClass), the keys structFor uses.
Errors stay per Item and are reported sorted, as now. Inlining (the templates thread's design
above, step 1 landed in callFunction as 9b36a63) copies a callee's body into its callers, so an Item
also records the bodies it inlined (`inlined`, FunctionKeys): an edit of an inlined body re-emits
its callers, as a layout change re-emits its users. move and forward, all step 1 inlines, are the
library's, whose change is a full rebuild anyway.

**Placement is stable across edits.** A function's or a home item's module is hash(IR name) %
module count; the IR name is printed from the declaration and its types alone (never from the
order anything was reached), so an unchanged function or helper stays in its module whatever else
changes, and a module's object is reused unless one of its own items changed. The module count is
fixed by the configuration (2 x the threads, at most the file count: 64 for the game on this
machine); a different count is a different build (all modules new), as a different `-j` is today.

**Order of work**, each step landed with its measurement and run_tests' byte-for-byte checks:
1. Codegen's teardown skipped (its 3 s of freeing; the process exits, the server frees on its own
   thread). Measured: codegen's wall time on the game. *Landed 8280967: codegen 13.2, 12.5, 13.2,
   18.3 s -> 10.1, 9.8, 11.5, 13.4 s, interleaved on the shared machine; output unchanged.*
2. Chained cleanups: each landing pad continues into the previous one's instead of destroying again
   everything built before it (ControlSettings' constructor, 875 k lines, a quarter of clang's
   critical path). Measured: that module's size and clang time. *Landed e243d6d: the constructor
   875,042 -> 11,956 lines (481,670 -> 1,960 calls of ~String), its module 99 -> 25 MB and clang on
   it 7.6 / 5.4 -> 1.7 / 1.2 s; the game's IR 1,759 -> 1,644 MB, clean clang 10.9, 11.1, 10.3 s ->
   9.5, 5.1, 5.9 s.*
3. Home modules for the helpers, per-module type definitions, declares from recorded `uses`
   instead of the text scan, and parallel assembly. The output changes once (smaller). Measured: IR
   size, codegen's assembly time, clang's total and slowest module, the link. *The destructor
   helpers' home modules landed first: the game's IR 1,631 -> 785 MB; clean builds interleaved (the
   machine shared): clang 5.0, 7.8, 7.9 s -> 6.4, 3.2, 3.5 s, codegen 8.6, 9.9, 9.2 s -> 8.5, 8.6,
   8.9 s; --dump-data's checksums and the 19 menu maps unchanged. A home definition is `weak_odr`:
   as linkonce_odr the release build's optimizer dropped it from its home module, which did not
   call it, and the link missed it. ThinLTO release build of the game: link 130 -> 102 s, wall 154 ->
   125 s, the executable 52,862,976 -> 52,864,000 bytes (ThinLTO imports the helpers it inlines).
   (Both release executables stop at their command line, "Error opening '--benchmark'", before and
   after: the release game has never run; to look at.)* *Then the modules assembled on all threads
   (each module's own texts freed once assembled) and each module given only the type definitions
   it names, and those they name: the IR 786 -> 668 MB; codegen 11.8, 11.1, 8.5 s -> 10.2, 9.3, 6.9 s;
   clang 6.0, 7.0, 6.9 s -> 6.9, 5.0, 3.1 s; wall 28.9, 32.1, 23.7 s -> 28.8, 25.7, 17.6 s (clean
   builds, interleaved, the machine shared). The declares still come from a scan of each module's
   text (now on its own thread); step 4's recorded `uses` replace it.*
4. Every emission recorded as Items (what step 3 placed by name, now with its `uses`, `requested`
   and `layouts`), and the modules assembled from the Items: byte-identical to step 3's output.
   Measured: the cost to a clean build (target: within a few percent). *First part landed
   2096299: each definition carries the `@names` and types its text uses, found on the thread that
   emitted it (Shared::Definition), and a module is assembled from those (no scan of its whole
   text): all 64 of the game's modules byte-identical; codegen 8.3, 7.4, 9.6 s -> 7.1, 6.7, 6.1 s.*
5. CodegenSession::rebuild with the resolver's 3b, measured as 3c says above. *In-process part
   landed 638cf03: a definition records its owner (the function whose emission added it, or itself
   for what is emitted once at a first use: a global's constructor, a lambda's function-pointer
   thunk), and what a function adds on every emission (static locals and their guards, static
   InitializerList arrays) is an owned entry joining its module's declarations when they are
   finished. `KPP_CHECK_REBUILD=n` emits every n-th function again in the kept state and assembles
   the modules again: on the game n=50 is 1,424 functions, n=7 is 10,168, and 0 of 64 modules
   differ; one function is emitted again in 0.093 s and its module assembled in 0.027 s. What the
   server's part needs: from 3b, the FunctionDecls whose bodies changed (their functions are
   emitted again under their owners' names, their old definitions and owned entries dropped
   first); the kept session (Shared and emitters, today freed on a detached thread) held by the
   kept Build; then only the modules whose definitions or entries changed are assembled again, and
   a first use that adds to the shared declarations (a new global or helper) assembles all.
   Not yet: an item that only an edited body used stays (a clean build would not have it), which
   --verify-incremental reports; to be dropped by use, as types already are.*

#### Step 5b: what codegen proposes to the kept Build (codegen thread, for the resolver thread, 2026-10-30)

The interface, in codegen.hpp:

```
struct CodegenSession;  // codegen's state between builds: the shared texts, layouts, names, per-module
                        // definitions with their owners, the emitters; it points into the program
                        // (GlobalScope, types, the parsed files), so it is destroyed before them

// As today; with keep, the session is handed back instead of freed on a detached thread.
CodegenResult generateLLVM(..., std::unique_ptr<CodegenSession>* keep = nullptr);

// After 3b checked the changed bodies again: emits again the functions whose declarations got new
// bodies (and what their emission newly asks for), drops what their old emission added (their
// definitions, their lambdas' operators, their static locals), and assembles again the modules that
// changed (all of them when a first use added to the shared declarations: a new global or helper).
// Returns every module, as generateLLVM does, and which ones changed.
CodegenResult rebuildLLVM(CodegenSession& session, const std::vector<FunctionDecl*>& changedBodies);
```

What the kept Build does with it: it holds `std::unique_ptr<CodegenSession> codegen` (declared after
what the session points into, so it is destroyed first); a build from scratch fills it (`keep`);
incrementalBuild hands rebuildLLVM the FunctionDecls 3b moved new bodies into, under 3b's own rules
(non-template, nothing deduced from the body, the instance set unchanged), and builds from scratch
when there is no session or 3b declines. `--verify-incremental` compares as today; until stale items
are dropped by use (above), a body edit that stops using the only use of a constant or global shows
there as a difference, never silently.

Cost to a clean build in the server: the session is what codegen freed on a detached thread
(about 1 GB for the game), kept instead; a build in its own process does not keep it.

## Parallel front end: contention, not work (2026-10-29, evening)

The front end on the headline tree had grown to about 4 s (read, imports, parse and index 1.1 s;
resolve 2.6 to 4.4 s), with 18 k class and 72 k function instantiations checked. A sampling
profiler over all threads (temporary, not committed: it suspends every thread of the process each
millisecond and unwinds its stack; threads stopped in ntdll are counted as waiting, and where they
wait is reported apart) showed that the resolve phase was not short of CPU but of parallelism:

- The same tree resolved on one thread (`-j 1`) in 9.4 s, while the 32-thread run spent 66 s of
  thread time in resolveFile (the per-file times summed) and 30 to 70 s of process CPU: about
  seven times the work, burnt in contention.
- On average 1.5 of the 32 workers were running; the rest waited, nearly half of the waiting in
  one lock: `SymbolTable::name` took the symbol table's mutex on every call (trait names,
  conversions, lookups ask for names constantly). A fifth of the rest was `recordInstanceSubst`'s
  single map under a single mutex.
- The function-instance maps hashed their keys (pointer bytes) one byte at a time, and chose the
  shard by the same hash modulo 64, so within a shard all keys shared their low six bits and the
  map used one bucket in 64: long chains under the shard lock.
- Type traits (isTriviallyCopyable, isConstructible, isAbstract) walked a class's special members
  and bases on every query: a fifth of the busy samples.

Fixed (each measured paired on a frozen copy of the converted tree, front end only, five runs;
the machine is shared, so minima and medians): word-wise key hash and top-bit shards (2884b16),
a per-(trait, types) answer cache (e46314f), lock-free `SymbolTable::name` (5cca409), sharded
instance substitutions (af28a09). Together, master 7fa0dc4 against 92342eb:

| frozen headline tree, front end | before | after |
|---|---:|---:|
| resolve, 32 threads, median of 5 | 3.34 s | **1.03 s** |
| resolve, 32 threads, min of 5 | 2.04 s | 1.03 s |
| process CPU, 32 threads, median | 52.6 s | 18.4 s |
| resolve, `-j 1` | 10.8 s | 9.1 s |

Errors, function counts and the canonical count are unchanged. Not done: starting the largest
files first (ValueToWidget.kpp, 0.7 MB, alone took 2.2 s and started late) made no difference at
32 threads once contention dominated, and it changed the typed-expression count, so it was left out.

**The front end was not deterministic; it is now (step 2 below).** Two runs of the same tree on
32 threads typed a slightly different number of expressions (6,707,129 against 6,720,488, about
0.2%); one thread was stable. What differed, found by dumping every expression's type per file
(the environment variable `KPP_DUMP_FILESTATS=path` writes each file's statistics) and every
instance walk, and diffing a `-j 1` run against loaded `-j 32` runs:

- **Different types, of one kind of expression: a name of an `auto` function.** A call
  `f(x)` names f; the name's own type was `auto(...)` when f's file had not been walked yet and the
  deduced type when it had, so it depended on which thread walked which file first. Worse, a
  function template's own generic walk cached what its uninstantiated body deduced (a closure type
  of the generic body, no instance's type) as the template's type, and names of the template then
  read that. The *calls'* types were right in every run (a call's result always went through the
  instance), and codegen takes a call's type from the call, so this produced no wrong code that we
  know of; but it was a wrong type on a node, readable by anything that asks. Fixed: a name of a
  non-template `auto` function gets the type its one instance deduces, deduced then if need be, and
  a template's generic walk no longer caches its body's deduction.
- **Instances checked twice or not at all.** The same function instance reached with its
  substitution's pairs in another order had another claim key, so it was checked twice in some runs
  (claimInstance sorted its pairs, claimFunction did not); and a non-template `auto` function was
  checked as an instance by callers that came before its file's walk cached its return type, and
  not by callers after. Fixed: both keys are ordered, and callers always go through the instance.
- **Statistics counted by whoever asked.** An instance's walk added its counts to the walker that
  asked for it first; when that was a probe (a requires-expression's, whose counts are dropped) the
  instance went uncounted, and nested instances were counted again in every enclosing instance's
  total (11.2 M "expressions inside instantiations" were 4.57 M). Fixed: each instance's counts go
  to one total, once. "First seen at" places and the reports' ties are ordered by place and name
  (symbol ids depend on which thread lexed what).
- **Uses of a global `auto` constant whose initializer does not type** (Lua's `const auto
  LUAL_BUFFERSIZE = BUFSIZ;` where BUFSIZ's import failed): a use read the initializer's type when
  the constant's own file had walked it and deduced on the spot when not, so the use was counted
  as "unknown because auto" or not by the order (the types were unknown both ways). Fixed: only a
  known initializer type counts as walked; a declared type is cached only when known and
  auto-free (an unknown one could come from the depth limit of whoever asked first); a failed
  deduction is counted once, by the declaration's own file's walk.
- **Types interned.** The number of distinct types interned still differs by one or two: paths
  that are equivalent but taken in another order intern different intermediate types. It is a
  cache's size, so the determinism check leaves that line out.
- **Requires-expressions** are probed per argument type on the concept's shared nodes, so those
  nodes keep whichever probe wrote last; their types are never read for code, only each probe's
  answer, which does not depend on order.

`tests/determinism.ps1` (run by run_tests.cmd, failing it) builds three test programs at `-j 1`,
`-j 8` and `-j 32` and requires byte-identical IR and reports, and when the converted game exists
(after convert.cmd) requires the headline front end's report to be identical at `-j 1`, `-j 8` and
twice at `-j 32`. Under load (a second compile running beside it) master differed in about one run
in six; after the fixes, 0 of 10.

### Design: instantiation checks as tasks (done: steps 1 to 3)

Today a walker that needs a class instance claims it and checks it inline: the instance's
declarations and then every member body (`instantiateClass` -> `checkMemberBody`, 31% of the busy
samples), before returning to its own file. A thread asking for an instance another thread is
building spins on `yield` until it is done. So one file drags its whole instance tree onto one
thread, and the waiting threads burn CPU.

1. **Waits block instead of spinning.** `state.wait()` / `notify_all()` (C++20 atomic wait) in
   place of the yield loops in claimInstance's, claimClass's and claimFunction's consumers. No
   change in results; CPU only.
2. **Member bodies become tasks.** Instantiating a class does what its users need now (the
   declarations, base classes, layout facts, members' declared types) and queues the check of each
   member body as a task, keyed by (instance, member). Members whose return type is deduced
   (`auto`) are still checked when a caller needs that type, by the caller, as today. All workers
   take tasks after their files and whenever they would otherwise wait; checking a body may queue
   more. The phase ends when the queue is empty.
3. **Results independent of order.** An instance's typing must not depend on what other instances
   have finished: an instance found on the current thread's own stack (a cycle) gets a fixed
   answer (the declared type, never the partial body), and one being built on another thread is
   waited for. Errors and statistics are collected per instance and sorted at the end, as codegen's
   are.
4. **Checked by** comparing the whole of stdout and stderr between `-j 1`, `-j 8` and `-j 32` and
   between repeated runs: they must be byte-identical, as codegen's IR is. A new determinism check
   runs this on the headline tree.

Expected: resolve close to `-j 1`'s 9 s divided by the workers that have work, so well under a
second, and no CPU burnt waiting. Order of work: 1 (small, alone), then 3 with its check (it is
the property the rest relies on), then 2.

Done so far (numbered as landed: step 1 = item 1, step 2 = items 3 and 4):
- Step 1 (cee6aa6): waits block. No measurable change (resolve median 1.05 -> 1.03 s): by then
  waits were rare, so it removes a worst case rather than a cost.
- Step 2 (932b4c4 and the follow-ups to 098b96e): the output does not depend on the thread count,
  as above. Cost: none measurable at 32 threads (median 1.07 -> 1.12 s, within the noise); `-j 1`
  7.9 -> 7.5 s.
- Step 3 (item 2): while the files are resolved, a class instance's member bodies and a function
  instance whose result nobody waits for are queued as tasks; one pool takes files, then tasks
  (GlobalScope::resolveAll), until nothing is queued or running. A walk that needs a queued
  instance's deduced return takes its check over on the spot (an atomic exchange decides who runs
  it), at the depth of the walk that asked, so the depth limit and the results do not depend on
  who ran it; the statistics and errors are those of `-j 1` exactly, and tests/determinism.ps1
  passes. Per member body the tasks cost more than they spread, so a class instance is one task.
  The headline tree's front end (CommonUtil, Agui, cxxopts, StackWalker, Lua, src), five paired
  runs: resolve median **1.57 -> 1.25 s** (min 1.55 -> 1.25 s), CPU about the same. A first version
  that queued only class instances' member bodies, and drained them after the files, was 0.15 s
  slower: the files' own function instances kept a few threads busy while the rest waited.
- Step 4 (2026-11-08, thread A; D's review in the notes folder): a class instance's member bodies
  are checked where they are used, as C++ instantiates a member function's definition
  ([temp.inst] 11), no longer all of them with the class. Checked with the class: its virtual
  member functions and destructor (the vtable), its member specializations, and every member of an
  explicit instantiation definition (`template struct Box<int>;`, [temp.explicit] 10, at the end
  of its file's walk). The others: where a call, an operator, range-for's begin/end or argument-
  dependent lookup's hidden friend picks them (Walker::demandMember, from returnTypeOfCall: the
  declaring instance's record, the one the class's check would make), and whatever codegen asks for
  through instanceBody. Measured before it: of 353 k member bodies checked before codegen, codegen
  used about 25%; of 86 k checked during codegen, about 15%. The game's IR is byte-identical (1.25
  GB with debug information) and its errors are the same lines.
  `kpp factorio debug --check --verbose --no-server` on factorio-in-kpp, both kpps built with
  KPP_LLVM_DIR (the same allocator: rpmalloc), 10 rounds alternating, a quiet window, medians:
  resolve **0.887 -> 0.704 s**, instance CPU **18.5 -> 7.4 s**, wall 2.45 -> 1.99 s (minimums
  0.849 -> 0.681 s, 17.9 -> 7.3 s, 2.16 -> 1.83 s). The statistics change meaning here: member
  bodies checked inside instantiations 437,140 -> 114,815, function template instantiations
  83,534 -> 48,646 (those only unused members called), class instances 19,657 -> 17,193, distinct
  types 542,535 -> 425,627; a comparison of these counts across this step compares different work.
  The members codegen still checks itself (about 10 k plain members, 3 k static ones, 1.5 k
  operators, no constructors: down from about 80 k) print an error in them after codegen's own line.

## Parallel codegen, first step (2026-10-29)

Codegen now emits functions on all threads (`--codegen-threads N`, default `--threads`): level by
level (the functions the program writes, then each round of instantiations they asked for), each
emitter with its own function state and caches, the class layouts, closures, globals and output
shared under one lock, the sets of names asked for and declared in 64 locked shards. What it
emits does not depend on the thread count or on timing: names come from contents (fe55d9e), the
output is sorted, every use of a failed layout or global reports the same error, and the errors
are sorted. Frozen headline tree (the evening's copy), headline command, machine shared with other
builds (48% busy):

| | codegen | wall | stderr lines |
|---|---:|---:|---:|
| `--codegen-threads 1` | 8.69 s | 15.7 s | 26,094 |
| 32 threads (two runs) | 4.07 s, 4.08 s | 11.8 s, 14.3 s | 26,094, 26,094 |

A first 2.1x: the layouts are still built under the shared lock (the largest holder, about 1 s
of it), and every emitter lays out each class it meets once more for its own cache. Run to run,
the error lines differ only in the "requested by" part (which function asked first) and in about
ten lines around function-local statics used by generic lambdas.

## Whole converted src, evening of 2026-10-28 (d549f69)

Input: the headline inputs (CommonUtil, Agui and `src/` with the stdlib,
4,099 files, 40 MB, 0.98 M lines, 6.3 M tokens), the headline command (`--emit-llvm`), a frozen
copy of that day's convert.cmd output. Three runs: **8.1 s, 8.8 s** and 12.1 s wall (the last
while another thread was building), peak working set **1.0 GB**, 31,735 codegen errors. Phase
split of the first run (when each driver line appears):

| phase | wall | notes |
|---|---:|---|
| read + lex | 0.9 s | read 0.81 s (the file cache partly cold after a fresh conversion), lex 0.06 s |
| C header import | 0.4 s | 50 headers, cached |
| parse + index | 0.1 s | |
| resolve + check + template instantiation | 1.5 s | 14.6 k class and 42.2 k function instantiations checked |
| **front end total** | **2.9 s** | 2.1 s with a warm file cache |
| codegen | 5.4 s | single-threaded; 120,737 functions, 15,043 structs; errors, so no IR is assembled |

What changed in codegen since the morning's measurement below:

- The "out of memory" stop is gone (69ffce0): it was an out-of-bounds read of a function's
  parameter list (a garbage string copy asking for 7 exabytes), not memory. Past it, a wrong
  deduction from a brace list made codegen run forever, which a limit of 64 nested instantiation
  requests now turns into an error (design.md section 3; the whole game needs 12).
- Single-threaded codegen got 31% faster (6388d00, ba670ed), profile-guided with a sampling
  profiler: class sizes and alignments are remembered instead of recomputed from the fields on
  every use, qualified names and function IR names are cached instead of rebuilt as strings per
  call site, member lookup no longer builds the qualified name of every member of the class, a
  layout is found by any spelling of its type, constructor overload choices are cached, and an
  error's line number comes from a table instead of counting newlines. Same tree, same master,
  three runs each: **codegen 8.35 to 8.49 s -> 5.71 to 5.83 s**.
- The occasional run that never ended (400+ s at 1 GB, about one in four) is fixed (4c98ac0): two
  recursions without end overflowed the stack, and the overflow handler then allocated inside a
  heap the overflow had interrupted. Both recursions are errors now, codegen runs on a thread with
  a 1 GB stack, and an overflow that still happens ends the process with the function's name.
- The function count is not comparable with the morning's: functions that depend on a class
  whose layout cannot be built correctly now fail early instead of compiling against a wrong
  layout (96629a6, the headline correction to about 38 k errors).

Parallel codegen is not done yet. Codegen re-types each template's body in place in the shared AST
before emitting an instantiation of it (GlobalScope::retypeFor), and the checker's instantiation
checks running inside those re-types write into other templates' ASTs too, so two threads cannot
emit instantiations safely: they would read each other's types and emit wrong code without an
error. The fix is that each instantiation owns its typed body (design.md, "Instantiations own their typed
bodies": a copy of the template's body per instantiation, typed in place and kept, measured at
0.6 to 0.9 GB), followed by a parallel driver with output that does not depend on thread timing. It
waits for kovarex's go, since it changes resolver.cpp. The same writes make the parallel front end
nondeterministic today: the headline moves by a few lines between identical runs, and `-j 1` gives
about 2,000 fewer spurious overload failures than `-j 32` (resolver thread's measurement).

## The full src past IR for the first time: clang and the link (2026-10-28, night)

`kpp --keep-going --exe` (e7d4669) compiles and links what codegen emitted although it reported
errors: the functions the errors left out are only declared, so the link lists them. Same inputs
as above, the game's own Release builds of its C libraries (C:\Factorio\vs2022\Releasex64: lua,
sdl, sdl-mixer, curl, zlib, zstd, minizip, ogg, vorbis, opus, opusfile, re2, crc32fast, stb,
fontstash, glad, imgui, trio, open-vcdiff, stack-walker) passed with `--lib`.

| step | wall on 32 threads | notes |
|---|---:|---|
| codegen, 64 modules | 12.4 s | 128.5 k functions, 379 MB of IR (single module: 5.4 s; the module assembly is still slow, see below) |
| clang -O0, 64 modules | **6.0 to 6.3 s** | sum of the module times 54 to 56 s; one module takes 5.3 to 5.5 s of it (below) |
| clang -O2, 64 modules | 228 s | sum 517 s; that one module alone 224 s (measured before the modules were balanced) |
| link, lld | **1.6 s** | with /FORCE (10,915 unresolved symbols); link.exe: 3.4 s, stops at a duplicate symbol without /FORCE:MULTIPLE |

What the numbers depend on:

- **One function is most of the backend.** `ControlSettings::ControlSettings(const PropertyTree&,
  KeyboardLayout)`, about 1,400 lines of kpp (key bindings, one after another), becomes 875 k lines
  of IR, 70 MB, with 481,672 destructor calls. Every one of its 981 cleanup pads destroys all the
  objects alive at that point, so the cleanups grow with the square of the number of objects.
  Cleanups chained scope by scope (each pad destroys what its scope added and unwinds to the
  enclosing one, as clang's do) make it linear. Without the one outlier, the remaining module time
  spread over 32 threads would be about 2 to 3 s at -O0 and about 16 s at -O2 (estimates from
  the measured sums, 54 s and 517 s, not measurements).
- **Balance.** Instantiations used to land in the module of whoever asked for them first, which
  piled the library's into a few modules (the slowest -O0 module took 7.7 s before, 5.3 s after);
  they now go to the module their name hashes to.
- **Module assembly.** Splitting into 64 modules costs 7 s more than one module: every module
  carries the whole shared declaration text (all struct types and globals), copied 64 times, and
  filtered line by line per module. Per-module declarations (only what the module uses) are the
  fix, and they also make a module's text change only when something it uses changes, which the
  object cache needs.

## Whole converted src, morning of 2026-10-28 (de690f4)

Input: CommonUtil, Agui, all of `src/`, the stubs and the stdlib: 4,412 files, 41 MB, 1.04 M lines,
6.4 M tokens. `kpp --exe` on it, three runs: **8.3 s, 8.5 s, 9.2 s** wall, peak working set
**1.03 to 1.04 GB**. The phase split (the time each driver line appears, warm file cache):

| phase | wall | notes |
|---|---:|---|
| read + lex | 0.1 s | 0.03 s read, 0.06 s lex, 17 M lines/s (cold file cache: read 0.95 s) |
| parse | 0.07 s | 3.7 M nodes, 331 MB AST; 40 parse errors in 17 files |
| (between lex and parse lines) | 0.3 s | stdlib, C header import (cached), setup |
| index | 0.05 s | |
| resolve + check + template instantiation | 1.0 s | 5.7 M expressions (94.5% typed); 13.8 k class and 33.3 k function instantiations checked |
| **front end total** | **1.5 s** | |
| codegen | 6.4 s | single-threaded; 139,309 functions, 16,968 structs |
| IR text, clang, link | not run | codegen reports errors (about 19 k lines), so no IR is assembled |

Notes on the numbers:

- The coordinator's earlier "0.2 s front end" was parse and resolve before the checker and
  instantiation existed; with full type checking it is 1.5 s.
- The `instantiate:` line says "51 s of CPU"; that cannot be CPU time (the phase takes 1.0 s wall
  on 32 threads), it is a sum of nested per-request times. Ignore it as a cost.
- Codegen stops with "out of memory after ~79 k template instantiations (~6.4 k remaining)" while
  the process's peak working set is 1.04 GB on a 128 GB machine. That `bad_alloc` is therefore not
  memory exhaustion but one absurd allocation request (a wrong size somewhere), a bug to find, not
  a limit to raise.
- Codegen costs 46 microseconds per function here against 13 on the synthetic program
  (the prototype's "Backend at scale"): real game functions are bigger and request more
  instantiations.

## The largest converted program that builds: CommonUtil + Agui

The Agui smoke test (converted CommonUtil and Agui, 210 files, 45 k lines; convert.cmd builds and
runs it) is the real converted code that goes all the way to an executable. Three runs each, no
cached objects:

| | wall | codegen | clang (64 modules, 32 threads) | link |
|---|---:|---:|---:|---:|
| debug (-O0) | 0.86 to 0.88 s | 0.25 s, 5,620 functions, 13.7 MB IR | 0.31 s | 0.13 to 0.14 s |
| release (-O2) | 1.0 to 1.9 s | 0.19 to 0.26 s | 0.63 to 1.36 s | 0.09 to 0.26 s |

The spread in the release runs is the machine: another thread was building at the same time.
clang run on each module alone, one at a time, fitted to a cost per KB of IR: **-O2 0.49 to
0.56 ms per KB** (two sessions); -O0 0.066 ms per KB in the quiet session (the second session's
-O0 numbers were dominated by the concurrent load and are not used). On the synthetic program the
same costs were 0.040 ms (-O0) and 0.93 ms (-O2) per KB: real code is 1.6x dearer at -O0 and about
half the price at -O2. The converted code produces 2.4 KB of IR per function.

## Projection for the whole game

Assumptions, each a range:

- **Functions:** 140 k to 200 k. 139 k are emitted before codegen stops, 6.4 k instantiations are
  still queued, and the 32,884 codegen errors include unresolved calls whose
  targets, once resolved, request more instantiations.
- **IR:** 330 to 600 MB: 2.4 KB per function, plus the repeated struct types and `linkonce_odr`
  copies that grow with the number of modules.
- **Parallelism of clang over modules:** 12x to 20x on 32 threads (the synthetic program got 12x
  at -O0 on 64 modules; bigger modules amortise process start better).
- **Front end:** 1.5 s, as today; fixing the remaining errors adds checked code, removing
  converter workarounds removes some. Plus 1 s of reading on a cold file cache.
- **Codegen:** 6.5 to 9 s single-threaded (today's 6.4 s plus assembling the IR text, which is
  skipped today); 0.5 to 1 s once it runs per file in parallel, the next step after the errors.
- **Link** (lld, no debug info): 0.5 to 1.5 s. Debug info is not emitted yet; it adds to clang
  -O0 and to the link, guessed at +30% to +100% of those two.

### Debug clean build (C++: 62 s)

| | front end | codegen | clang -O0 | link | total |
|---|---:|---:|---:|---:|---:|
| codegen single-threaded (today's design) | 1.5 s | 6.5 to 9 s | 1.5 to 3.5 s | 0.5 to 1.5 s | **10 to 15 s** |
| codegen parallel | 1.5 s | 0.5 to 1 s | 1.5 to 3.5 s | 0.5 to 1.5 s | **4 to 7.5 s** |
| parallel, with debug info | 1.5 s | 0.5 to 1 s | 2 to 7 s | 1 to 3 s | **5 to 12 s** |

### One-line edit inside a function body (C++: 16 s)

The driver already keeps the object of every module whose IR text did not change, so clang
compiles one module (0.05 to 0.3 s).

| | total | dominated by |
|---|---:|---|
| new process, codegen single-threaded | **9 to 12 s** | codegen |
| new process, codegen parallel | **2.5 to 4.5 s** | front end and link |
| persistent compiler process (re-parse one file, re-check what depends on it, re-emit its module) | **0.5 to 2 s** | the link |

With the persistent process the link is the floor; going below it needs incremental linking or
reloading changed code into the running game, neither planned yet. An edit that changes a widely
used class layout (C++: 55 s through the PCH) changes every module that uses the class and costs
close to a clean debug build, 4 to 12 s.

### Release build (Factorio's C++ release build: not measured yet)

| | total | assumptions |
|---|---:|---|
| per-module -O2, no cross-module inlining | **13 to 28 s** | 165 to 345 s of -O2 CPU over 12x to 20x |
| kpp inlines trivial functions at IR emission | **15 to 35 s** | IR grows 10% to 30% |
| ThinLTO over the modules | **18 to 50 s** | ThinLTO typically costs 1.2x to 2x plain per-module -O2, with a serial thin-link step |

A one-line edit in a release build recompiles one module at -O2 (0.3 to 1 s) on top of the
incremental debug numbers, with or without kpp-side inlining; with ThinLTO the importing
modules are recompiled too, so a few seconds.

**ThinLTO is what release builds do (2026-10-29).** Since instantiations go to the module their
name hashes to, a hot callee is usually in another module than its caller, and per-module -O2
cannot inline it: the library benchmarks (compiler/bench/stdlib/run.cmd, 57 modules) ran up to
20 times slower than one module (sort.int 80 ms against 44, map.lookup 119 against 72,
vector.insert front 897 against 46). `--release` with several modules now compiles each to
ThinLTO bitcode and links with lld (`-flto=thin`, back ends on the compiler's threads, a cache next
to the executable): every benchmark is within noise of the one-module build again (sort.int 43.1,
map.lookup 74.0, vector.insert front 45.9). The benchmark builds in 0.2 s of compiling and 0.3 s of
link instead of 0.27 and 0.08. The full game's release build has not been timed this way yet.

## What would move these numbers most

1. The remaining codegen errors, so that the first real full-game IR replaces the extrapolation
   above (the `bad_alloc` is found and fixed; the errors are counted honestly now, about 32 k,
   most of them behind about 260 classes whose layout cannot be built).
2. Parallel codegen: 5.4 s (single-threaded, after the 31% of 2026-10-28) down to under 1 s, the
   single largest item in every debug number; it needs typing frames first (above).
3. The persistent compiler process for the edit loop; then the link is what is left.
