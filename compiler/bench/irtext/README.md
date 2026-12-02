# irreplay and irscan

Two measuring tools for the question "what would kpp's debug build gain without IR text?" (plan: the
"Faster debug builds without IR text" doc, 2026-11-29). Neither is part of kpp.

- **irreplay** parses each module as kpp's back end does (LLVM 19's `parseIR`), records the parsed module
  as a tape of integers and strings (what a binary form written by codegen would hold), and builds the
  module again from the tape through LLVM's C++ API in a context that discards value names. It times the
  parse, the verifier, the rebuild and freeing each; `--bitcode` also times reading the module as bitcode.
- **irscan** does only a text reader's work over the same files (tokens, keyword lookups, every name looked
  up, numbers converted, metadata numbers made indexes): the floor under any reader of kpp's text.
- **mdfirst.py** writes a module with all of its metadata ahead of its functions.

## Build

Linux (a distribution's LLVM 19, with its `-dev` packages and libzstd-dev):

    cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++-19 -DLLVM_DIR=/usr/lib/llvm-19/lib/cmake/llvm
    ninja -C build

Windows (the LLVM 19.1.7 that kpp links, as `compiler\llvm.ps1` unpacks it; not tried yet):

    cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang-cl -DKPP_LLVM_DIR=<llvm.ps1's directory>
    ninja -C build

## The modules' text

kpp's in-process back end writes no IR. A build through clang does: on Linux every debug build
(`kpp factorio debug --no-server` leaves `build\debug\factorio.N.ll`), on Windows with `KPP_BACKEND=clang`
set. On PRACOVNA, through `C:\kpp-sandbox\heavy.cmd` only.

## Runs

    irreplay --check --codegen MODULES...      the rebuilt module must print, and compile at -O0, as the parsed one
    irreplay --bitcode --rounds 3 MODULES...   the timings, one thread, the best of 3 rounds each
    irreplay --parse-only --rounds 3 MODULES...  the parse alone (for a profile of LLVM's parser)
    irscan --rounds 3 MODULES...               the text floor
    python3 mdfirst.py IN.ll OUT.ll            then irreplay --parse-only on both

## Results here

kpp master (2026-11-29), the game's Linux debug build, 32 modules, 1,323.6 MB, 289,408 functions, 10.6
million instructions; a 4-core cloud container, LLVM 19.1.1; the best of 3 rounds, one thread:

| | seconds |
|---|---:|
| LLVM's parser | 21.73 |
| the verifier | 4.53 |
| the API's rebuild, names discarded | 3.44 |
| freeing the parsed modules | 5.15 |
| freeing the rebuilt modules | 2.99 |
| reading them as bitcode | 10.89 |
| irscan | 3.77 |

`--check --codegen`: all 32 rebuilt modules print as the parsed ones; 31 of 32 objects are identical, and
module 3's differs in one function's frame layout (LLVM's always-inliner visits a callee's calls in use-list
order, which the parser reverses for a function called before its definition). The logs are beside this file.
