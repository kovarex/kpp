# openssl in kpp: handoff to kpp-helper

This folder is work in progress of the project thread "Convert OpenSSL to kpp" (kovarex's ask, 2026-12-07 23:07 UTC:
"we need openssl converted to kpp and prepared to be one of those libraries on kpp.net"). On 2026-12-08 01:20 UTC
kovarex chose to move all of it to kpp-helper: a Remote Control session there continues it, from this branch. The
folder is not for master: its files go to kovarex/kpp-openssl, and the commit that adds it is dropped before any pull
request of this branch.

## Rules that hold

- Never connect to kpp.net or publish there; kovarex publishes releases with his own key. Never change a repository's
  visibility. Never print, log or commit a password, token or key.
- kpp changes land by pull request on kovarex/kpp, each with its spec snippet (compiler/tests/spec) or converter case
  (compiler/tests/cppinput) first; master is a straight line (rebased or squashed, fast-forward), and landing needs
  kovarex's OK. Docs say what kpp is now; kpp is written in lower case. Keep each file's line endings (parser.cpp and
  Codegen/ are CRLF; a Python edit in text mode rewrote parser.cpp's once).
- kpp-helper has no heavy queue yet (thread "Set up a heavy queue on kpp-helper"): run one heavy job at a time (check
  that no other build or test run is going, `pgrep -a 'ninja|make|kpp'`), and use the queue once it exists. Work in a
  folder of your own (say ~/threads/openssl), under ~15 GB. Check `uname -n` says kpp-helper first: kovarex's other
  machine is also named omarchy and is not to be used.
- Report to the thread at milestones (a result, a blocker, a question for kovarex), not every step.

## Decisions

- Upstream: OpenSSL 3.5.10 (LTS), https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz,
  SHA-256 809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03. Port version `3.5.10#1`, licence
  `Apache-2.0 AND Apache-2.0 WITH LLVM-exception`, layout as kpp-zlib and kpp-minizip (kpp's tools/ports/README.md:
  upstream/upstream.json, convert/, src/, include/, tests/, LICENSE, LICENSE-kpp; recipes in the port repository).
- The C build it mirrors: `linux-x86_64 no-asm no-shared no-dso no-module --openssldir=/etc/ssl` (no-asm for the first
  port: the README says so), with PEDANTIC (no GNU inline asm, no unaligned-access shortcuts: kpp has no under-aligned
  typedefs) and __STDC_NO_ATOMICS__ (refcount.h and tsan_assist.h take the GCC `__atomic_*` branch; its GET_REF is a
  relaxed load where the C11 branch's is acquire: say so). The C reference build for C = kpp checks adds
  `-DPEDANTIC -D__STDC_NO_ATOMICS__` and the same source edits.
- Platforms (kovarex): openssl will likely be used on Linux and FreeBSD, not Windows. The port builds on every target;
  its README says it is meant for Linux and FreeBSD. build.kpp cannot yet use a library on some platforms only:
  planned kpp pull request, a per-platform `use(NAME, Platform)` whose build.lock is the same on every platform; tell
  kovarex when it is up.
- Tests (kovarex): OpenSSL's own tests become native kpp tests, no Perl framework: each ADD_TEST / ADD_ALL_TESTS
  function of test/*.c a kpp `test` (an ALL_TESTS one a loop over its cases), the data files they read written into the
  tests, testutil's helpers converted with them. 210 of the 350 test recipes are plain C test programs; the 95 that
  drive the `openssl` command come later. C's `make test` baseline in the cloud: 349 files, 4,053 tests, 1 failure
  (04-test_bio_dgram.t, the container's network).
- Done means: the port builds and its tests pass on Linux (then FreeBSD, then Windows' build), a harness shows C = kpp,
  plant.py's planted-bug counts are in the README, and kovarex/kpp-openssl is filled on a branch. Its master does not
  exist yet: creating it is kovarex's call. Nothing is published.

## Where things are

- kovarex/kpp, this branch (claude/project-thread-neewoe, on master 9777a152): commits 8fb586fe and c41a263b are all
  the converter changes so far, uncommitted to master and without their cppinput cases yet:
  1. Angled C includes (`#include <x.h>`) resolve from the include roots only, never the includer's directory
     (SourceConfiguration.inl resolve's cRoots, HeaderMacros.inl, Preprocessor.inl's `angled`, ConvertToKpp.inl).
  2. written-out-macros.txt, a recipe file: the macros named there are written out at each use before the parse
     (SourceEdits.inl writeOutCListedMacros, called first in Driver/Compile.cpp's C sources block; cMacroTableOf reads
     the branches defines.txt and undefined.txt decide). Its errors are listed in its comment. tools/ports/README.md
     needs its row in the recipe table.
  3. programs/factorio/system-macros.py skips the in-place-includes.txt headers when it preprocesses headers alone.
  4. CMacros.inl: `_Noreturn` in a macro's words is noreturn (e_os2.h's ossl_noreturn).
  5. FileConverterC.inl cWestConst: no `const` moved past a name that a type keyword or struct follows
     (`OSSL_DEPRECATEDIN_3_0 const struct rsa_st *EVP_PKEY_get0_RSA(...)`), and parser.cpp's skipMacroSpecifier takes
     a struct, union, enum, class or builtin type after the qualifier as the type.
  6. parser.cpp: in the C the converter reads, `WORK_STATE (*post_work)(SSL_CONNECTION *s, WORK_STATE wst);` is a
     local pointer to a function, not a macro statement.
  7. FileConverterTokens.inl: an object macro written out at its use without the \x04/\x05 argument marks
     (withoutProtection; NULL as a system header's `((void*)0)` inside DSA_COMMON_SETTABLE_CTX_PARAMS).
  8. Functions declared through their type's alias (`static OSSL_FUNC_cipher_get_params_fn aes_128_cbc_get_params;`):
     in a macro's expansion at file scope the declaration goes when the expansion, the file or (without static)
     another file defines the function (FileConverterC.inl cFunctionsDeclaredByTypeIn, called in FileConverter.hpp's
     local macro path); definedFunctions holds the C files' functions too, and functionDeclaredByType takes a type it
     cannot see in C (provider_core.c's `OSSL_FUNC_BIO_new_file_fn ossl_core_bio_new_file;`). This was 1,361 errors.
  9. defines.txt's string defines (OPENSSLDIR="/etc/ssl") written out at their uses (cStringDefines).
  10. cStaticRenamesIn: the file's renamed statics and aliases (cStaticRenames, fileAliasRenames) renamed inside the
      expansions written out (local macros, declaration uses, object macros): decode_der2key.c's free_key_fn.
  11. Driver structs: the core's `typedef struct TAG NAME;` of a struct each driver defines (recordmethod.h's
      `typedef struct ossl_record_layer_st OSSL_RECORD_LAYER;`) is renamed as the tag in the drivers' files
      (ConvertToKpp.inl cDriverTagAliases). Built, not yet run on OpenSSL.
- This folder: cfg/ (the recipe as kpp --convert reads it: defines.txt, undefined.txt, source-edits.txt with a why per
  edit, in-place-includes.txt, includer-headers.txt, written-out-macros.txt, interface.txt, includes.txt,
  sources.txt, system-macros-linux.txt, import-differences-linux.txt), scripts/ (paths in them are the cloud's
  /home/user/work: adjust), mini/ (a small C library that reproduces converter bugs: base/ and cfg/, run with
  scripts/mini.sh), ptest/ (the kpp front-end bug below), libdeps.upstream and libdeps.generated (the files of base/),
  check2-groups.txt and check2.txt.gz (the last kpp check of the conversion, grouped and whole).

## Setting it up on kpp-helper

1. kpp: clone kovarex/kpp, check out this branch, build it as docs/build.md says for Linux (CMake, Ninja, clang 19
   and LLVM 19's libraries; the cloud used Ubuntu's clang-19, lld-19 and llvm-19-dev). The binary is
   compiler/build/kpp.
2. OpenSSL's C build: download the tarball, check its SHA-256, then in a build folder beside the source
   `CC=clang ../openssl-3.5.10/Configure linux-x86_64 no-asm no-shared no-dso no-module --prefix=$PWD/../install
   --openssldir=/etc/ssl`, `make -j32 > build.log` (the compile lines are in the log), `make test` for the baseline.
3. base/libraries/openssl/: the source tree's files of libdeps.upstream at their paths, and the build folder's files of
   libdeps.generated (configuration.h, opensslv.h, buildinf.h, the generated der and params files) at theirs.
   scripts/objflags.py (make log + Makefile -> each object's flags as JSON) and scripts/deps.py (the objects' .d files
   -> the two lists) remake the lists.
4. The conversion: scripts/conv-linux.sh OUT (its kpp --convert command line is the whole recipe's; 0 errors, 1,666
   files, about 3 minutes on 4 cloud threads), then `kpp --convert-merge OUT OUT final`, then from a folder that has no
   build.kpp: `kpp --target linux --ext .kpp --errors 0 --check --library-root openssl final/libraries/openssl`.
   tools/ports/convert.py is the real pipeline (nullptr and unused passes, debug and release checks per target): it
   cannot take the generated files yet (step "convert.py" below).

## What kpp's check says now (check2, 4,558 error lines; 6,549 at the first check)

- 621 `ossl_record_layer_st is only declared`: the drivers' code names the core's OSSL_RECORD_LAYER. Change 11 renames
  it; then the method tables (tls_common.c's `const OSSL_RECORD_METHOD ossl_tls_record_method = { tls_new_record_layer,
  tls_free, ... }`, dtls_meth.c's, quic_tls.c's) give functions of the driver's struct to the core's function pointers:
  the converter should cast such a function to the member's type there (FileConverterC.inl cBracedInitializer ->
  cConvert -> cDriverValueCast, which handles object pointers only; the cast's text is inserted, so it keeps the
  core's spelling).
- 282 `unexpected keyword in expression` and most of 377 `is not declared`: a function-like macro's body is cut at an
  apostrophe inside a comment. include/internal/list.h's DEFINE_LIST_OF_IMPL has `/* let's be optimistic about
  size_t overflow here: it can not happen. */` in ossl_list_NAME_join, and the expansion ends at `return;;`, the
  function never closed, so the rest of each quic_*.c file is read inside its body. mini/ reproduces it (include/l.h,
  t7.c). Find where the header macro's body is read or expanded (HeaderMacros.inl's comment stripping, the local
  macro path's expandMacroOnce/rescanMacros) and fix it with a cppinput case.
- 532 `the literal 0 is no pointer` and about 60 unused parameters: convert.py's passes fix these (fix-null.py,
  tools/unused/fix.py); run convert.py once it takes the generated files.
- About 70 `the call of sk_BIGNUM_num ... is ambiguous between ... rsa_backend.kpp and ... rsa_gen.kpp`: a kpp front-end
  bug, not the converter. Two files' `private` functions of one signature with a pointer-to-class parameter are both
  candidates in either file (likely argument-dependent lookup not skipping other files' private functions). ptest/ is
  the smallest case (`cd ptest && kpp --check lib`: "ambiguous between int32(const S*) (lib/a.kpp:2) and int32(const
  S*) (lib/b.kpp:1)"; with an int parameter, no error). A spec snippet first, then the fix in the resolver
  (Resolver/Lookup.cpp, OverloadResolution.cpp), its own pull request.
- 13 `reduce_once` ambiguous: ml_kem.c's static reduce_once and ml_dsa_local.h's static inline one (a header's).
- 39 `a type where a value is expected: T x(...) in a body is a variable`, 22 nested case labels, 18 `ht_internal_st
  has no member`, 12 `__anonN_N has no member`, 7 `OPENSSL_dir_context_st is only declared`, 12 `(T)(x)` followed
  by a postfix (a known converter gap), the parse errors (`expected ... after declaration` 77, `expected` 38): not yet
  looked at; regroup after the two fixes above.
- Recipe changes made after check2's conversion (in cfg/ already): asn1_item_list.h in place in asn1_item_list.c
  (its ASN1_ITEM_ref uses, 147 errors).

## The rest of the plan

1. Make the converted library check with 0 errors on Linux (above), then build it and run a first test.
2. Land the converter changes as pull requests on kovarex/kpp, each with a cppinput case; regression checks: the
   cppinput suite, kpp-zlib's and kpp-minizip's `tools/ports/convert.py PORT --check` byte for byte, and the converter
   regression notes in project memory (converter-regression). The kpp front-end fix as its own pull request.
3. convert.py: take a port's generated files (a convert/generated/ or generated-PLATFORM/ folder of the files the C
   build makes), then run the full pipeline: Linux, FreeBSD (`--target freebsd` from Linux), Windows' conversion last.
4. The tests as native kpp tests, the harness (C build = kpp build on the same inputs), plant.py's planted bugs.
5. Fill kovarex/kpp-openssl on its branch claude/project-thread-neewoe: build.kpp, README (no-asm, PEDANTIC,
   __STDC_NO_ATOMICS__, Linux and FreeBSD use, OPENSSLDIR, every source edit and why, known gaps: strtoul's C23
   behaviour, cms.h's PEM declarations), the licences, upstream/upstream.json, convert/ (this cfg/), src/, include/,
   tests/. Moves this folder's files there and drops it from this branch.
6. The kpp pull request for per-platform `use(NAME, Platform)`; tell kovarex.
