# Ports of C libraries

A port is a C library converted to kpp and kept as a library project of its own, in a repository of its own: the
libraries the game uses are published that way, starting with zlib and minizip (kovarex/kpp-zlib and
kovarex/kpp-minizip; [library-registry.md](../../docs/library-registry.md), decisions 2, 3 and 6). Its `src/` is
the conversion's output, never edited by hand: `convert.py` makes it from upstream's files and the port's recipe, as
`programs/factorio/convert.cmd` converts the game's C libraries, so anyone with kpp can make it again and check that
it is what the recipe gives.

## What a port holds

| Path | What it is |
|---|---|
| `build.kpp` | the library ([build.md](../../docs/build.md), "Publishing a library"): its name; its version, upstream's, and `revision`, the conversions of that version (`zlib 1.3.2#1`; a library without releases takes its commit's date, `2021.5.26`); `license`, upstream's licence and the port's own (`Zlib AND Apache-2.0 WITH LLVM-exception`); `upstream(...)`, the release's name, version, URL and SHA-256; `converter`, the kpp version that made `src/`; `targets(...)`; `root("src")`, `cInclude("include")` and `test("tests")` |
| `README.md` | what the library is, why that version, how `src/` was made (the command, with its targets), its tests, its known gaps and its licences |
| `LICENSE`, `LICENSE-kpp` | upstream's licence text, as upstream ships it; the port's own files' licence, kpp's (Apache-2.0 WITH LLVM-exception) |
| `upstream/upstream.json`, `upstream/DIR/` | upstream's release: its name, version, URL and SHA-256, `directory` (DIR), and `files`, the SHA-256 of each file DIR holds: the files the conversion reads (and upstream's licence and readme), as released |
| `convert/` | the recipe (below) |
| `src/` | the conversion |
| a folder of any other name that `build.kpp` gives a `root()` of its own | kpp code of the port's own, in the library's scope: what the conversion calls instead of C that is not converted (OpenSSL's `instructions/`, for upstream's assembly), through a declaration that `source-edits.txt` adds or upstream has. The passes and the checks build it with `src/`, and never change it |
| `include/` | upstream's C headers, for C code that calls the library (`cInclude`) and for the ports whose recipes read them |
| `tests/` | the library's tests in kpp (`kpp --test` in the port): the port's own, and `tests/converted/`, upstream's tests converted with the library (`convert/tests/`), the conversion's output as `src/` is; and `tests/harness/`, a differential harness: one C driver built with upstream's C and converted with the port, whose two outputs must be the same bytes |
| `.gitattributes` | `* -text`, as kpp's own: every file checked out as committed, whatever `core.autocrlf` says (Git for Windows sets it true), so upstream's files keep their SHA-256s, `--check` compares the bytes the conversion writes, and a release's tree hash is the same from every machine |

## The recipe

The files of `convert/` are those `programs/factorio/c-libraries/NAME/` holds for one of the game's libraries
(kpp's `--overrides` directory). Each is optional; `#` starts a comment. Paths name the files where the conversion finds them: upstream's
below `libraries/NAME/`, and those of a library the recipe uses below `libraries/USED/` (its port's `include/`).

| File | What it says |
|---|---|
| `defines.txt` | the defines the library's C build compiles with, `NAME` or `NAME=VALUE` a line |
| `defines-windows.txt`, `defines-linux.txt`, `defines-freebsd.txt` | one platform's defines besides those (`convert.py` adds them to that platform's conversion and takes their names out of its `undefined.txt`) |
| `undefined.txt` | the names the `#if` lines test that no build of the library defines; the conversion stops at any other undefined name |
| `interface.txt` | the headers that are the library's interface, converted into its scope: a program writes `zlib::deflate`. A header a line, by its name, or by the end of its path where another file of the conversion has its name (OpenSSL's `include/openssl/evp.h`, beside its `include/crypto/evp.h`); a line that names no file, or two, is an error |
| `private-names.txt` | names the library keeps to its own files that the program declares too, renamed with their file's name |
| `includes.txt` | its include directories, below `libraries/NAME/` (`.`, `../zlib`) |
| `inputs.txt` | other libraries' C interfaces it reads, parsed with it and not written, below `libraries/` (`zlib/zlib.h`) |
| `uses.txt` | the libraries whose names it writes qualified (`zlib::`): each one's port gives their names |
| `sources.txt` | the files converted, below `libraries/NAME/`, when not every `.c` and `.h` there |
| `source-edits.txt` | hand edits of upstream's C before the converter reads it: `@ libraries/NAME/FILE: why`, then the old text's lines after `- ` and the new text's after `+ `; an old text the file no longer has is an error |
| `in-place-includes.txt` | `FILE: HEADER` a line: FILE includes HEADER as its own code, which the header's text makes with FILE's macros, as a template's header is included again with other macros (OpenSSL's `cipher_aes.c: cipher_aes_cts.inc`): each line of FILE that includes it becomes its text, and the header is not converted on its own |
| `system-macros-PLATFORM.txt` | the library's system headers as its C build finds them on that platform (`programs/factorio/system-macros.py` writes it, where that platform's headers are): the macros an include of each defines, as clang prints them with the library's flags, for the names the library uses. The converter reads no system header: without this file, the system headers' macros are names no build defines, which `undefined.txt` lists where `#if` lines test them |
| `generated/` | the files upstream's C build makes before it compiles them (a configure step's headers, a script's tables, OpenSSL's `include/openssl/configuration.h` and `opensslv.h`), at their paths below `libraries/NAME/`: `convert.py` puts them beside upstream's files, and `upstream.json` does not list them. A file of upstream's is never one of them (a change to it is `source-edits.txt`'s) |
| `generated-windows/`, `generated-linux/`, `generated-freebsd/` | one platform's generated files besides those, where its build makes them otherwise (a configure step's header of what the platform has); a file is in `generated/` or in these. The conversions are made one text where their `#if` branches differ, so one platform's may differ from another's only in the macros `#if` lines test: a macro whose value the code uses is written out at each use (C's macros are), and one whose value differs by platform goes in `generated/` with `#if` lines of its own |
| `c-headers.txt` | headers that stay C: parsed with the library, not written, and an include of one imports it |
| `includer-headers.txt` | `HEADER PROVIDER` a line: a header whose `#if` lines test a macro of a header its includers include first |
| `expand-macros.txt` | C headers whose function-like macros the converted code uses, written out at their uses; `written-out HEADER`: a header of the port's own (beside this file, `#define`s alone) whose macros are written out wherever the sources use them, before the converter reads them |
| `tests/` | upstream's tests, which `convert.py` converts with the library into the port's `tests/converted/` (below): this folder's files are read after the recipe's files of their names, as their lines added at their ends (its `sources.txt`, the tests' files below `libraries/NAME/`, after the library's; its `source-edits.txt`, `private-names.txt`, `undefined.txt`..., the tests' own), and its `generated/` and `generated-PLATFORM/` hold the files upstream's build makes for its tests. The tests' files are in folders of their own, none of the library's: a folder's `c-imports.kpp` holds its C imports |
| `written-out-macros.txt` | the library's own macros, a name a line, written out at each use before the converter reads the code, as C expands them there: those whose uses the converter cannot read as code, a type where a declaration's stands (OpenSSL's `STACK_OF(X509) *chain;`) or braces that one use opens and another closes (`ASN1_SEQUENCE(X509_ALGOR) = { ... } ASN1_SEQUENCE_END(X509_ALGOR)`); a C file's own definition before a use is the one written out there |

## Making src/

```
python tools/ports/convert.py PORT --target linux --target windows-gnu=LLVM_MINGW/bin/clang
```

`convert.py` checks upstream's files against `upstream.json`, converts them for each platform build.kpp's
`targets()` names (Windows, Linux and FreeBSD; Linux's and FreeBSD's with clang's predefined macros,
`linux-predefines.txt` and `freebsd-predefines.txt`, and the game's defines beside them, as the game's C libraries
are built: `--convert-game-defines`), makes the conversions one text (`if constexpr
(config::platform == ...)` where they differ) and compares it with each platform's own conversion (`check-merge.py`:
with its choices made for the platform, each file must be the platform's own, token by token), then runs the passes:
each literal 0 that is a pointer written `nullptr` (`fix-null.py`) and each name the unused checks report kept with
`[[maybe_unused]]` (`tools/unused/fix.py`), from builds for each target. Last, the result must build for each target,
debug and release, with the unused checks on. It writes `src/` and sets build.kpp's `converter` to this kpp's version;
`--check` writes nothing and fails when `src/` is not, byte for byte, what the recipe gives (`--out DIR` writes the
result elsewhere).

- **The targets** decide what the passes see: a platform's own code is checked only by a build for it, so a
  conversion whose passes left one out can differ from one with it. Without `--target`, each platform of `targets()`
  as this host builds for it: `windows` on Windows, `windows-gnu` elsewhere (llvm-mingw's clang, from MINGW or
  `build/llvm-mingw-linux`, which `tools/sysroot/llvm-mingw.sh` downloads), `linux` and `freebsd` (on another host,
  kpp's sysroots beside it, `tools/sysroot/`). A port's README names the targets its `src/` was made with.
- **A library the recipe uses** comes from its port beside this one (`../kpp-zlib`), or `--use zlib=DIR`: its
  `src/` gives the names written qualified and joins the passes' builds, and its `include/` the headers the recipe
  reads.
- **The kpp version** matters too: a newer converter may write other text. Converting again with a newer kpp, and
  `--check` with the one `converter` names, is how a port moves to it.
- **Upstream's tests**, with `convert/tests/`: after the library's passes, a second conversion of the library's
  sources and the tests' (the recipe with `convert/tests/`'s lines), whose files that the library's conversion does
  not write are `tests/converted/`; its passes and checks build `src/` and them as one program, as `kpp --test` builds
  the port's library and tests. The library's conversion then needs `sources.txt`, which leaves the tests out. `--check`
  compares `tests/converted/` too, and `--out DIR` writes `DIR/src/` and `DIR/tests/converted/`.
- `--work DIR` keeps each platform's conversion, its log and CONVERSION.md, and the passes' outputs (the tests' with
  `tests-` before their names).

## Checking and releasing a port

`kpp --test` in the port runs its tests; `tests/harness/` runs its differential harness (its README or `run.sh`).
`kpp publish --store DIR` writes a release into a store in a directory ([build.md](../../docs/build.md), "Publishing
a library"); kpp.net takes releases once its service runs ([library-registry.md](../../docs/library-registry.md)).

A harness's `run.sh [OUT]` builds a C driver with upstream's C and converted with the port (for the host's platform:
the converter's default is Windows'), runs both and ends with exit code 0 when their outputs are the same bytes. It
reads `KPP`, `CC` (the clang that builds the C) and its own variables, such as minizip's `ZLIB`, from the environment.

### Planted bugs

How much of the conversion a harness checks: `plant.py` plants bugs in `src/`, one at a time, and counts those the
harness catches. A port keeps its outputs in `tests/harness/planted/` and their counts in its README
([library-registry.md](../../docs/library-registry.md): `tests/` holds "the planted bugs").

```
python tools/ports/plant.py PORT COUNT SEED [--only N,...]
```

A bug changes one operator (`<` and `<=`, `==` and `!=`, `&&` and `||`, `+ 1` into `+ 2`, `++` into `--`, ...) on a
line of `src/` whose text is that of a line of upstream's C that the harness runs (`run.sh` run once with `CC`
building with clang's coverage, then `llvm-cov`, which is beside that clang) and that is the only line of its file
with that text. SEED picks COUNT of them: the same SEED, the same bugs, while `src/` and what the harness runs stay
the same. Each bug is planted in a copy of the port and its `run.sh` run: caught when it fails or runs past
`--timeout` (five times the first run's time, at least 60 s), survived when it passes, and counted apart when kpp does not build it. A survivor is either a
case the harness does not reach (a test to add) or a change that cannot change what the library does: a comparison
whose two sides are equal only where both branches agree, a bound never reached. A port's README gives its counts and
says which of its survivors are which.

## Licence

These scripts and files are kpp's, under the Apache License v2.0 with LLVM Exceptions (`LICENSE` at the
repository's top; library-registry.md, decision 6): the predefined macros are clang's output, and no file here holds
game code. A port's own files (its build.kpp, README.md, recipe and tests) are under the same licence, upstream's code
keeps its own, and the port's licence names both.
