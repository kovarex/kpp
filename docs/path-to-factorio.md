# From here to Factorio built by kpp

Written 2026-10-24, answering "what is needed to compile the game with our compiler". The counts
are from the Factorio corpus (`src`, `tests`, `libraries/CommonUtil`, `libraries/Agui`, 1.33 M
lines) with plain `grep` over use sites, so they say how much code touches each thing, not how
hard each site is.

## Handoff: converter, stdlib and game tests (2026-10-30, evening)

The source is C:\Factorio's current HEAD, whatever kovarex last pulled (decided 2026-10-30; CLAUDE.md
"Rules"): 4c178a5b915 since 12:30, df1c9d1cd3c from 12:12, d0495ebfd8a before. The committed
conversion in kovarex/factorio-in-kpp is still of the old source, and stays so until the new one's
headline is 0 and the game links: the other threads run that one.

- **New source, headline 3,640** (`programs\factorio\convert.cmd C:\fik-convert\kpp`; it was 4,203 with
  master of the morning). About 3,450 of it is NamedBool's `using Enum::True;`
  (classes/using_declaration_of_member_enumerator, pending, to be assigned). With NamedBool
  overridden locally to its old `static constexpr Enum True = Enum::True;` 199 remain (before the
  equivalent/eraseIf additions): templates/member_of_base_of_parameter_base (~78,
  LuaControlBehaviorTemplate), templates/is_invocable_member_function_pointer (22),
  templates/class_template_static_function_to_reference (5), all pending; the rest is the
  converter's and the library's (DebugAdapter, a few single errors) and not yet looked at one by one.
  Do not commit such an override: the gap is the compiler's.
- **The old source as the gate** for a change meanwhile: "A new Factorio source, and checking against
  an older one" below. The snapshot of d0495ebfd8a, its BuildVersion.hpp and the junctions were in a
  scratch directory of this thread; make them again from the recipe.
- **Landed today**: the stdlib's C declarations with their headers' types (Win32 in
  stdlib/core/Win32.kpp, namespace win32), the deferred SharedFuture race (PlanetGeneration),
  filesystem::equivalent, eraseIf (std::erase_if), and the converter's BITFIELD trailing comma,
  memory-order arguments, `Container::iterator::reference` and comments in macro expansions. Each
  was checked on the old source: headline 0, 7 smoke tests, 9,005 of 9,005 tests in 556 suites; the
  C declarations also with all 45 menu maps the C++ checksums.
- **Next, in order**: the remaining converter and library errors of the new source (one by one from
  kpp\full-errors.txt, with NamedBool overridden locally to see past it); once kovarex's C++ Debug
  exe of the new source exists, `tests.cmd --baseline` and `menu-checksums.py --baseline` against it;
  then, at headline 0, the unit tests and the menu maps of the new source and the factorio-in-kpp
  push. Queue: `::Set` under a clashing using-directive (TestMigrations:1999) works in a minimal
  reproduction; confirm it in the new source's tests build.
- **C:\kpp-sandbox\fik-convert** (moved from C:\fik-convert) is on branch reconvert-2026-10-30
  (from origin/master d9080751); the conversions of the current source are written there, uncommitted. C:\factorio-in-kpp
  (the main clone) is untouched: ~2,385 stale modified files, behind origin.

## Where factorio-in-kpp is going (kovarex, 2026-11-01)

> "factorio-in-kpp will mainly become a branch in official wube/factorio repository, and
> eventually (hopefully) become the main master branch of Factorio repository"

That is why factorio-in-kpp is laid out as Factorio's repository (src\, tests\, libraries\ at the
root). What it implies:

1. **Until the switch, the branch tracks Factorio's master.** The conversion can be run again
   against any Factorio commit: convert.cmd for the kpp, resources.cmd for the rest, and every
   factorio-in-kpp commit names the Factorio commit it came from. The branch follows master by
   converting each new commit and committing the result.
2. **At the switch, development moves to the kpp sources.** The C++ stops being the source, and the
   converter becomes a migration tool that runs once more, at the switch. What stays C or C++
   then is libraries\ that are not converted yet, built by build.kpp as their own C++ build builds
   them.
3. **Before that, every parity gate holds, as today's do:**
   - headline 0 and tests errors 0;
   - the unit tests pass 9,501 of 9,501 with no CRC mismatch against C++, in debug and release;
   - the menu maps match C++;
   - every platform Wube ships builds and runs;
   - build and edit times are no worse than the C++ build's;
   - debugging works in Visual Studio as it does for C++.

   Still missing for that:
   - the Linux and macOS targets (B is on them: `--target linux` runs hello world under WSL);
   - the console platforms;
   - the C libraries converted to kpp, or kept as C deliberately ("Converting the C libraries"
     below);
   - the measurements of build and edit times on the whole game against the C++ build.

### Each thread's copy of the checkout (2026-11-03)

C:\factorio-in-kpp is what every thread reads (D's paired builds, the measurements), so a gate or
a timing run never writes it. convert.cmd, tests.cmd, harness.cmd, resources.cmd and run.cmd take
the checkout from their argument, else FACTORIO_IN_KPP, and stop without one; C:\factorio-in-kpp is
named only for a factorio-in-kpp push. `programs\factorio\setup-checkout.cmd DIR` makes a thread's
copy once: a git worktree of C:\factorio-in-kpp (its objects shared), checked out without data\ and
shaders\ (4.3 GB). The game built there reads C:\factorio-in-kpp's data through its config
(config\config.ini's `read-data=C:/factorio-in-kpp/data`, which setup-checkout.cmd writes and
build.kpp and run.cmd keep), and so `read-data/../tests` and `../shaders` are C:\factorio-in-kpp's
too; harness.cmd takes its data\ inputs from there. The game's resources need no data\: convert.cmd
copies the icons factorio.rc names (data\core\graphics\factorio.ico and factorio-icon.png) into
libraries\kpp-native beside it, and its check tests\native-rc.ps1 compiles the .rc from those files
alone. Measured on thread C's copy: 0.18 GB checked
out; a game build adds build\ (about 3.2 GB per configuration) and bin\ (0.6 GB), so debug and
release together are about 8 GB. resources.cmd refuses a copy (a sparse checkout): it updates
C:\factorio-in-kpp's, which the copies share.

Until 2026-11-03 a copy's data\ and shaders\ were junctions to C:\factorio-in-kpp's. git 2.37 and
later take a sparse checkout's files that exist on disk outside its patterns, through a junction
too, for its own: they lose their skip-worktree bits, and the next checkout deletes them. A
`git checkout --detach` in B's copy deleted C:\factorio-in-kpp's data\ (17,589 files) and shaders\
(139). `setup-checkout.cmd --unlink DIR` makes such a copy safe: it removes the junctions (rmdir,
the links alone), writes the config and reapplies the sparse patterns. Every copy also has
`sparse.expectFilesOutsideOfPatterns=true` in its own worktree config, so a file outside its
patterns that is on disk keeps its skip-worktree bit (H's second guard). `git worktree remove` of a
copy that still has the junctions deletes through them too: such a copy goes with `rd /s /q` (which
removes a junction as a link) and `git -C C:\factorio-in-kpp worktree prune`, or after --unlink. run_tests'
programs\factorio\tests\checkout.ps1 runs a new copy and an unlinked old one through checkouts, a
switch, a reset --hard and a reapply, then removes them and an old one with its junctions with
`git worktree remove --force`, on a throwaway main checkout, which must stay whole.

## Where kpp is

- **Front end.** Parses 99.54% of Factorio's files and types 77% of the expressions and 78% of
  the member accesses in 0.32 s on 32 threads. What it cannot type is the standard library
  (54 k `std::` references), macro-generated code and a tail of resolver gaps (templated
  aliases, dependent members through templated bases).
- **Code generation.** The kpp v0 subset runs end to end: classes with constructors, destructors,
  copies and operators, single inheritance with virtual functions, templates with full
  specialisation and parameter packs, lambdas, `if constexpr`, the own library (`String`,
  `Vector`, `HashMap`, `Optional`, `format`), C headers imported straight from `windows.h` and
  the UCRT. 15 end-to-end tests; the lexer written in kpp runs as fast as its C++ version.
- **Backend.** One IR module per group of files, clang in parallel, unchanged modules cached: a
  program with Factorio's number of function bodies builds in 1.7 s (debug), 1.25 s after a
  one-line change, 3.8 s of LLVM for release.
- **Language decisions made.** No preprocessor; `assert` statements, caller locations,
  `conditional` functions, typed `config` constants, `_` locals, attributes, real enums with
  `nameof` are in; `for constexpr`, reflection, typed unions and compiler tests are specified in
  design.md section 8 and wait for review.

## What the game needs that kpp does not have

| area | in Factorio | what it takes | size |
|---|---|---|---|
| **Standard library parity** | `std::string` 13,877 sites, `vector` 6,243, `unique_ptr` 4,068, algorithms (`sort`, `find`, `min`...) 4,619, `optional` 1,675, `function` 1,576, `map` 925, `pair` 873, `set` 745, `array` 500, `chrono`/`filesystem` 445, `deque` 131, `shared_ptr` 103, `unordered_map` 48, `variant` 32, streams 29; threads and locks 629, `atomic` 153 | `String`, `Vector`, `HashMap`, `Optional` exist. Missing: `UniquePtr`, `SharedPtr`, `Function`, an ordered `Map`/`Set`, `Pair`/`Tuple`, `Array`, `Deque`, `Span`, the algorithms, `Thread`/`Mutex`/`Atomic` over Win32, clocks, files and paths, `ssprintf`-style formatting | XL: the long pole, and every one of those 35 k sites goes through the converter |
| **Exceptions** | 3,198 `throw`, 746 `try`, 542 `catch`; used for loading, scripting and network errors | A decision first: implement them (LLVM landing pads with the Windows personality; unwinding through Lua's C frames needs care) or have the converter turn them into error values, which rewrites control flow. Implementing is the faithful route | L |
| **RTTI** | 647 `dynamic_cast`, 93 `typeid` | Type descriptors behind the vtable, `dynamic_cast` through them (single inheritance only, which is the common case) | M |
| **SIMD intrinsics** | 1,122 `_mm_*` calls (bitmaps, atlas, DXT compression) | Intrinsics as compiler builtins lowered to LLVM vector operations; imported `immintrin.h` declares nothing usable | M |
| **Statics and global objects** | about 5,000 `static` declarations; codegen rejects globals with constructors and arrays of objects | Static locals with one-time initialisation, global constructors in a defined order (per file, files in dependency order), arrays of objects | M |
| **`constexpr`** | 4,517 uses, mostly constants, some functions | The constexpr interpreter from the design: steps 1 to 3 are done (typed values with C++'s arithmetic, floats, function bodies with loops and assignments, folds over packs, objects, constructors, constant arrays and strings, class operators, virtual calls, references; 2026-10-29); step 4's interpreter half (brace lists, InitializerList, range-for, addresses, member pointers, bit fields at their width; the value contract in consteval.hpp) is done, the code generator's lowering of constant data is its thread's | M |
| **Smaller gaps** | multiple inheritance beyond the first polymorphic base, init-captures, member pointers, bit fields, `goto` (15), stream operators (136), partial specialisations (about 6) | Each small; the converter's error list tells which to do first | S each |
| **Macro replacements, the big four** | the X-macro lists, `ADD_VALUE` reflection, `InputAction`-style unions, UnitTest++ | design.md section 8: `for constexpr`, `members(T)`, `union enum`, `test` blocks (after review) | L in total |
| **Resolver tail** | 22% of expressions untyped today | Most of it is `std::`; the rest is templated `using` aliases, dependent lookups and ADL, fixed as the converter exposes them. And the checker checks every member function of a class template instance whether the program uses it or not (GamePair::str, which its instances cannot compile): C++ instantiates a member only where it is used, and the eager checks put failures no program would see into the `--why` statistics (a static_assert in such a member already counts only when the function is emitted) | M, continuous |
| **C libraries** | Lua (1,665 includes), SDL3 (69), curl, zlib, png, jpeg, opus, vorbis, zstd, openssl, minizip, stb_image, fontstash, nvapi, Logitech, CL | `extern "C" import` works. Lua is imported as C now and converted later (kovarex, 2026-10-28); the converter expands the function-like macros of lua.h, lauxlib.h and luaconf.h at their 642 uses (programs/factorio/overrides/expand-macros.txt). Lua's internals, which 12 of the game's files reach into (index2addr, TValue, Table, lobject.h's macros), are imported too, through a C bridge ("Lua's internals through a C bridge" below) | S |
| **C++ libraries** | tracy (62), steam (62), glm (19), re2 (13), imgui (9), cxxopts, open-vcdiff, StackWalker; metal-cpp (193) is macOS only | Steam has a flat C API; tracy a C API; re2 and imgui need thin C wrappers; glm is a port (small); the rest are replaceable | M |
| **DirectX 11** | 17 includes, COM interfaces | COM is C-callable through vtables; the importer must take the `lpVtbl` form of the headers, or a thin C wrapper does it | M |
| **Debug info** | | `!dbg` metadata for CodeView so the game can be debugged in Visual Studio; not needed to run, needed to develop | M |
| **The converter** | 1.33 M lines, 8,056 files | Removes includes and forward declarations, inserts `this->`, `explicit`, `fallthrough`, rewrites enums, macros (per the survey) and `std::` to the library, reports global-scope name clashes; semi-automatic, with the compiler's errors as the worklist | L for the tool, XL for the iteration over the corpus |

Not needed for a Windows build: Metal, the Switch and Linux paths, PCH and unity-build
machinery, FASTBuild.

## The converter, first run (2026-10-24)

`kpp --convert OUT <dirs>` rewrites the parsed and resolved C++ into kpp: preprocessor lines
evaluated for Windows/MSVC/debug (`#include` of C headers becomes `extern "C" import`, the rest
goes), constant macros become `const auto`, other macros stay as `// TODO(kpp)` comments,
forward declarations go, converting constructors get `implicit`, members get `this->`, a case
that falls through gets `fallthrough;`, `typename`/`template` disambiguators go, and `std::`
names map to the library's spelling (`std::string` to `String`, `std::vector` to `Vector`, 150
names). A header and its source of the same stem merge into one `.kpp` file; `CONVERSION.md` in
the output lists what was done and what is left per file.

On `libraries/CommonUtil` (29 files, 4,140 lines): 21 kpp files, 1,008 `std::` names renamed,
109 forward declarations removed, 26 macros turned into constants, 4 kept as comments. kpp
parses the result 100% clean and types 88% of its expressions with the current library; the
unresolved rest is the library worklist, in order: `Pair` (350 uses), `StringView` (38),
`forward`/`move`, `min`/`max`, the type traits (`isArray`, `isSame`, `RemoveConst`...),
`WString`, `npos`, `RuntimeError`, `Set`, `Deque`, `Chrono`, and `String` methods (`begin`,
`end`, `push_back`, `erase`, `resize`, `find_first_not_of`, `replace`), then `va_list` and the
`trio_*` printf functions behind `ssprintf`.

Later the same day, with that library worklist done, exceptions implemented and hand-written
overrides possible (`programs/factorio/convert.cmd`, `--overrides`): 100% of files parse, 96% of
type names and 88.6% of expressions resolve, and code generation stops at 53 places (from 82
before the library work). By kind: 13 member accesses the library lacks (`rbegin().base()`,
`wstring_convert`/`codecvt`, `chrono` durations), 8 reference bindings and constructor calls
with no matching library constructor (`String` from a `char`, `Vector` from a brace list,
`StringView` into a `String&`), 7 locals of unknown type (the anonymous unions `Math.kpp` uses
for float bit casts, `thread_local`, `auto begin = ...data()`), 6 unresolved calls (`va_start`,
`va_copy`, the `EXTRACT_WORDS` macro, `trio_snprintf`), 3 `String` to integer conversions in
`strtoint`, 3 unknown function types in a dropped `#if` region of `Demangle`, and single cases
of `Optional` in boolean context, `nullopt`, `NAN`, globals with constructors. Nothing in the
list is a design question; the chrono/codecvt/varargs files are the first candidates for
hand-written overrides, the rest is library and compiler work.

## CommonUtil compiles, links and runs (2026-10-25)

`programs/factorio/convert.cmd` now converts `libraries/CommonUtil`, compiles the result with
zero code generation complaints, links it (without `SystemClipboard`, which needs SDL) with
`programs/factorio/tests/smoke.kpp`, runs it and compares the output with `smoke.expected`:
trimming, splitting, `ssprintf`, number parsing with its `InputException`, UTF-8/UTF-16
conversion, the fast float approximations and fdlibm's `pow`, `LowercaseString`, `CpuTimer`.

What it took, in the order it was found:

- **Hand-written overrides at definition granularity.** `--overrides DIR` used to replace whole
  files; now a file under `overrides/` is parsed, and every function, class or global it defines
  replaces the converted definition of the same qualified name (functions by arity; a name
  defined once replaces all its overloads, since the original's parameter list may hide behind
  a macro such as `FORMAT_STRING(...)`; a definition the parser did not recognise is removed by
  text). The rest of the override file is appended. Four files have overrides, 24 definitions:
  `CpuTimer` on the library's `Clock`, `widen`/`narrow` on `MultiByteToWideChar`, the trim
  functions without reverse iterators, `ssprintf`/`vssprintf` on `vsnprintf` and a static
  buffer, the four Math functions that used anonymous unions (now `bitCast<T>()`), fdlibm's
  word-access macros as small functions, and the unicode search map as a sorted static array.
- **Compiler features:** exceptions (section 9); free `operator+(const char*, const String&)`
  and friends found from either operand; conversion operators (`explicit operator bool`
  in conditions); `->` through `operator->`; converting constructors for `const T&` and by-value
  class parameters (`f("text")` with `f(const String&)`); globals with constructors or
  non-constant initializers (built at startup through `llvm.global_ctors`, in definition order
  within a file; destructors at exit do not run yet); arrays from nested brace lists and unsized arrays sized by their initializer;
  `va_start`/`va_end`/`va_copy` and functions defined with `...`; array parameters as pointers;
  MSVC integer suffixes (`1i64`); `(DWORD)-11` folded as a constant; integer literals typed by
  value as in C++ (`0xffffffff` is unsigned; before, `ui & 0xffffffff` kept all 64 bits);
  template parameter types recognised in casts (`(T)x`); out-of-line qualified definitions
  (`void StringUtil::f() {}`) attached to their namespace; a template declared in one block and
  defined in another; `T = const int` keeps its const when deduced through `T*`; function
  template specialisations get distinct names (resolution of calls to them is still naive);
  pointer arguments are no longer silently converted to integers; the linker drops unused
  functions (`-ffunction-sections`, `/OPT:REF`) and links the usual Windows libraries, `--lib`
  adds more.
- **Parser bug worth remembering:** `index < 0 || index >= this->length` was parsed as the
  template-id `index<0 || index>` followed by `= this->length`, because `>=` was split into
  `>` `=` as a template close. C++ splits only `>>`. Every such condition in the library and in
  converted code compiled to an assignment; the smoke test found it through `String::erase`.
- **Library:** `data()` on String, StringView, WString, Vector, Span (the fields are `chars` and
  `items` now); `back()`/`front()` by reference; `erase` by pointer range; `find_first_of` with
  a start position and a StringView set; `Vector(int count)`; `Optional` with `nullopt`,
  `value()`, `*`, `->`, `operator bool`; `InitializerList<T>` (call sites with brace lists are
  not generated yet); `Time.kpp` (Duration, TimePoint, Clock on QueryPerformanceCounter);
  `bitCast`; `lowerBound` with a comparator; `Limits<float/double>::quiet_NaN()`; `NAN`; `abs`
  for floats. Converted `std::sqrt` and the other C library functions become `::sqrt`, so a
  namespace's own `sqrt` wrapper does not call itself.
- **Converter:** `<cstdint>`-style headers map to their C names, `stdio.h` joins the common
  imports, `conio.h` and more Windows headers import, `trio_*` becomes the C runtime's printf
  family, explicit instantiation declarations go, `std::` names in `#else` branches the parser
  never tokenized are renamed by text.

Still open from that round: calls to function template specialisations, brace lists passed to
`InitializerList` parameters, `thread_local`, destructors of globals at exit, wide string
literals (`L"..."`), and SDL as a linked library for the few CommonUtil functions that use it.

## Towards Agui (2026-10-25, later)

`libraries/Agui` (235 files, 132 kpp files after conversion) parses 100% clean and types 92.6%
of its expressions; code generation started at 1,208 complaints and stands at 249 after one
pass over the biggest categories (`compiler\build\tests\agui` is the scratch directory; the
scouting command is the check step of convert.cmd pointed at the Agui output):

- **Non-type template parameters** (`template<typename T, int N> struct Array`, `bool` defaults
  as in CommonUtil's `UniquePointer`): a value argument is a type of a new kind (`Value`, the
  constant and its type), so template argument lists, instantiation keys and substitution did
  not change shape; `N` in the body is a constant of the instantiation; defaults for
  parameters not written; `Array<char, bufferSize>` with a constant as the argument (the parser
  reads a bare name as a type, the resolver evaluates it). Test: `valueparams.kpp`.
- **Alias templates** (`template<class T> using Ptr = UniquePointer<T>`), member typedefs
  through instantiations (`Vector<int>::iterator`, also through an alias of the class),
  out-of-line member definitions seeing their class scope for parameter types, reference
  members (initialised with the address, never destroyed), friend declarations dropped by the
  converter.
- **Pointers to data members**: `&Style::field` is the field's offset (an `i64`), `.*`/`->*`
  address it, `T C::*member` parameters deduce both the member and the class type: Agui's
  Style properties (`getProperty(&Style::defaultGraphicalSet)`, 290 sites) compile.
  Test: `memberptr.kpp`. Pointers to member functions are not supported.
- **Library**: `UniquePtr<T>` with `makeUnique` (what `std::unique_ptr` converts to; CommonUtil's
  `UniquePointer` with a deleter exists beside it), `Queue<T>`, `Optional::emplace`, `at()`,
  `insert` at a position (also of a range), `replace`, `advance`, `makeOptional`, iterator
  typedefs; `!object` through the class's bool conversion, class-typed `?:`, `(void)x`,
  delegating constructors.

The second pass (2026-10-25, later) took Agui from 249 to 103 complaints:

- **`Function<R(Args...)>`** (stdlib/core/Function.kpp): the compiler reads the signature and
  makes `Function<void(int)>` mean `FunctionImpl<void, int>`, a library class with the callable
  on the heap behind `invoke`/`destroy`/`clone` function pointers to member template
  specialisations; lambdas with captures, function pointers and functors; copied, moved,
  reset, tested for emptiness. Test: `function.kpp`.
- **Value categories.** Overload resolution now knows an lvalue from an rvalue: an lvalue
  argument presents itself as `T&`, binds to no `T&&`, and a forwarding reference `T&&` given
  an lvalue deduces `T = U&` (reference collapsing), so `emplace_back(name)` copies and
  `emplace_back(move(name))` moves, as in C++. Code generation copies lvalues through the copy
  constructor only (it used to take the last same-class constructor, the move constructor, and
  emptied the source), moves from `move(x)` and temporaries, and gives classes without copy or
  move constructors memberwise moves. Deleted functions are diagnosed when chosen. Library:
  `Vector`, `String`, `WString` have move constructors and move assignment, `push_back(T&&)`.
  Test: `moves.kpp`.
- Range-for over iterator objects (`rbegin()`, `ReverseIterator<T>`), init-captures
  (`[x = move(x)]`), pack expansions as the only constructor argument (`T(forward<Args>(args)...)`
  for copies, moves and aggregates), default arguments carried by the converter from a dropped
  header declaration to the definition, diagnostics naming the instantiation and who requested it.

The third pass (2026-10-25, later) took Agui from 103 to 6 complaints, with several fixes that
matter beyond Agui:

- **Overload resolution** now rejects a template whose deduction left a parameter dependent
  (`operator<<(UniquePtr<T>&)` given a `Label&` used to rank as "unknown" and win), checks
  viability even for a single candidate (`owner == raw` went through the explicit
  `UniquePtr(T*)` and deleted the object twice), deduces `T&` from a const lvalue as `const T`
  (so `forward<Args>` works for `const Event&` elements), treats a converting constructor from
  another instantiation of the same template as a conversion, and takes the callable's
  parameters into account when a `Function<R(Args...)>` is built from a lambda
  (`onSliderMove(Function<void()>)` next to `onSliderMove(Function<void(double)>)`).
- **Code generation**: calls through function pointers use the kpp calling convention
  (classes and references by pointer, sret); casts to references are lvalues (a `forward`
  returning a scalar reference used to return the address of a dead temporary); `?:` with two
  objects yields one of them; brace lists as arguments (`push_back({a, b, c})`,
  `max({a, b, c})` through `InitializerList<T>`), as ranges, and as member initializers;
  arrays of objects with constructors; assignment through converting constructors
  (`invertColors = InvertColors::True`, `view = string`); enumerators bound to references;
  `constexpr static` members as constants; `using Base::f` members; nested enums of a base
  through a derived class; local type aliases as variable types; out-of-line constructors of
  class templates (`template<typename Policy> ScrollBar<Policy>::ScrollBar(...)`).
- **Class template argument deduction** from a constructor (`ScopedSetter guard(x, true)`).
- **Converter**: function-like macros defined in a .cpp are expanded at their uses
  (`HANDLE_CASE`, `E(i, j)`), `unique_ptr<T[]>` becomes `UniqueArray<T>`, std algorithms and
  `move`/`forward`/`swap` are spelled `::name` (a class's own `move` or a namespace's `anyOf`
  no longer captures them), `a & b` and `a && b` in conditions are no longer read as reference
  declarations.
- **Library**: `HashSet<T>`, `UniqueArray<T>`, `remove`, `max`/`min` of a brace list,
  `Vector::insert` of rvalues and `erase` returning the next position, `cbegin`/`crbegin`,
  `String(first, last)`, `Optional == value`, `UniquePtr == pointer`/`nullptr`, `hashOf`
  for pointers. Tests: `conversions.kpp`, `library2.kpp`, `callables.kpp`, `refparams.kpp`,
  `fnpointer.kpp`, `outofline.kpp`.

Two more fixes closed the pass: a template body re-typed for an instantiation now looks its
qualifier up from the definition's namespace (`ScrollBar<Policy>::ScrollBar` in `agui` could
not see `TextButton`), and `typeid(x)` yields the library's `TypeInfo`: every vtable starts
with the class's name, so the dynamic type of a polymorphic object is one load away;
`typeid(T)` and non-polymorphic objects get their static name. Test: `typeid.kpp`.

The generic lambda (an `auto` parameter) was the one construct left out at this point:
`Table::findFirstRowWhere` was a hand-written template in `programs/factorio/overrides/Agui/Widget/Table.kpp`
until generic lambdas arrived the same evening (below); the override is gone and `Table.cpp`
converts as written.

## Agui links and runs (2026-10-25, later)

The converted Agui (132 files) plus CommonUtil link with `programs/factorio/tests/agui_smoke.kpp`
into one program, and the program computes a layout: a `Gui` of 640 x 480 with its Void backend
(the backend Factorio uses for headless runs: fonts of 10 pixels per character and 20 per line),
a `Label` added to the top container, `logic()` once, and the label measures 100 x 20 for
"Hello Agui". convert.cmd builds it and compares the output with `agui_smoke.expected`, next to
the CommonUtil smoke test. Agui's style properties are inherited along a parent chain whose root
must define every property (the game fills the roots from its Lua prototypes); the smoke test
fills the three root styles by hand. `SystemClipboard` (SDL) is stubbed in `tests/stubs`.

Linking found four gaps: a function declared in several modules was declared twice in one
(declarations are now deduplicated per module), `= default` members referenced through vtables
or function pointers had no body (they are synthesised through the worklist), out-of-line
members of class templates were never paired with their declarations (the pairing used the
first part of the qualified name), and `static` written on the declaration only was lost on the
definition. Running found seven miscompiles that compile-time statistics, linking and the test
suite had all passed over, each now a test:

- Function-local statics were allocas (`static Style result(nullptr, nullptr)` in
  `Widget::getStyleStatic`): now a guarded global of the program. `staticlocal.kpp`.
- Reference globals were objects (`static const Style& defaultWidgetStyle = getStyleStatic()`):
  now a pointer bound by the global constructor. Out-of-line definitions of static data members
  (`double Gui::scale = 1.0`, `const Style& Widget::defaultWidgetStyle = ...`) are paired with
  their in-class declarations, so the initializer is no longer lost, and a constant defined that
  way serves as an array bound. `staticmembers.kpp`.
- `this` in a const member function was `C*`, so `this->getStyle()` picked the non-const
  virtual overload (null for the top container) over `getStyle() const`. `constthis.kpp`.
- A global of class type without user constructors was zero-initialised even when the class has
  default member initializers, a vtable pointer, or members that need constructing.
  `constthis.kpp`.
- `Derived*` to `Base*` skipped the adjustment to a base that is not at offset 0 (a polymorphic
  `Widget` over the plain `GenericTargetable`: the base sits after the vtable pointer), because
  both are `ptr` in LLVM; and a null pointer must stay null across that adjustment, in both
  directions. `nonprimarybase.kpp`.
- An out-of-line static member emitted before any call to it kept a hidden `this`
  (`ResizableText::splitNewlinesOnly` read its arguments shifted by one and produced empty
  lines): the main pass now pairs every out-of-line definition with its declaration first.
  `staticoutofline.kpp`.
- Default arguments of constructors called by default construction and of members of class
  templates (re-typed for the instantiation); `using namespace` inside a body. `defaultargs.kpp`,
  `templatemembers.kpp`, `outoflinedefault.kpp`, `defaulted.kpp`.

Crashes were located without a debugger: `--lib "-Wl,/MAP:file"` writes the linker map, the
smoke program installs a vectored exception handler that prints the faulting address relative
to the module and every stack slot pointing into the image, and a small script resolves them
against the map. The fastest route to each cause was to add `printf` lines to the converted
source (convert.cmd regenerates it), then shrink the finding to a probe against the standard
library alone (seconds to build, against 1.5 minutes with CommonUtil and Agui), then to a test.

What was left in Agui proper at that point: generic lambdas and `dynamic_cast` (both done since,
see below), pointers to member functions, thread-safe statics, destructors of globals at exit. Next: the SDL backend through C import and a
window, or the game's `Util` library, whichever the game's dependency order wants first.

## The specification suite (2026-10-25, later)

kovarex's direction for the next step: instead of learning what the compiler lacks by converting
and recompiling the whole game at every step, build a suite of small snippets, one per construct
the Factorio sources use, and let the suite be the specification of what is needed.
`compiler/tests/spec/<area>/<name>.kpp` holds one program per construct with its expected output;
`compiler\tests\spec.cmd` compiles and runs them all (129 snippets in two seconds) and writes
[spec-status.md](spec-status.md), where every construct is pass or pending (a known gap, with the
compiler's first complaint and the construct's count in the game's sources). A pending snippet that
starts passing fails the run until its pending line is removed, so the document never goes stale.

The construct counts come from a regex survey over the 7,371 files of `src`, `CommonUtil` and
`Agui` (scratch script, numbers in the snippet headers): default arguments 32k, `override` 16k,
`std::string` 11k, range-for 8.6k, lambdas 5.3k, `std::vector` 5.2k, `std::unique_ptr` 3.8k,
`throw` 3.1k, operator overloads 2.9k, `std::string_view` 1.7k, `std::optional` 1.6k,
`std::function` 1.5k, `requires` 1.3k, `std::map` 827, `dynamic_cast` 443, generic lambdas 330,
`std::array` 372, `std::span` 147, variadic templates 175, fold expressions 110.

The first run found 49 gaps (80 constructs pass), among them several that the Agui smoke test had not reached: aggregate
initialisation drops default member initializers of omitted members, two-dimensional array
initialisation, assigning through a returned reference, binary literals, designated initializers,
`goto`, bit-field layout, `alignas`, structured bindings (one form crashes the compiler), partial
specialisations silently ignored, per-instantiation static members of class templates shared, the
recursive variadic pattern, `emplace_back(7)` into `Vector<int>`, `::sort` without a comparator,
and the library's missing `Map`, `Tuple`, `Array`/`Span`, `SharedPtr`, `Variant`, threads.
Small library additions came out of it too: `memset`, `abs(int)`, the C math functions,
`OutOfRange`/`InvalidArgument`, `UniquePtr = nullptr`.

## Working down the suite (2026-10-25, evening)

kovarex's rule for the suite: fix errors first. In that order, one commit per few fixes, each
checked against the suite, the 40 end-to-end tests and the CommonUtil and Agui smoke tests:

1. **Crashes.** `auto& [w, h] = s;` crashed the compiler: the parser only recognised bindings
   under a plain `auto`, and the resolver and code generator had nothing for them. Bindings now
   type and address the matching member (or array element) of the hidden object, by value and
   by reference.
2. **Silent miscompiles.** Aggregate initialisation dropped default member initializers of the
   members left out; `int a[2][3]` was built as `int[3][2]`; `cond ? a : b` was no lvalue, so
   `pick(x, y) = 20` wrote into a temporary; `0b1010` was 0; `return local;` copied instead of
   moving; two conversion operators shared one symbol; a `Derived*` to a base after the vtable
   pointer was not adjusted and null did not survive the adjustment (found the same day by the
   Agui smoke test).
3. **Silently ignored.** Partial specialisations (the primary was used), static members of class
   templates (one object for all instantiations), designated initializers (taken positionally),
   constexpr functions as array bounds (bound 0), requires clauses (not consulted), alignas,
   bit-field widths, dynamic_cast (static), `goto`.
4. **Compile-time gaps.** Enum values as template arguments; a template calling itself deducing
   its own parameters afresh; `Args&&...` packs under references and `T(forward<Args>(args)...)`
   for scalar T; alias templates (their parameters were invisible while the target was converted);
   `typename T::Unit` and `Num<I>::Type` as dependent member types resolved on substitution (a
   new type kind, `DependentMember`), with value arguments matching specialisations; nested
   classes of class templates carrying the enclosing arguments; out-of-line members of templates
   with value parameters; default template arguments of function templates after deduction
   (`EnableIf` removes a candidate); `Conditional`; `sizeof(T[N])`; wide string literals; calls
   leaving a required parameter without an argument are now an error instead of a call with
   garbage (which is what `agui::label()` in the smoke test had been).
5. **Library.** `Map`, `Array<T, N>`, `Span<T>` (Vector and Array convert to it), `Tuple` with
   `get<I>`, `SharedPtr`/`WeakPtr`, `Thread`, `Mutex`, `LockGuard`, `UniqueLock`,
   `ConditionVariable`, `Atomic` (SRW locks, CreateThread, and `kpp_atomic_*` builtins the
   compiler turns into atomic instructions), `Vector` from a brace list, `memset`, `abs(int)`,
   the C math functions, `OutOfRange`/`InvalidArgument`.

6. **Generic lambdas** (330 Factorio uses) and deduced returns of function templates. `[](auto x)
   {...}` is a template: the parser invents a type parameter per `auto` parameter (as C++ does),
   the closure carries the parameter list, and the call operator is typed per call. The type
   checker keeps, for every lambda with template parameters, the environment it was written in
   (the enclosing locals, scope, `this`, instantiation); a call deduces the lambda's parameters
   from the arguments like a function template's, types the body in that environment once per
   set of arguments, and takes the result type from there. The code generator emits one call
   operator per instantiation, at the first call and after the call's arguments: a lambda
   argument's capture list is read where it is written, so its closure has to exist before the
   operator's body calls it (found by Agui's `Table`, where a predicate lambda captures another
   lambda and `this`; the closure of a `const auto f = [this](int) {...}` is the expression's,
   found by `ElementImageSet`). A lambda type depends only on parameters it does not bind itself,
   so a generic lambda can be a template argument. `auto&`, `const auto*` and plain `auto`
   returns of function templates take the written shape of the deduced type and are recorded on
   the call like any deduced arguments. `Table.cpp` converts as written; its override is gone.
7. **`for constexpr`** (design.md 8.2), the first of the section 8 features: `for constexpr
   (typename T : types<A, B>)` and `for constexpr (int i : {1, 2, 4})` inside functions. The loop
   variable is a template parameter of the body; the body is re-typed and generated once per
   element exactly as a pack expansion is (the resolver's per-instantiation re-typing with the
   element bound, then the statement emitted under those arguments), so `T::name()`,
   `squared<i>()` and `int buffer[i + 1]` work in it. Spec: `kpp/for_constexpr_values`,
   `kpp/for_constexpr_types`, `kpp/for_constexpr_constant`; `kpp/for_constexpr_switch` (one
   `case` per type) is the next step.
8. **Reflection** (design.md 8.3) on the same machinery: `for constexpr (auto m : members(T))`
   binds `m` to a member descriptor (a new compile-time type kind holding the member, its type
   in the class's instantiation and the class), `m.name` is a string constant, `m.offset` the
   field's offset, and `object.[m]` the member itself (an lvalue, so save and load loops can
   read and write it). Spec: `kpp/reflection_members`, `kpp/reflection_bases_offsets`.
9. **`E::fromStr(text)`** (design.md 8.4): generated on every kpp enum as `static Optional<E>
   fromStr(const char*)` and lowered to the library's `enumFromStr<E>`, written in kpp over
   `E::values` and `str()`. Found on the way: a qualified name through a template parameter
   bound to an enum (`E::values`, `E::count` with E = Direction) stayed dependent; the lookup now
   follows enum substitutions as it did class ones. Spec: `kpp/enum_from_str`,
   `templates/enum_through_parameter`.
10. **Typed unions** (design.md 8.5), the shape of `InputAction` and `std::variant` uses. The
    parser desugars `union enum Property : u8 { { {Integer, int}, {Text, String} } ... }` to a
    class with a nested kpp enum `Tag` (unscoped, so `Property::Integer` is the tag value), a `tag`
    member and an anonymous union of one storage member per alternative; the type checker gives
    `p[Property::Integer]` the alternative's type and `p == Property::Integer` bool; the code
    generator makes `p[E] = v` destroy the alternative held, set the tag and construct the value,
    checks the tag on every other `p[E]` (release_assert), switches on the tag for `switch (p)`
    (exhaustive like a kpp enum), and copies, assigns and destroys by the tag. Spec:
    `kpp/typed_unions`, `kpp/typed_unions_switch_copy`.
11. **`case` labels from `for constexpr`** (the third example of design.md 8.2): a switch body
    walks its `for constexpr` statements once per element to collect the labels (the kpp enum
    exhaustiveness check sees them too) and once more to emit them. **Pointers to member
    functions** (3 Factorio uses): `int (Calc::*op)(int) const = &Calc::mul;` parses as a
    declaration whose type keeps the class and the function type, `&Calc::mul` is the function's
    address (virtual ones are refused for now), and `(c.*op)(3)` calls through it with the
    object first, sharing the indirect-call emission with function pointers. Spec:
    `kpp/for_constexpr_switch`, `classes/member_function_pointers`.
12. **Template template parameters** (one Factorio use): `Container<T>` with `Container` a
    template template parameter is the parameter applied to arguments (a parameter type carrying
    them); deduction against `Vector<int>` binds `Container` to the template itself and `T` to
    `int`, and substitution applies the bound template to the substituted arguments. **The SDL
    header import** passes in the suite now that the runner hands kpp the game's SDL3 include
    directory when the Factorio checkout is present: `SDL_Rect` and `SDL_INIT_VIDEO` come straight
    from `SDL3/SDL.h`. Spec: `templates/template_template_parameters`, `interop/sdl_header`.

The suite went from 80 pass / 49 pending to 137 pass / 1 pending; the Factorio front end stayed
at 99.27% parsed and 77.6-77.8% typed (members of dependent qualifiers now count as dependent
instead of being guessed from the primary template). Left pending, in order of Factorio use:
only `Variant`, which stays pending by decision (a `std::variant` becomes a typed union; the
converter will need a mapping for the 24 uses). Not in the suite yet, and still open in design.md
section 8: `m.type`, `enumerators(E)`, `alternatives(U)`, and the `--tests` runner.

## src/Util through the converter: the first run (2026-10-25, night)

With the suite's compiler-side list empty, the next module of the roadmap is the game's `Util`
(370 files, 47k lines; 144 .cpp and 226 .hpp merged into 304 kpp files). The first run, with
CommonUtil and Agui as context and nothing hand-written yet:

```
compiler\build\kpp.exe --no-std --quiet --convert OUT --overrides programs\factorio\overrides C:\Factorio\libraries\CommonUtil C:\Factorio\libraries\Agui C:\Factorio\src\Util
compiler\build\kpp.exe --std stdlib --cinclude C:\Factorio\libraries\SDL3\include --errors 60 --unresolved 60 --emit-llvm out.ll OUT\CommonUtil OUT\Agui OUT\Util
```

| | |
|---|---|
| files parsing clean | 96.26% (43 parse errors in 18 files) |
| expressions typed | 85.4% (7.3% dependent, 7.3% unknown) of 340k |
| members bound | 82.9% (4.5% on an object of unknown type, 3.2% no such member) |
| unresolved names | 8,719 (mostly other modules: `GlobalContext`, `Log`, `Map/MapSerialiser`, `RuntimeError`, Lua) |
| std names without a mapping | ~80 kinds: traits (`is_trivially_*`, `is_arithmetic_v`...), `variant_size_v`/`visit`, `priority_queue`, `reverse_iterator`, `future`/`async`, `strong_ordering`, `time_t`/`localtime`, `uninitialized_*` |

The parse errors fall into two piles. Compiler gaps, each now a pending snippet: declaration
specifiers after the type (`float static f()`, `void inline g()`, `const static int x[]`),
array and function types as alias targets (`using Row = T[N]`, `using Unary = double(double)`),
operator functions called by name (`!operator==(l, r)`), `__stdcall` inside function pointer
types, a `requires` clause between a member's qualifiers and its body, and deduction guides with
`using Ts::operator()...` (`make_overload`). Converter bugs, to fix in `convert.cpp`: default
arguments `= {}` written as `= ()`; a removed friend or macro-generated declaration leaving its
`template<...>` header or `[[noreturn]]` attributes behind; the printf-format attribute macro
written as `(4, 5)` after the parameter list; a macro standing for `extern "C"` turned into a
constant; and `__try`/`__except` (SEH in CrashHandler and SystemUtil, which want override files
rather than a translation). The C import also needs curl's include directory (`Util/Http`), and
the 8.7k unresolved names say Util cannot be compiled alone: the game's root headers (`Log`,
`GlobalContext`, `RuntimeError`), `Map` and the Lua binding come with it, so the next conversion
set is Util plus those, with stubs for what the smoke tests do not touch.

The second pass, the same night, closed every parse error. Parser: specifiers after the type
(`float static f()`, `void inline g()`, `const static int x[]`), array and function types as
alias targets, operator functions called by name, calling conventions dropped from the tokens of
every source (as the C importer already did), the `requires` clause before a body no longer read
as a braced construction, and deduction guides parsed (and dropped by the converter: kpp deduces
from constructors). Converter: a carried default argument is the text after its `=` with std
names mapped (`= std::string()` had become `= ()`), a removed friend or declaration takes the
`template<...>` header and `[[attributes]]` written above it, `FORMAT_ATTR(4, 5)` goes with its
arguments, `NTAPI`/`WINAPI`/`EXTERNC` are known macros, and `__try`/`__except` become
`try`/`catch (...)` with a todo naming the dropped filter. Util: 0 parse errors in 304 files,
85.4% of expressions typed. The whole Factorio front end moved with it, from 99.27% to 99.54% of
files parsing clean (93 errors in 37 files, down from 208 in 59). Spec: `language/specifier_order`,
`language/alias_array_function_types`, `language/explicit_operator_call`,
`interop/calling_convention_pointers`, `templates/requires_clause_before_body`;
`templates/deduction_guides` stayed pending (the `Overload{lambdas...}` idiom needs `using
Ts::operator()...` and a pack of bases); since 2026-10-31 a pack of bases is an error until
something needs it (`templates/pack_of_base_classes_is_not_supported_yet`).

A first self-contained subset (`Util/Container`, `Util/Sort`, `Util/MathExpressions`, `BitBuffer`
with CommonUtil) compiles to 81.9% typed with 22 code generation complaints, and showed two
compiler gaps, both fixed the same night: a class template's default argument naming an earlier
parameter (`template<class K, class C = Less<K>>`) was converted without the parameters in
scope, so `Sorted<int>` got `Less<<unknown>>`; and a qualified name through a local alias
(`using Kind = Token::Special;` then `case Kind::None:`) was not followed into the alias's type.
Spec: `templates/class_template_default_arguments`, `language/switch_through_local_alias`. What
is left in the subset is the conversion set, not the compiler: `FlatMap`'s default comparator
lives on a forward declaration (`FlatMapForwards.hpp`), which the converter drops with the
declaration, and `FunctionArgumentIndex` lives in the game's root `Typedefs.hpp`; the converter
needs to carry default template arguments from forward declarations, and the Util set needs the
root headers.

Both done next: the converter carries default template arguments from forward declarations to
the definition's parameter list the way it carries default arguments of functions (`class Comp =
Less<>` on `FlatMap`), a single file can be a conversion input (`C:\Factorio\src\Typedefs.hpp`
joins the set), the library gained `Less<T>`/`Greater<T>` and their transparent `Less<>`/
`Greater<>` (std::less<>), and `Name<>` written with empty brackets takes every default. The
subset is at 82.6% typed with 15 complaints: the `LOG_*` macros (the game's `Log` is not in the
set), `Serialiser`/`Deserialiser` (`Map`), `FlatMap`'s initializer-list constructor (a loop
variable over `InitializerList<Pair<K, V>>`) and a brace list used as a value. Spec:
`library/less_comparator`.

## The Util smoke test runs (2026-10-25, night)

`programs/factorio/tests/util_smoke.kpp` evaluates four expressions with the game's
`MathExpressions::Evaluator` (`1 + 2 * 3`, `(1 + 2) * 3`, `10 / 4`, `2 * (3 + 4) - 5`) and prints
7, 9, 2.5 and 9: the tokenizer, the postfix tokenizer and the evaluator, their `FlatMap` tables
of operators and named functions (lambdas stored as function pointers), `Pair`, `StringView`,
`Span`, `debug_float_cast` and the exceptions they declare, all converted from C++ and compiled
by kpp. `convert.cmd` now converts Util with CommonUtil and Agui (461 files), links the subset
the evaluator needs (CommonUtil, `Util/Container` without `ExtendedBitBuffer`, `Sort`,
`MathExpressions`, `BitBuffer`, `ToStr`, the root `Typedefs`, `FloatCast`, `BitmapFormat`,
`NoiseRegisterIndex`) with four stand-ins in `tests/stubs` (`Log.kpp`: `logAndAbort`, which the
converter now makes of `LOG_AND_ABORT` and `LOG_ENUM_AND_ABORT`; `UtilHelpers.kpp`: the two map
helpers of `Util/Util.hpp`, whose whole header wants `Result`, SDL message boxes and regular
expressions; `MathStubs.kpp`: `Math::fabs`, since `Util/Math.hpp` brings the CPU intrinsics;
`FloatCast.kpp`: the failure handler that logs through the global context), and compares the
output.

Getting there took, in the compiler: class template argument deduction in expressions
(`Pair(a, b)`, `Span(p, n)`), `Vector::emplace(position, args...)`, range-for bindings inside
instantiations, `Alias{}` of a scalar, `Map`/`Set` from brace lists, `Less<>` and `Name<>` taking
every default, a conditional of a class and a converting branch having the class type, lambdas
without captures as pointers to function (a thunk per lambda, also for pointer-to-function
parameters and references to them), and the KPP_DEBUG_CALLS trace no longer crashing on
operators; in the converter: the function-macro table with text around `$1` (`toCStr`), the Log
macros, default template arguments carried from forward declarations, a single file as an input.

The first run linked and died at startup with heap corruption, exit 0xC0000374. Unbuffered marks
on stderr (`fputs` + `fflush`, each followed by `HeapValidate`) placed it: `PostfixToken`'s
constructor computes `number(type == Number ? strtodouble(String(data, length)) : 0)`, and the
code generator destroyed the `String` temporary at the end of the statement whichever branch had
run, freeing an unbuilt object for every token that is not a number. Temporaries made inside a
branch of `?:`, or inside the right operand of `&&`/`||`, now die inside that branch (spec:
`language/temporaries_in_branches`). Same lesson as Agui's: compiling and linking prove little,
running does. Spec suite: 156 pass, 2 pending.

## The whole converted set through the code generator (2026-10-26)

Running `kpp --emit-llvm` over everything converted (CommonUtil, Agui, Util and the root
headers: 488 files) is the next check after the smoke tests, since it exercises the generator
on all the code that types. It first died three ways: `friend Description;` (a friend class
named without the keyword) made an unnamed member that crashed the member walk; `operator<=>`
and `this->listValue.~vector()` were not parsed; and a value of unknown type passed where a class
is expected looped for ever through the copy constructor (LabelString, from `src`, is not
converted yet). With those fixed, the real gaps the report named each got a pending snippet and
then a fix: the defaulted three-way comparison (45 of Factorio's 58), `switch` on an object with
a conversion to an enum (Direction, Dimension), `String(count, char)` and the count forms of
`append`/`insert`, members found in a base taking the base instantiation's substitution
(`movement.x` on a `const Vector2D&` was typed `T`), `Table::value_type(65)` through an alias of
an instantiation, static constexpr members of instantiations, inherited constructors next to the
class's own, `explicit(Explicit)` on FixedPointNumberTemplate's constructors, requires-expressions
in `if constexpr`, `isConstructible<T, Args...>`, variable templates, explicit arguments binding a
trailing pack, `3 == id` through the reversed `operator==`, `Vector::operator==`. The game's own
2D `Vector` is spelled `Vector2D` in the conversion, since `Vector` is the library's std::vector.

The report went from about 1830 lines to 1650; what is left is almost entirely names from
modules not yet converted (Log, GlobalContext, Lua, Map, the root `src` headers), which the next
widening of the subset addresses. Spec suite: 173 pass, 2 pending (Variant by decision, the
Overload deduction-guide idiom). Front end unchanged at 99.54% of files parsing, typed
expressions 78.0% to 78.5%.

## The order that gets to a running game

1. Decide exceptions and RTTI; implement them (they shape what the converter emits).
2. Library parity, driven by the converter on `libraries/CommonUtil` first (313 includes, its
   own unit tests), then `Agui`, then `Util`: the first real modules of the game compiled and
   tested by kpp, with the resolver and codegen gaps fixed as they appear. (CommonUtil and
   Agui compile, link and run smoke tests as of 2026-10-25.)
3. Statics, intrinsics, constexpr and the small language gaps in the order the converter reports
   them.
4. The section 8 features, which the macro rewrite needs.
5. Lua, SDL3 and DirectX through C import; a window with the game loop; then the rest of `src`
   module by module, measuring the typed percentage climbing to 100.
6. Debug info, then the persistent compiler for the edit-build-run loop.
7. Release-build code quality: inlining across chunks, by ThinLTO or by kpp inlining trivial
   functions at IR emission (design.md section 2, decided 2026-10-28).

The compiler-side items are each days to a couple of weeks at the pace of the work so far; the
long pole is the conversion of 1.3 M lines, mechanical once the converter exists but a long tail
of constructs and library idioms, so it should start on CommonUtil as soon as exceptions are
decided rather than after the compiler is "complete".

## Full-src baseline (2026-10-28)

The compiled subset now includes everything: CommonUtil (29 files), Agui (235 files), and the
entire `src/` directory (3,779 files), plus tests. 4,043 kpp files through the code generator,
86,115 template instantiations before the OOM cap (5,172 remaining), 32,884 codegen errors.
(The command behind this first figure was not recorded; it is superseded by the definition below.)

### The headline number: how it is measured

The one number tracked from here on is **full-src codegen errors**: the error lines the code
generator writes for the converted CommonUtil, Agui, cxxopts, StackWalker, Lua and `src/`. After `convert.cmd`
(or just its conversion step into `kpp\`), from `programs\factorio`:

```
..\..\compiler\build\kpp.exe --std ..\..\stdlib ^
  --cinclude C:\Factorio\libraries\SDL3\include --cinclude C:\Factorio\libraries\SDL_Mixer\include ^
  --cinclude C:\Factorio\libraries\Lua --cinclude C:\Factorio\libraries --cinclude C:\Factorio\libraries\curl\include --cinclude C:\Factorio\libraries\glad\include ^
  --cinclude C:\Factorio\libraries\trio --cinclude native\include ^
  --errors 0 --unresolved 0 --emit-llvm kpp\full.ll kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\src 2> kpp\full-errors.txt
find /c /v "" kpp\full-errors.txt
```

The conversion behind it (convert.cmd's second one, into a fresh `kpp\`): `kpp --no-std --convert
kpp --ext .cpp,.hpp,.h,.kpp,.c --overrides overrides` with CommonUtil, Agui, cxxopts, StackWalker,
`C:\Factorio\libraries\Lua` and `C:\Factorio\src`. trio's include directory joined with Lua's
switch: the converted Lua formats through trio as its C++ build does, and its override_printf.h
imports trio.h.

- Inputs: exactly `kpp\CommonUtil`, `kpp\Agui`, `kpp\cxxopts`, `kpp\StackWalker`, `kpp\Lua` and `kpp\src`, not the
  whole `kpp\`: that directory also holds the `kpp\Util` copy of `kpp\src\Util` the smoke tests
  use and whatever stubs were copied in. `kpp\cxxopts` is in since 2026-10-28 (see "cxxopts"
  below); a count from before that leaves out its errors (13 when it came in). `kpp\Lua` is in
  since 2026-10-29. Until Lua's switch, later that day, it held only `LuaCPPUtilities.kpp`, the
  game's C++ overloads of Lua's API (`lua_pushstring` of a String, ...), while Lua itself was
  imported as C. Since the switch it holds Lua, converted ("Converting Lua" below), and the game
  reaches Lua's API and internals as kpp code. `kpp\StackWalker` is in since 2026-10-29 (see "StackWalker" below): the
  crash handler's stack walker, converted with the game; it came in with 1 error line and took the
  game's 8 StackWalkerToStream lines ("a base class names 'StackWalker'") with it.
- The SDL_Mixer include directory is required: the imported C headers compile as one unit, so a
  single missing header fails all of them and every Lua, SDL and C library use becomes an error.
  The run is valid only if its output has no `importing C headers failed` line and shows the
  header count of its tree (50 on 2026-10-28; 54 since glad's include directory joined on
  2026-10-29, when the converter imports `glad/glad.h` for the OpenGL backend; 65 since Lua's
  switch the same day, which took Lua's three headers and kpp_lua_internals.h out of the import
  and put trio.h in).
- What it counts: every line on stderr, which is one code generator error per line (`file:line:
  codegen does not support ...`, `function type unknown, skipped`, ...). Front-end complaints
  (unresolved names, unknown expression types in the statistics on stdout) are not in it.
- The instantiation cap: there is no deliberate cap. When the code generator runs out of memory
  it stops the template worklist and writes one line, `codegen: out of memory after N template
  instantiations (M remaining)`. That line is included in the count; the errors the M remaining
  instantiations would have produced are not. Report the figure together with N and M. (Since
  69ffce0 it does not happen: the "out of memory" was an out-of-bounds read, not memory.)
- A run that ends with `codegen: out of stack (recursion without end) in F` stopped there: the
  code generator recursed without end on F and the process ended (continuing after a stack
  overflow can leave the heap broken, which is what made some runs spin for 400+ s until the
  fix of 2026-10-28). The count of such a run is not a headline; report F instead.
- The count moves by a few lines between identical runs (the parallel front end's instantiation
  checks race on the AST's type fields): take two runs.

Measured on master f688026 (2026-10-28): **12,750** codegen errors, out of memory after 88,868
instantiations with 7,758 remaining; 12 s on the 9950X (90eab80, before the SAVING_TAG change:
13,168, out of memory after 91,746 with 5,735 remaining). For comparison, the full-program step
inside `convert.cmd` (all of `kpp\`, 4,403 files, without the SDL_Mixer include, so the C import
fails) gives 15,976 stderr lines on f688026, of which 15,969 are codegen errors. Since 0d91626,
`convert.cmd` runs exactly the headline command and prints the count.

The converter's share, measured with one compiler (master 11dc873) and the converter as of
d40fb8a against the converter at 11dc873: **14,445 -> 12,352** (-2,093). What changed: BITFIELD
and MAKE_OPTIONAL expansions end with `;` (17 files failed to parse) and BITFIELD has
`contains<value>()` and `uint64_t`; SAVING_TAG and SAVING_STATISTICS are `_` guard locals; the
Log macros call Logging with the use's file and line; ADD_VALUE, SKIP_VALUE and ADD_ENUM expand
use by use, with `#NAME` as the argument's original spelling; the 31 hidden friend operators
survive (member operators, or functions at namespace scope). By package, the biggest moves:
Entity 1,278 -> 782, Graphics 1,175 -> 814, Logistics 316 -> 173, AI 186 -> 76, Fluid 120 -> 28,
src top level 949 -> 814; Util rises 1,722 -> 1,923 because code that failed to parse or
resolve before now reaches the code generator. The `.first`/`.second` failures are not a
missing Pair mapping (std::pair converts to the library's `Pair`): they are range-for loops with
`auto` over dependent ranges in templates, spec `templates/range_for_auto_dependent` (pending).

Silent fallbacks in the code generator turned into errors (2026-10-28), which raises the count;
it is a correction, not a regression: those lines were code compiled to something other than
what it says. On one frozen tree (master 5b17992's converter output), two to three runs each:
**11,409 to 11,415 -> 11,537 to 11,540** (+125). Of that, 146 lines are `a conversion from a
value of unknown type to T`: convert() used to treat a value of unknown type as a pointer, so a
condition on it became `!= null` (always true for anything non-zero), an integer became its bits
through `ptrtoint`, and a pointer passed it through. The rest of the change is the hang fix: two
recursions without end that overflowed the stack (10 functions, each `ran out of stack`, and
some runs then hung) are errors now: `converting A to B: the constructor chosen needs the same
conversion for its own parameter` (5) and `the class String, which contains itself` (4, in
NoiseExpressionStorage::getOrCreate; a layout with a member of its own type). Earlier in the day
the same rule removed other silent answers without changing the count much: copy-initialisation
from another class's prvalue (the result's bytes became the object), an inherited
`operator bool` never found (the object's address compared with null instead).

**Class layouts (2026-10-28): 9,754 to 9,758 -> 38,014 to 38,022.** The jump is the same kind
of correction, and the largest: the layout of a class silently dropped what it could not lay
out, and every function using the class compiled against that wrong layout. Four fallbacks: a
second polymorphic base was erased from the layout (its fields and vtable gone, its virtual
calls finding no base); a member of unknown type became 8 placeholder bytes (every later field
at a wrong offset); a base of unknown type, or a base or anonymous member whose own layout
failed, was skipped; and after a layout failed once, every later use got the half-built layout.
All are errors now (`the layout of C: ...` where it first fails, then `the class C, whose layout
failed where it was first used` in every function that needs it). About 260 root causes carry
the 28,000 new lines (one frozen tree, master 4c98ac0's converter output, two runs each):

- **140 classes with a second polymorphic base**: multiple inheritance of virtual functions is
  not implemented (one vtable pointer per object). Among them the core classes, so the cascade is
  large: `Entity` 2,125 failing functions, `Player` 1,034, `Surface` 671, `EntityPrototype` 541;
  `TriggerList<X> : ..., TriggerListBase` for every tip trigger. Without this one the count is
  28,579 to 28,596. Implementing it (secondary vtable pointers, this-adjusting thunks) waits for
  kovarex's scope decision (full multiple inheritance or one polymorphic base plus interfaces).
- **107 members of unknown type** (116 lines), by written type: time points and durations
  (`Chrono::steady_clock::time_point` 13, `TimePoint` 4, `Chrono::system_clock::time_point` 3,
  `Chrono::nanoseconds` and member pointers to it, `ClockDuration`, `Clock::time_point`, ...,
  about 35 in all); `UnderlyingType bits` in SmallBitset<N> (11); `Signal<>` members such as
  `onChanged` (11); a template parameter left in a member type (`T`, `T*`, `A`, `B`, `EntityT*`,
  `IndexType`, about 15); nested container types (`HashTable<...> table` 5, `RbTree<...> tree` 2);
  `Variant<...>` (4); one each of CURLcode, cxxopts::ParseResult, Gdiplus Status, a DXGI function
  pointer and a few local enums.
- **5 bases of unknown type.**

**Undeclared type names (2026-10-29): 23,197 -> 24,168.** A correction of the same kind: a type
name declared nowhere becomes the resolver's placeholder class (a draft, so that checking goes
on), and codegen laid that out as an empty class, so every function using it compiled against a
one-byte nothing. Now a layout that needs one is an error naming it (`the type 'X' is not
declared`, `the layout of C: the member m (...) names 'X', which is not declared`): 1,239 lines,
60 names. By name: CSteamID 803 (SteamID's base: the Steam API is not imported), GLuint 125 and
GLenum 16 (the OpenGL backend's object ids), CComPtr 80 and DXGI_SWAP_EFFECT 41,
PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN 8, IStream 3 (the DirectX backend), RE2 25 (MacroReplacer's
pattern), `path` 24 (std::filesystem::path, Path's base), HAuthTicket 12, TooltipProvider 12,
ReferenceWrapper 11, StackWalker 8, ProtoAutoplacer 6, LevelRange 5. The same change has codegen
check the static_asserts on a class's size or alignment (the checker leaves them to the
layouts; those of class template instances were never checked): 12 fail, most because layouts
have no empty-base optimisation yet (CorpseSaveFlags, DrawingFlags, SamplingMode,
SpriteDrawOrder, ...), and 128 lines are DeserialiserHelper's catch-all `loadValue(..., T&,
Args&&...)` with its `static_assert(sizeof(T) == 0, "Unknown type")`, which overload resolution
picks for `Optional<X>` targets (silent before: the assert needs T's layout). About 400 lines of
other errors went, from functions whose first error is now the undeclared name. One tree (the
converter output of master eac68d2), master's compiler against this one.

**Unknown constant arguments in layouts (2026-10-29): 24,143 -> 27,742.** Another correction: a
class template instance whose constant argument the checker could not evaluate was laid out with
the argument as 0, so `char data[N]` was an empty array that every write ran past (and a member
or local array whose length was no evaluable constant had length 0 the same way). Now each is an
error (`the layout of Imm<<unknown>>: the argument for N is a constant the compiler could not
evaluate`, `... is an array whose length is no constant the compiler could evaluate`): 4,314
lines, nearly all from four gaps of the checker's constant evaluator, for the interpreter
(design.md, "Compile-time evaluation"):
- **A call of the library's max**, `ImmutableStringTemplate<::max(sizeof(SharedPtr<const String>)
  + 1u, 2 * sizeof(const char*) - 1)>`, PropertyTree's KeyType: 3,366 lines (every function that
  touches a PropertyTree). `::max(size_t(3), size_t(5))` alone does not evaluate.
- **A scoped enumerator cast to an integer**, `RenderLayer::LayerType(RenderLayer::LAST)` (DrawQueue's
  sprites, 605 lines), `size_t(TileRenderLayer::LAST)`, `size_t(AlertType::ALERTS_COUNT)`,
  `size_t(TileRenderGroup::Last) + 1`: the arrays of the draw queues and the alert center, about
  800 lines in all.
- **A constexpr static member computed by those**, InputAction::inputActionCount (Bitset<?>, 91).
- **A constexpr member function called on a constexpr array**,
  `ChunkGeneratedStatus::generationTaskStates.size()` (28).
About 740 lines of other errors went, from functions that now fail first at such a layout. One
tree (the converter output of master b2e6053), master 9909b71's compiler against this one.

**The interpreter's first step (2026-10-29): 22,776 -> 22,562.** The checker and the code
generator compute constants with one typed arithmetic (design.md, "Compile-time evaluation",
step 1). What went: the PipetteID and FactoriopediaID constructors (65 lines, behind constants
the code generator's folds compute now); the last unknown constant arguments in layouts
(`Array<Deque<MapGenerationRequest>, generationTaskStates.size()>` 28,
`Bitset<Limits<DamageTypeID::IndexType>::max() + 1>` and the other Bitset<?> 14, six other
Array<?> 6); InputAction::inputActionCount read at run time (6); the static_asserts the compiler
cannot evaluate, 39 -> 22 (floats, enumerators converted to integers, `sizeof` of a local array,
folds over packs). With it, bit fields with a default member initializer (`bool reserved : 1 =
false;`, AsteroidChunk): the parser read the width as the assignment `1 = false` (92 lines, and
the initializer was lost); with the width read right, the code generator wrote each bit field's
initializer over the whole storage unit it shares, and an aggregate's values went to the units
instead of the members, silent wrong values both, now stored into each bit field's own bits (spec
classes/bitfield_default_initializer). The lines that came in are code that gets further:
multiple inheritance in Surface's and Entity's layouts (+12), `Bitset<256>::reference` and
Pair's constructors (library gaps). One tree (the converter output of 9a5ce8d, with the glad
include), 9a5ce8d's compiler against this one.

### The configuration (2026-10-29)

The converter preprocesses the game as one real build of it: **FastDebug for Windows x64 with
Visual Studio 2022**, the configuration the clang comparison in prototype-results.md used. Its
defines come from `fastbuild/fbuild.bff`: the Windows `.defines` (WIN32_LEAN_AND_MEAN,
CRT_NONSTDC_NO_DEPRECATE, _CRT_SECURE_NO_WARNINGS, _SCL_SECURE_NO_WARNINGS, _WINDOWS,
_USE_MATH_DEFINES, USE_THREADS, WIN32, _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS, LUA_USE_LONGLONG,
FACTORIO_USE_D3D), the x64 WIN64, vs2022's `_WIN32_WINNT=0x0601`, FastDebug's own (_DEBUG, DEBUG,
USE_COMMON_HPP, LUA_USE_APICHECK, DISABLE_EXPRESSION_ID, SPACE_AGE) and the factorio project's
(NOMINMAX, BUILDING_WARNLESS_C, CURL_STATICLIB, SDL_MAIN_HANDLED, SDL_SENSOR_DISABLED); then what
MSVC predefines for x64 (_WIN32, _WIN64, _MSC_VER, _M_X64, _M_AMD64, `__cplusplus` as 199711L,
since the game does not pass /Zc:__cplusplus) and the Windows SDK names the game tests
(sdkddkver.h's versions, ENABLE_VIRTUAL_TERMINAL_PROCESSING, DISABLE_NEWLINE_AUTO_RETURN,
GUID_DEFINED). The table is `buildDefines` in convert.cpp.

Every other name is undefined, as in C, but a file's own `#define` and `#undef` lines count from
where they stand, and an `#include` of a converted header brings what that header leaves defined
(HAS_SSE2 from CpuIntrinsincs.hpp, DEBUG_NAVMESH_STATS, DEV_ONLY_DEBUG_TOOL and IMGUI_ENABLED from
the debug headers, CXXOPTS_HAS_OPTIONAL inside cxxopts.hpp). A header is preprocessed once, on its
own, so its `#if` lines do not see what its includer defined before including it (no game header
depends on that). Its macro uses do where one source file includes it: they expand the function-like
macros that file defines before the include and those of the headers it includes before it, as the
C++ build compiles the header's text there (OpenTTD's table headers: table/heightmap_colours.h uses
smallmap_gui.cpp's MKCOLOUR, the settings table saveload.h's SLE_OBJECT_ADDRESS). A header that several files include,
or a header includes, gets the function-like macros it calls (and those their text calls) that every source file
reaching it has read in another file to its end before including it first, where the macro is defined once in the
program and never `#undef`ined, so that no file can give it another meaning (OpenTTD's Squirrel: sqclosure.h, which
eight .cpp files include after sqvm.h, calls its `_ss`; sqobject.h, which sqpcheader.h includes after squirrel.h, calls
its ISREFCOUNTED; OpenTTD's headers call stdafx.h's lengthof; 2026-12-01). An object-like macro whose body reads
a member or an element (`a.b`, `p->b`, `a[i]`) is no constant: it is written out at its uses, with the object macros its
text names that hold there, as the preprocessor rescans it (OpenTTD's Squirrel: sqvm.h's `#define TARGET
_stack._vals[_stackbase+arg0]`, sqvm.cpp's `#define arg0 (_i_._arg0)`, `_i_` its interpreter loop's instruction, which
`const auto arg0 = (_i_._arg0);` at the file's scope did not see; 2026-12-01). One written out for another reason whose
text calls a function-like macro that holds at the use is rescanned there the same way (smallmap_gui.cpp's `#define
MKCOLOUR_0000 MKCOLOUR_XXXX(PixelColour{0x00})`, whose call was written as it stood; 2026-12-01). One whose text names a value
that may vary, a name the converted files declare as a variable that is no constant, a local, a data member or a
parameter, is written out at its uses too: a constant of it read the value once, when the program started (`#define
CURRENT (counter)` read 0 after `counter = 5`, silently; Squirrel's sqlexer.cpp `#define CUR_CHAR (_currdata)`, a
member the constant did not see; 2026-12-02). An `#if` on a name that no build flag and no converted file defines, outside the list of
names undefined on purpose (`undefinedOnPurpose`: other platforms, compilers and build types, and
the debug switches the sources keep commented out), gets a TODO saying it was taken as undefined;
on this tree there is none. The front end lexes each file with the same branches
(`SourceConfiguration`, built once from all the inputs), so the two never disagree.

A file's function-like macro is defined too, and an `#if` that calls it has its body with the call's
arguments, as C's preprocessor expands it; its name without arguments is 0, as in C (2026-11-30, cppinput
if_of_a_function_like_macro). Before, any such call was 1, whatever the body: re2's sparse_array.h and
sparse_set.h, `#define __has_feature(x) 0` where the compiler has none, kept their MemorySanitizer branches,
and opus's and opusfile's GNUC_PREREQ tests took GCC's branches on Windows, where clang-cl defines no
`__GNUC__`. Of the libraries converted by then, only those two convert otherwise: their branch hints
(opus_likely, OP_LIKELY: `__builtin_expect`) and opusfile's warning pragma are Windows' own, and their
source-edits.txt keep GCC's on Windows too, so their conversions are what they were, byte for byte.

An `#if` or `#elif` is read whole, as C reads it, and computed as C computes it (2026-11-30, cppinput
if_with_a_comment_before_its_continuation, if_arithmetic_as_c_computes_it, if_the_converter_cannot_evaluate).
A comment in it is a space, and a line comment takes the rest of the line, its continuations joined first:
curl's openssl.c writes `#if (OPENSSL_VERSION_NUMBER >= 0x0090700fL) && /* 0.9.7 or later */ \` with the rest of
the condition on the next line, and the converter, which cut a condition at its first comment, stopped with an
exception there; SDL3's SDL_stdinc.h has a comment inside its condition too. The values are intmax_t's and
uintmax_t's: a constant with a u in its suffix or past LLONG_MAX is unsigned, and so is what an operator makes of
one, so curl's select.c `#if TIMEDIFF_T_MAX >= ULONG_MAX` is false on Linux, where the converter, computing in
long long, answered true. `?:`, character constants (curl's strtoofft.c, `#if ('9' - '0') != 9 || ...`) and
0b101 are read; an operand that `&&`, `||` or `?:` does not evaluate is read but not computed, and a macro is a
name inside its own body (`#define X X`: 0). An `#if` the converter cannot read to its end, or whose value it
would guess (a character constant past '\x7f', which is a signed or an unsigned char's; a header that a macro
names in `__has_include`; a wide character constant; a division by 0 or a shift past 63), is an error naming
it, in C and C++ alike: before, what it did not read was dropped and the rest taken for the answer. So glad.c's
UWP test, `#if !WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP) && WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_APP)`,
of a macro the C mode did not have, was taken as true on Windows, and glad's own loader of OpenGL returned 0 there
(the game loads it through gladLoadGLLoader, so it never called it); the C mode's Windows defines have
winapifamily.h's partitions for a desktop application now, and glad's conversion loads opengl32.dll as the C
build does. Of the libraries converted by then, only glad converts otherwise; zstd's, minizip's and imgui's
CONVERSION.md name more of each such condition.

Before, a name outside two short lists was "unknown" and the converter kept the first branch of
its `#if`, so `#ifdef STEAM` counted as defined while `#ifndef STEAM` counted as undefined, and
`#if defined(NINTENDO_SWITCH2) && !defined(SPACE_AGE)` (GlobalContext::isSpaceAge) took the
Switch branch. The Steam integration is now out, as in every non-Steam build: SteamID.hpp's
`#else` stub replaces the class over CSteamID, and the Steam API needs no interop for this build
(a Steam build would need a port of SteamContext and SteamSocket over steam_api_flat.h).

FACTORIO_PACKAGE, which the converter defined since its first commit with no reason recorded, is
the packaged (shipping) builds' flag; FastDebug does not define it, so the conversion no longer
does. Without it the developer tools are in: DEV_ONLY_DEBUG_TOOL and IMGUI_ENABLED become defined
(DebugTools and its imgui windows, the debug renderers, DrawQueue's debug drawing), the entity
leak counter and the developer-only commands and options. Paired on the same tree, headline as
defined above: FastDebug with FACTORIO_PACKAGE 22,968, exact FastDebug 23,720; the 752 lines are
that developer code, much of it calls of imgui, a C++ library without an interop yet (design.md's
route: a thin C wrapper; cimgui is one). Against the old configuration (24,458 on b77b5ff): 958
lines fewer (the Steam code: CSteamID, HAuthTicket, CCallResult in 800 functions) and 220 more
(functions now reaching their next error, and the developer code). kovarex's standing rule is to
compile the whole game, so FACTORIO_PACKAGE stays undefined and imgui joins the C++ libraries to
wrap (after RE2 and DirectX, via cimgui).

### RE2 through a thin C wrapper (2026-10-29)

The first C++ library on design.md's route ("a thin C wrapper"): 17 game files use RE2, about 20
fixed patterns (FullMatch with string, StringPiece and integer targets, Replace) and
MacroReplacer's patterns built at run time. `programs/factorio/native/re2_c.cpp` is the C
interface: an RE2 object behind a pointer, a match with its submatches as offsets, Replace and
GlobalReplace, and RE2's own parsers of submatches into numbers (so FullMatch's parsing is RE2's,
not a copy). `native\build.cmd` compiles it with clang-cl as the game's Release builds are made
(/MT, /O2, against libraries\re2) into `native\build\factorio-native.lib`; a link of the converted
game passes it with `--lib`, next to `C:\Factorio\vs2022\Releasex64\re2.lib`. The kpp side is the
RE2 class and re2::StringPiece (a StringView with RE2's ToString, CopyToString, AppendToString) in
`overrides/src/Util/RegexUtil.kpp`, appended to the converted RegexUtil; the game's RegexUtil
itself converts as written. Headline 22,558 -> 22,529 (paired on de36765): the 20 MacroReplacer
layout lines, the 8 "RE2 is not declared" and the StringPiece calls go.

### DirectX through generated COM classes (2026-10-29)

The DirectX 11 backend calls COM interfaces C++-style (`device->CreateBuffer(...)`) and keeps
them in ATL's CComPtr. kpp's single-inheritance vtables are MSVC's since 8b63e33, so a COM object
the system hands out is called through a kpp class whose virtual functions are the interface's
methods in vtable order. `programs/factorio/native/generate_com.py` reads that order and the C
signatures from the Windows SDK headers' C definitions (each interface's `IFooVtbl`), the bases
from their C++ ones, and writes:

- `overrides/added/src/Graphics/DX11/ComInterfaces.kpp`: 101 interfaces (all of d3dcommon, dxgi
  to dxgi1_5, d3d11, d3d11_1, d3d11sdklayers; IUnknown, ISequentialStream, IStream,
  IWICImagingFactory), 1,739 vtable slots, each class with only its own methods and no destructor.
- `native/include/kpp_directx.h`, the one import the converter writes for any of the DirectX, DXGI,
  WIC and COM headers: it marks those interfaces defined (`__IFoo_INTERFACE_DEFINED__`) before
  including the SDK headers, so the import keeps their types, functions and constants but not the
  interfaces' C structs, and then declares their IIDs. What else those guards hold it declares
  again after the SDK's headers: IUnknown's `typedef IUnknown *LPUNKNOWN;` (CoCreateInstance's
  parameter) and IStream's LPSTREAM, STATSTG and its enums (STREAM_SEEK_SET, ...). The headline
  command passes `--cinclude native\include` (relative to programs\factorio).

`overrides/added/` is new: hand-written files with no C++ counterpart, written into the output at
their path (CComPtr is `overrides/added/src/Graphics/DX11/ComPtr.kpp`, ATL's semantics). The
converter turns `__uuidof(IFoo)` into `&IID_IFoo` (C's REFIID is a pointer). Checked on WARP:
D3D11CreateDevice, CreateBuffer and GetDesc through the classes, QueryInterface for IDXGIDevice,
GetAdapter, GetDesc, and the Release counts (link d3d11.lib, dxgi.lib, dxguid.lib from the SDK).

Headline 22,513 -> 22,405 (paired on 9e06cde): the CComPtr, DXGI_SWAP_EFFECT,
PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN and IStream lines go. What the backend reaches next is the
Windows SDK's macros, which the import does not make yet (the codegen thread's next importer
item): FAILED and SUCCEEDED (about 28 functions), ZeroMemory, LoadLibrary and _T, the HRESULT
constants (E_INVALIDARG, E_FAIL, DXGI_ERROR_*, whose bodies call _HRESULT_TYPEDEF_), plus
D3D11CalcSubresource (an inline function d3d11.h has only for C++), SHCreateMemStream (shlwapi.h)
and a GUID written with brace elision (language/brace_elision_in_aggregate, pending).

### The first link (2026-10-29, morning)

`programs/factorio/link.cmd` gets to the linker for the first time: all 64 modules compile in clang
(no LLVM rejects, no crash), and link.exe ends with LNK1120, **7,372 unresolved externals**:

- 7,346 game functions, the ones codegen errors leave out (the headline);
- 17 SSE intrinsics the code generator does not implement yet (_mm_cvtss_f32, _mm_set_ss,
  _mm_unpacklo_epi8/epi16, _mm_packus_epi16, ...): intrin.h's are now imported as typed functions,
  so a missing one is an unresolved symbol, not an untyped call; the game uses about 70 more of
  them in functions that still have other errors;
- MSVC's __cpuid and _BitScanReverse, ws2tcpip.h's inline gai_strerrorW, the overrides' kppStbirMalloc
  and kppStbirFree (native's stb_image_resize calls them), and stb_image_write's
  `stbi_write_png_compression_level` variable. (version.lib, which SDL's IME code needs, is now on
  the link line.)

What it took, from 64 rejected modules (each module's first error): the scan that declares the
names a module uses without defining them read the `@` inside quoted names and strings (a local
lambda `f::__lambda_1_2@10834` became `declare void @10834()`, and two string constants became the
"functions" `factorio.com` and `serialized`); an `auto` function template's signature was typed from
a copy of its instantiation's copy, so the lambda it returns was another closure type than its
body's (`%closure.X.2`, never laid out); a closure whose layout failed half way was used half built
(a call with no callee); closures nobody could build (their function failed first) get a placeholder
type under --keep-going; `return s.append(x)` with String::append returning void (cxxopts) is now an
error, not `ret ptr` with no value; intrin.h's `typedef float __m128 __attribute__((__vector_size__(16)))`
made `__m128` a float (vector typedefs are no longer imported, so __m128 & co. stay the compiler's
vector types), `__inline__` stopped the import of every static inline function, and the SSE
operations returned slot addresses that locals then stored as vectors (vector values are registers
now, interop/sse_vector_values); a lambda emitted between a `goto` and its label forgot the label
(language/goto_past_lambda); value-initializing a 1 MB array member (`store [1048576 x i8]
zeroinitializer`) crashed instruction selection (a memset now); and the entry is `wmain`.

### The link line (2026-10-29)

`programs/factorio/link.cmd` links the converted tree: kpp `--keep-going --exe` against the game's
own Release builds of its libraries (C:\Factorio\vs2022\Releasex64), `native\build\factorio-native.lib`
(built first by native\build.cmd), and the Windows libraries of the game's link line
(fbuild.bff's .extraExecLibs: dnsapi, wldap32, gdi32, comdlg32, ole32, winmm, psapi, opengl32,
gdiplus, shell32, shlwapi, user32, imm32, oleaut32, setupapi) plus dxguid, uuid and windowscodecs
for the COM interfaces' IIDs, which C++ compiled in through __uuidof. The native library now also
holds the header-only C libraries the game implements inside its .cpp files, with the
configuration those files give them: stb_image_resize with BitmapUtil's allocator, sdf,
stb_rect_pack (header_only.c) and jc_voronoi in double precision with the game's deterministic
Math::atan2 (jc_voronoi.cpp: the game's copy of the header calls std::floor). The game functions
they call are exported to C by overrides (kppStbirMalloc, kppStbirFree in Graphics/BitmapUtil,
kppMathAtan2 in Logistics/Triangulation), and the import of jc_voronoi.h goes through
native/include/kpp_jc_voronoi.h, which gives it the same double precision. The converter also
leaves out the two files the Windows build does not compile (fbuild.bff's
.factorioFilesForOtherPlatforms: Graphics/PngLoad.cpp, which is what needed libpng, and
Util/StacktraceToStream.cpp), and an #error the configuration reaches is a TODO, no longer only
removed.

On master 8179bf6 with these, every one of the 64 modules still fails in clang (IR codegen
rejects), so the link itself lists nothing yet. Counted over the modules instead: of the 552 C
functions declared and defined in no module, 43 are in none of the link line's libraries either
(llvm-nm over each): 16 libpng functions (PngLoad, now left out), the LLVM intrinsics codegen
names as functions (llvm.memcpy, llvm.sqrt, llvm.va_*, 14 llvm.x86.sse*), MSVC's
_BitScanReverse, __cpuid and _mm_prefetch, ws2tcpip.h's inline gai_strerrorW, and two names
that are no functions (`factorio.com`, `serialized`). Headline 22,321 -> 22,318.

### What the link misses: the second number (2026-10-29)

The headline counts the code generator's error lines; a function the game needs can also be
missing from the link with no error line at all. So link.cmd's unresolved externals are tracked
too, split by `programs/factorio/externals.py`, which link.cmd runs after the link:

- **left out, codegen failed**: a function with an error in link-errors.txt, or one left out
  because a function it asked for failed (a lambda in it, `requested by`). These follow the
  headline, split by the owner of the error.
- **never emitted, no error**: declared, used and never defined, and nothing says why. The
  headline does not see these. Report this count next to the headline.
- **C names**: a function of a C library the link line lacks, or an inline function of a C header,
  which the import declares and does not define.

On master cf27481 with the Logitech bridge and iphlpapi (below): headline 262, LNK1120 492 = 223
left out + 266 never emitted with no error + 3 C names (_alloca, which codegen should lower;
gai_strerrorW and IsWindows8OrGreater, inline functions of ws2tcpip.h and versionhelpers.h). The
266, by cause, each a pending spec:

- about 200: out-of-line definitions of class templates' members whose return type names the
  class's member type through the class, `typename ID<T, I>::IndexType ID<T, I>::loadIndex(...)`
  for `static IndexType loadIndex(...)`: the definition is not attached (ID::loadIndex,
  Prototype::getLoader, SimpleSlot::getCount, ComplexExpression's compile*Arguments,
  FlowDataFrame, LazyCreatedStatistics, BezierInterpolation;
  templates/out_of_line_member_dependent_return_type);
- about 44: out-of-line member templates of class templates, `template<class S> template<class F>
  void Frame<S>::merged(F) const` (FlowDataFrame::getMergedValues, ImmutableStringTemplate's
  operators; templates/out_of_line_member_template_of_class_template);
- 4: out-of-line members of partial specializations (FallbackValueHolder;
  templates/out_of_line_member_of_partial_specialization);
- 2: MainLoop's `Atomic<HeavyMode> globalHeavyMode(HeavyMode::Disabled);`, read as a function
  declaration (language/global_with_parenthesized_initializer);
- the rest: function templates and two lambdas that templates' instances use and codegen never
  instantiates (countsAsButtons, getSortedCounts; not reduced yet).

On master 251e4e2 (later the same day): LNK1120 55 = 53 left out + 2 never emitted + 0 C names.
Every one of the 53 has its root cause named, almost all in a pending spec that says its owner
(25 the resolver's, 19 codegen's, 9 the templates thread's); the never emitted are a CRTP base's
static member taken through the derived class (computeConstant) and an MplVector::forEach of a
lambda. To redo the split: link.cmd, `externals.py kpp\factorio.exe.link.txt kpp\link-errors.txt
GROUP` for a group's symbols, each one's function's first error in link-errors.txt, and
`kpp --why-at "File.kpp:LINE,..."` (quoted: cmd splits arguments at commas) on the lines whose
error names no cause by itself.

On master 185a717 (the evening): LNK1120 5 = 4 left out (the headline's 4 lines) + 1 never
emitted (computeConstant, templates/inherited_static_overload_as_function_pointer) + 0 C names, and
the same 5 after Lua's switch: the converted Lua links whole, with lua.lib gone from the link line.

The link also takes the Logitech LED SDK now (fbuild.bff links `libraries/Logitech/x64/
LogitechLEDLib.lib`): its functions are C++, so `native/logitech_led_c.cpp` gives the six the game
calls C names and `overrides/src/LED/Logitech/Includes/LogitechLEDLib.kpp` defines the header's
functions on them; and iphlpapi for UDPSocket's GetIpAddrTable.

### The first run (2026-10-29, afternoon)

`programs/factorio/run.cmd [game arguments]` builds the converted tree as link.cmd does and runs
it: `run.cmd --version`, `run.cmd --dump-data`, or no arguments for a normal start.

- **Where it runs.** factorio.exe goes to a folder per configuration, named as Factorio's
  (`bin\Debugx64vs2022`): `C:\factorio-in-kpp\bin\Debugx64\`, `bin\Releasex64\` and
  `bin\FastDebugx64\` (build.kpp; run.cmd the first two), where the C++ build puts its own relative
  to the data, so the game's path discovery works unchanged and reads `C:\factorio-in-kpp\data`.
  build.kpp and run.cmd write `C:\factorio-in-kpp\config-path.cfg` naming `config\`
  (`use-system-read-write-data-directories=false`) and `config\config.ini` (when missing), whose
  write directory is the repository's root, as C:\Factorio's is: config\, saves\, mods\ and the log
  go there, never to `%APPDATA%\Factorio` nor to C:\Factorio, and the repository ignores them
  (2026-11-02, kovarex; before, they went to `run\`).
- **The reference** is the C++ FastDebug build's log, `C:\Factorio\factorio-current.log`; the
  converted game's is `C:\factorio-in-kpp\factorio-current.log`.
- **Stubs, a bring-up tool.** run.cmd compiles with `--keep-going --stub-missing`. Every function
  the code generator left out (it failed, or it is used and nothing defines it) becomes a stub that
  prints its qualified name and source line and aborts, so the game links and runs up to the first
  one it reaches. The flag is opt-in, only works with --keep-going, and is never a default; the
  compile still exits 1 and its errors stay in `kpp\run\build-errors.txt`; run.cmd prints the
  stub count and the error count at the top of each run. Nothing ships with it.
- **Inline C functions.** The import declares a C header's static inline functions but kpp
  compiles no C bodies, so `native/inline_c.c` takes the addresses of the ones the game calls
  (ws2tcpip.h's gai_strerrorW, versionhelpers.h's IsWindows8OrGreater) and clang emits them into
  factorio-native.lib with the headers' own bodies.

What the first runs found, each with its spec:

1. The link failed on one stub-free name, `ScriptRenderBase::operator bool() const`: a pure virtual
   conversion operator called directly, not through the vtable (an impure one would have run the
   base's body). Conversion operators dispatch like other virtual functions now
   (classes/virtual_conversion_operator). With that, on master b7d0ee8 plus this work, the game
   links with 192 stubs and 220 error lines.
2. `run.cmd --version` stopped in static initialization:
   `InputActionList.kpp:130: assertion failed: !InputActionList::allActionsSortedByAction.empty()`.
   The startup functions of globals ran in the order the code generator happened to reach them
   (per module, by name hash), not in definition order; editableActionsSortedByAction is built by
   a function that reads allActionsSortedByAction, defined just before it. They are now one
   llvm.global_ctors list in module 0, in definition order within a file, the files in the
   driver's order with the library first (design.md section 2; language/startup_in_definition_order).
3. Then the stub of `TimeStatisticsBuffer::generateProperties` (TimeStatistics.kpp:82), which
   `properties = generateProperties()` calls at startup: its definitions are explicit member
   specializations written through an alias of the instance, `template<> Vector<...>
   UpdateBuffer::generateProperties()`, which master's ef6f81c now attaches.
4. On master 0d842b2 (headline 162 with these, 143 stubs) the link missed WMI's
   CLSID_WbemLocator and IID_IWbemLocator and winerror.h's inline HRESULT_FROM_WIN32: run.cmd had
   its own copy of link.cmd's libraries (now both call `link-settings.cmd`), and native/inline_c.c
   emits HRESULT_FROM_WIN32 too.
5. Then the stub of StdoutWriteStream's constructor, built at startup for
   `StdoutWriteStream::instance`: `: FileWriteStream(stdout)` found no constructor, because the
   library's stdout was a `void*` and FileWriteStream takes a `FILE*`. stdin, stdout and stderr are
   `FILE*` now, FILE being the UCRT's own struct (interop/stdout_is_file_pointer; off Windows the C
   library's own, declared and not defined, as glibc's `struct _IO_FILE`: interop/c_file_*).

Found on the way, from the coordinator's list of layout asserts: Decorative's bit fields (`uint8_t`
and `bool` ones in one byte, MSVC's rule: one storage unit while the types have one size;
classes/bitfields_of_one_size_share_a_unit), and a silent layout bug of the C import: MS C's
anonymous member of a named type, `MONITORINFO;` inside MONITORINFOEXW, was read as a macro
statement and dropped, so the struct had 64 bytes instead of 104 and GetMonitorInfo would have
written past it (interop/c_anonymous_member_of_named_type). Inventory's `sizeof(Inventory) <= 40`
fails for another reason: the library's UniqueArray holds its count beside the pointer (16 bytes
where std::unique_ptr<T[]> has 8), which makes Inventory 48 (the converter thread's b0f3cb4 makes
UniqueArray one pointer).

6. **`factorio --version` runs** (master 42199d3, 122 stubs): "Version: 2.1.0 (build 85837, win64,
   full)", the binary and map versions, exit 0, as Main.cpp prints them.
7. `--dump-data` starts up into headless mode (system and memory info through WMI, "Audio is
   disabled") and crashes. The log said "Operating system: Windows 8 <running in compatibility
   mode>": the executable had no manifest. native/factorio.rc now gives it the game's manifest
   (fastbuild/win/Factorio.manifest) and icons as a resource (fbuild.bff's /MANIFEST:EMBED needs
   mt.exe, which the link does not see), and the log says Windows 10.
8. The game's crash handler then hung ("Generating symbolized stacktrace, please wait ..."). For
   bring-up, run.cmd links with `/DEBUG` (a PDB of the functions' names: the objects carry no
   debug information; incrementally since 10-30, docs/compile-speed.md, "The link in the edit loop") and native/crash_report.c, an unhandled-exception filter that prints the
   exception and the stack named from that PDB and ends the process; the game runs with
   `--no-crash-handler`. `run.cmd --no-build ...` runs the last build again.
9. What it showed: the crash handler itself died in `RtlCaptureContext`, because the import
   ignored winnt.h's `__declspec(align(16))` and StackWalker's local CONTEXT was aligned to 8
   (`__declspec(align(N))` is the struct's alignment now; interop/c_declspec_align). Underneath:
   `ModManager::addHistoryForFont`'s `prototypeHistory[FontBank::type][name]` calls
   PrototypesHistoryTemplate's const lookup `operator[](StringView) const`, which aborts with "No
   history for the given key: font", instead of the inserting `T& operator[](const String&)` that
   C++ chooses for the non-const object (the arguments rank the same, the implicit object parameter
   decides; language/non_const_member_overload_for_non_const_object; fixed by the templates
   thread's fa49d08).
10. Then the mod manager starts (its FeatureFlag lines are the C++ build's, word for word), and Lua
    aborted with "invalid index" in `LuaDefines::setKey<const String&>`: an explicit
    specialization of a static member function template, defined outside the class, was compiled
    with a `this` its callers never pass, so it read every argument one off (it is static now,
    like its template; templates/static_member_template_explicit_specialization). The crash
    report also catches abort() now (failed assertions, stubs, Lua's API checks) and prints the
    registers.
11. Then "Loading mod core 0.0.0 (data.lua)", and a crash in DataCheckers::checkModString reading
    a PropertyTree key: a constructor initializer naming a member of an anonymous union,
    ImmutableStringTemplate's `: longStr{nullptr, 0}`, was dropped without a word, and anonymous
    members were never initialised at all (classes/constructor_initializes_anonymous_union_member).
    Also: empty braces value-initialise a class with a default constructor instead of choosing its
    InitializerList constructor (`Vector<SavedSpecialItemReference> ... = {}` of a move-only
    class; language/empty_braces_value_initialise).
12. Then the data stage of every mod runs, core, base, elevated-rails, recycler, quality and
    space-age, at about the C++ build's pace (base's data.lua 1.3 s, space-age's 3.3 s), and
    base's data-updates.lua stops: `defines.prototypes.item` is nil. The game registers its
    prototype loaders from static members nothing reads (`bool FontBank::loaderRegistered =
    PrototypeLoader::registerPlainLoader(...)`), and the code generator defined a global only when
    some function used it. Every global built at startup is built now, read or not (design.md
    section 2; language/unused_globals_built_at_startup). Building them all reached initializers no
    function had used: InstanceLoader::registerLoader converts a captureless generic lambda to a
    function pointer (its `auto` parameters from the pointer's; templates/generic_lambda_as_function_pointer)
    and expands an empty pack among an aggregate's values.
13. **The data stage completes, and its checksums are the C++ build's**: core 1707682591, base
    2202500136, elevated-rails 1071712039, recycler 1024036986, quality 2731133133, space-age
    1163425580, the same lines as C:\Factorio\factorio-current.log. Prototype loading starts and
    stopped on CollisionMaskConnector's copy assertion: Map::emplace built a temporary pair and
    copied it into the node (the converter thread's 598d189 builds it in the node).
14. Then a crash in UtilityConstants' MathExpressions::Evaluator::verifyExpression:
    `thread_local EvaluatorParameters cache;` in getVariablesCache, a thread_local local without
    `static`, was an automatic local, and the reference the function returns dangled. It has thread
    storage now, one object and one guard per thread (language/thread_local_locals). A thread_local
    of a namespace or a class was one object shared by all threads, built on the main thread: it is
    thread-local storage now, built by each thread at its first use through a function every use
    calls first (C++'s thread_local wrapper; language/thread_local_globals). Neither is destroyed at
    a thread's exit yet.
15. Then the stub of PlatformBackdropCloud::parseCloudProjectionStyle, which passes a StringView to
    ssprintf's `...` on its error path (a game bug MSVC compiles): a class through C's `...` is
    passed as MSVC does, a copy, as an integer when it has 1, 2, 4 or 8 bytes, else by its address
    (interop/c_class_through_varargs).
16. Prototype loading completes (master 5af4055: 33 error lines, 24 stubs) and
    GlobalContext::assignPrototypeIDs crashed in CollisionMaskConnector's deferred resolver on
    garbage layer names. LambdaIDConnector::make<Callback> defines a local class, InnerResolver,
    with virtual functions: each instance is a class of its own, but their vtables (and typeinfo,
    thunks) were named after the class's printed name, the same for every Callback, so the linker
    kept one linkonce_odr vtable for all and every resolver ran one callback. The names now carry
    the number irTypeName gives a class whose printed name another shares
    (templates/local_class_of_template_instance_vtable; the old compiler printed "40 40 40").
17. Then assignPrototypeIDs crashed in an IDConnector resolver writing through a dead pointer. The
    code generator built some temporaries in a slot of their own and moved them bitwise into the
    object they initialise, which C++17 builds in place: anything that knows its own address broke
    (the library's Map, whose empty tree points at its own header; IDConnector, whose resolver
    points back at it). A temporary is now the parameter it is passed to, a call's result is built
    in the member or object it initialises (`: map(makeMap())`), and where kpp still builds one
    elsewhere a class with a copy or move constructor of its own (or in a member or base) is moved
    by its constructor and the temporary destroyed (classes/temporaries_of_self_referential_classes;
    the old compiler's program looped forever in the broken map). With that, prototype loading and
    ID assignment complete, and `--dump-data` stops at the stub of MplVector::forEach:
    GlobalContext::postPrototypesConstructedSetup's generic lambda has local aliases of its
    template parameter's members that the resolver does not substitute in the instance
    (templates/local_alias_in_generic_lambda_instance, pending, resolver).
18. With the templates thread's 2741fe7 for those aliases, RecipePrototype::addTrashRecursive
    followed every item's empty spoil result into a null prototype: a condition that declares a
    reference, `if (const IDConnector<ItemID>& spoilResultID = itemID->spoilResult)`, tested the
    reference's address, always true, not the object's operator bool
    (language/condition_declaration_of_reference). Then the prototype setup completes and prints
    "Prototype list checksum: 2335390327" (the C++ log's 486241314 includes test_mod; see 22).
19. Then heap corruption, exit 0xC0000374, which ends the process past the exception filters, so
    the crash report says nothing. kpp's `--clang-flags F` builds the game with AddressSanitizer:
    `set KPP_EXTRA=--clang-flags -fsanitize=address --lib -fsanitize=address` before run.cmd. The
    first such run stopped earlier, at the game's own "double value not in range for fixed point
    number: -nan" in EntityWithOwnerPrototype: `TinyVector(0, 0)` with `TinyVector(const double&
    dx, const double& dy)` bound the references to the ints themselves, and the constructor read
    4 bytes of int and 4 of garbage as each double. That was silent everywhere a `const double&`
    (or any const reference to a scalar of another type) was given an int; such a reference binds
    to a converted temporary now (language/scalar_reference_to_converted_temporary).
20. The second AddressSanitizer run named the corruption: a double free of the vectors of
    UnlockableRules::prepareRulesByDependency's `return buckets;`, an Array<Vector<const
    UnlockableRule*>, 317>. The implicit move copied the member array `T items[N]` bitwise and
    then destroyed the local's vectors. A member array is copied or moved element by element now,
    each element through its own constructor or assignment (classes/implicit_copy_of_array_member).
21. Then a stack overflow (the crash report now walks the stack from a thread of its own when the
    faulting thread has no stack left, and prints the image base for the map): RbTree::find calling
    itself for AmbientPool's `Map<const SpaceLocationID, const AmbientSound*>`. The tree converts a
    key of another type to `const K&` and looks it up again, and with a const K the deduced key type
    never counted as the same (the library compares the unqualified types now;
    library/map_with_const_key). Then a crash in TipsAndTricks::TriggerList<T>::registerTriggerSafe,
    whose `for (TriggerType* myTrigger : *this)` is in a class derived from Vector<T*> after a
    polymorphic base: Vector's begin() and end() were called on the object's address, not the
    Vector's, and the loop ran over the vtable (classes/range_for_over_base_after_polymorphic_base).
22. **`--dump-data` runs to the end**: "Factorio initialised", "Goodbye", exit 0, and
    script-output/data-raw-dump.json (32 MB). The C++ log loads the game's test_mod
    (C:\Factorio\tests\mods\test_mod_1.0.0), so run.cmd copies it into run\mods, and then every
    checksum is the C++ build's: the six mods', test_mod's 2960982019 and the prototype list's
    486241314. The Lua gate came next (master 097f296): `&luaO_nilobject_` after lobject.h's
    `extern` declaration was no constant (language/global_address_constant_after_extern_declaration).
23. The normal start (`run.cmd` with no arguments) opens the window and initialises Direct3D 11,
    and stopped at the stub of GraphicsInterfaceDX11::logDeviceInfo, left out for two reasons. A
    class defined in a lambda's body (createDriverDescription's unnamed union of the driver's
    version parts) was never indexed, so it had no definition: the resolver indexes the bodies of
    the lambdas in a function's statements now (language/anonymous_union_local_in_lambda). And
    IDirect3D9Ex, which it asks for the adapters' driver versions, was the import's C struct with
    an lpVtbl: d3d9.h declares its interfaces with DECLARE_INTERFACE_, not MIDL's guarded C
    structs, and native/generate_com.py reads those too now (IDirect3D9, IDirect3D9Ex).
24. Then the sounds, all 8,611 sprites and their mipmaps load (3.9 GB of atlases on the RTX 5080),
    the log says "Custom inputs active: 1" as the C++ one does, and loading the main menu's map
    stopped at the game's own "Unknown enum value: 5" in NoiseExpressionConstant.
    NoiseProgramBuilder::compileExpression keeps the iterator `try_emplace` returned while the
    expression's compile inserts its subexpressions into the same HashMap, which std::unordered_map
    allows (its iterators are its nodes); ours read the slot array freed when the table grew. A
    HashMap iterator reaches its entry through its node now, a guarantee stronger than C++'s,
    recorded in docs/stdlib-conformance.md (library/hash_map_iterator_after_growth). Also on the
    way: a lambda captured `surface` from the `if constexpr` branch its instance discards
    (FluidBox::findOtherUndergroundEnd<BlueprintSurface>;
    templates/lambda_capture_in_discarded_constexpr_branch).
25. Then loading the map's tiles failed Tile::setupLargeTileOnSameChunk's `chunk->position ==
    ChunkPosition(position)`: ChunkPosition(const TilePosition&)'s `position.x >>
    Dimensions::Chunk::sideBitShift` shifts an int32 by a uint32_t constant, and the code generator
    gave a shift's operands the usual arithmetic conversions, as `+` has them, so it was a logical
    shift of a uint32 and every negative tile coordinate made a chunk 134 million chunks away
    (silently, everywhere). A shift has its left operand's promoted type now
    (language/shift_by_unsigned_count).
26. The main menu's background is a menu simulation chosen at random, so runs differ from here on.
    One run's map failed to load with "Invalid bool loaded from input file" (a read before it took
    the wrong number of bytes; not found yet). For such errors, which the game catches and reports,
    `set KPP_TRACE_THROW=1` before run.cmd makes the crash report print the stack of every kpp throw
    as it is raised. Another run stopped at the game's "Already linked" in
    ActiveEntitiesList::makeActive: EntityAndIndex's reference member `UpdatableEntity& entity`,
    bound to an InfinityContainer (LogisticContainer first, then UpdatableEntity), held the
    container's own address, not its UpdatableEntity's (classes/reference_member_bound_to_derived_object).
    Then the map loads and closing its zip stream failed ThreadedBufferedReadStream's
    `assert(!this->worker.valid())`: the library's Future stayed valid after get(), where
    std::future releases its state (library/future_get_releases_state).
27. **"Factorio initialised"**: the main menu state, its background map loaded, and the first
    update of the menu simulation stops at the stub of EntityOrderHelpers::EntityOrderList::update
    (ActiveEntitiesOrder.kpp:75), the one function the headline still leaves out with an error
    (templates/fold_over_pack_with_pack_sized_parameter, the templates thread's).
28. **The menu maps, headless.** The main menu picks one of 19 menu simulations at random, so each
    is loaded on its own with the game's benchmark mode: `factorio.exe --no-crash-handler
    --benchmark data\base\menu-simulations\<map>.zip --benchmark-ticks 10` from
    C:\factorio-in-kpp\bin\x64, now bin\Debugx64 (seconds each). On the way to the first ones: a lambda's default
    arguments (language/lambda_default_argument), an implicit copy constructor that calls a base's
    own (classes/implicit_copy_calls_base_copy_constructor), closures copied and destroyed capture
    by capture (language/closure_copies_and_destroys_captures), and the IR made byte-identical
    across thread counts (tests/determinism.ps1 compares the headline's whole IR). 12 of 19 ran
    their ten updates on master c088f0d.
29. RailSegment's "found rail ... already connected to segment 3372" (train-junction, artillery,
    oil-refinery, uranium-processing): TrainManager::setup files every rail signal in railPlaceMap
    with `this->railPlaceMap[*connection.rail].add(railSignal)`, Targeter's `T* operator*() const`
    returns the rail by value, and Map's `operator[](const K&)` was passed that pointer as the key's
    address, so all signals went to one bogus entry and no saved segment ended at its signal
    (expressions/reference_bound_to_operator_prvalue). 17 of 19 ran.
30. A crash walking IntrusiveSet's tree in LogisticNetwork::updateLogisticRobot (big-defense,
    logistic-robots; also the 59 unit-test suites under RobotWithLogisticInterface::setup):
    `PendingRobotsSetHook& asPendingRobotsHook() { return *this; }` returned the robot's start, not
    the hook base at its offset, and unlinking it read the vtable as tree nodes
    (classes/base_reference_returned_from_this). Next to it, a member qualified with one of the two
    hook bases (one template, two tags) ran on the first (classes/qualified_member_of_template_base).
    All 19 ran their ten updates (master f366a3d).
31. After the ten updates the benchmark saves the map for its CRC, and 17 maps stopped at
    ElementUsageStatistics::save's "history size (460) exceeds max_size (300)": FlowStatistics'
    `smoothingTicks` is 150 with `template<> const uint32_t ElectricNetworkStatistics::smoothingTicks
    = 0;`, and that specialisation was every instance's definition, so the item statistics'
    histories were sized without smoothing (templates/static_member_explicit_specialization).
    **All 19 menu maps load, run their ten updates and save, exit 0** (master eb50c84). The build
    is the same from run to run since: 24 no-change rebuilds under load all leave every module
    unchanged, after `Widget* const*` and `const Widget**` stopped printing alike
    (templates/instances_differing_in_pointer_constness).

### dear imgui through a generated C interface (2026-10-29)

The game's debug tools (DebugTools.cpp, ImguiSDL.cpp, DebugInfoRenderer.cpp; 891 `ImGui::`
uses) are built on its copy of imgui 1.53, which is C++: namespace ImGui with overloads and
default arguments, structs with methods, the ImVector template, and structs imgui owns whose
fields the game reads and writes (ImGuiIO, ImGuiStyle, the draw lists). In the manner of cimgui,
`programs/factorio/native/generate_imgui.py` reads imgui.h and writes both sides of a thin C
interface:

- `native/imgui_c.cpp`: an extern "C" function for each of the 320 functions of namespace ImGui
  and for the 127 methods, constructors and destructors of the 17 structs kpp mirrors. Classes
  cross by pointer (an ImVec2 argument, a reference, an ImVec2 result through an out pointer); a
  variadic function (Text, TreeNode, ...) formats through imgui's va_list variant (LogText, which
  has none, formats first and passes "%s"). It also asserts the layouts the script computes: every
  mirrored struct's size and each field's offset, against imgui.h as clang compiles it.
- `overrides/added/src/Debug/ImGui.kpp`: imgui's types with imgui's names: the typedefs, enums and
  object-like macros (as constants), the structs with their fields in imgui's order, their methods
  and namespace ImGui with imgui's signatures and default arguments, each calling its C function
  (a variadic one is a template forwarding its pack to the C one); ImVec2, ImVec4, ImColor and
  ImVector are imgui's inline code written in kpp, and imgui_internal.h's ImVec2 operators are
  there too. static_asserts check the sizes. Only declared, as only pointers to them cross:
  ImDrawListSharedData, ImGuiContext, ImGuiStorage, ImGuiTextFilter, ImGuiTextBuffer and
  ImGuiOnceUponAFrame. The va_list variants are left out (kpp has no va_list).

The converter needs nothing beyond `imgui.h` in `overrides/expand-macros.txt`, for IM_COL32 at its
four uses. `native\build.cmd` builds the shim into factorio-native.lib, which link.cmd already
links with the game's imgui.lib. The check is convert.cmd's fourth smoke test:
`tests/imgui_smoke.kpp` runs three headless frames (font atlas, a window with text, widgets,
columns, a tree and draw-list primitives) and prints the draw data, style and io counters, and
`tests/imgui_smoke.cpp`, the same frames written in C++ against imgui.h, printed
`tests/imgui_smoke.expected`: the outputs are equal, down to the vertex and index checksums. On the
way, a char array initialised by a string literal stays empty (language/char_array_from_string_literal,
pending).

### glm through a port (2026-10-29)

glm is C++ header-only templates, so the part of it the game uses (vec2, vec3, vec4, mat4, the
component functions, translate, scale, rotate, ortho, inverse, value_ptr; 11 game files) is ported
to kpp instead of wrapped: `overrides/src/API/glm.kpp`, appended to the conversion of the game's
`API/glm.hpp`, specified in [glm.md](glm.md). Its rule is glm's results to the bit (the same
operations in the same order, and the C library's float functions for floats); convert.cmd's fifth
smoke test, `tests/glm_smoke.kpp`, prints vector, noise and matrix results in hex, equal to
`tests/glm_smoke.cpp` compiled against glm itself.

### Lua's internals through a C bridge (2026-10-29, gone with Lua's switch the same day)

The game's Lua is Lua 5.2 with Wube's changes (tables that keep their insertion order, a userdata's
pointer to the game object it binds, `factorioBindableObject`), compiled as C++, and 12 of the
game's files reach past its API into its internals: LuaBinder, LuaBindableObject, LuaValueSaver,
LuaValueLoader, LuaTableIterator, LuaRef, LuaHelper and others use `index2addr`, TValue, Table,
Node and Udata and lobject.h's macros (hvalue, uvalue, ttisnil, setobj2s, gkey, gval, ...). Lua stays
C for now (kpp\Lua is the game's C++ around it), so the internals are imported as C too:

- `programs/factorio/native/include/kpp_lua_internals.h` imports lobject.h, lstate.h, ltable.h,
  lgc.h and ltm.h. lobject.h's one C++ word, `class LuaBindableObject*` in Udata, is read as a
  struct pointer (the C import's struct is the game's class), and Node, which names itself without
  `struct`, gets its typedef first. It declares index2addr, which lua.lib has with C linkage. The
  converter imports it next to the API's headers for any of Lua's internal headers a file includes.
- Their function-like macros are expanded at their uses only in the files that include one of
  those headers, directly or through a converted header, as only those see them in C++
  (`included` lines in overrides/expand-macros.txt). An object-like macro that names a function-like
  one (`#define setobj2s setobj`) expands as that one.
- What lua.lib has under C++'s names (in the game's C++ build of Lua, LUAI_FUNC is a plain
  `extern`): luaH_getint gets a C function of its name that calls the C++ one through clang's asm
  label (`native/lua_internals.c`), luaT_typenames_ a linker alias there.

convert.cmd's sixth smoke test checks the bridge: `tests/lua_internals_smoke.kpp` prints the layout
(TValue 16 bytes, Udata 56 with factorioBindableObject at 40, Table 88, Node 56, lua_State 232) and
reads a real Lua state through it (a table's array part, its nodes in insertion order, luaH_getint,
a userdata's bound object), and its output equals `tests/lua_internals_smoke.cpp`'s, the same
against the game's Lua headers compiled as C++.

All of this went when Lua itself was converted (step 3 of the plan below): the game's code uses
Lua's types and macros as kpp code, and kpp_lua_internals.h, lua_internals.c, the `included` lines
and the internals smoke test are deleted. The record above stays for how the C side was bridged.

### Converting Lua: the plan (2026-10-29, done: the game runs on the converted Lua)

**What.** `libraries/Lua`: 59 files, 21,449 lines (lua.c and luac.c, the standalone interpreter
and compiler, left out as the game's build leaves them out). fbuild.bff compiles it as C++ (`/TP`)
with LUA_COMPAT_ALL and `override_printf.h` force-included, which sends the printf family to trio
so that numbers format the same on every platform.

**The game's changes** (C:\Factorio's history: 136 commits since the import of Lua 5.2.1 in 2012,
+2,902/-855 lines in 47 files):
- *Determinism.* lmathlib.c computes the math functions itself instead of calling libc (+738
  lines, for the same results on every platform; atan2 of NaN), float to int conversions without
  undefined behaviour, the bit library's tricks replaced, string.format of 64-bit integers, printf
  through trio.
- *Tables.* Iteration in insertion order (ltable.c), a flag field for recursion detection, integer
  keys looked up without a rehash, table constructors and SETLIST that size the array part right,
  large sequential tables saved and loaded correctly; userdata and tables point at the game object
  they bind (LuaBindableObject) instead of a `__self` field.
- *Mods kept in their sandbox.* load() takes no binary chunks and lundump.c checks bytecode
  (+298); the VM rejects manufactured SETLIST and FORLOOP uses; the debug library cannot mutate
  (debug.setupvalue not on C functions), debug.getinfo has an option 'p'; external libraries
  cannot be loaded and the unused io, os and coroutine parts are not exported.
- *Additions.* string.pack, packsize and unpack from Lua 5.4.6 (lstrlib.c, +473); API in lapi.c
  (+280) for the binder and its error messages ("bad argument #4 of 4", stack traces that stop at
  pCallWithStackTrace's frame); the collector stays blocked during __gc calls; 5.2.3's ephemeron fix.

**How.**
1. The converter reads `.cpp`/`.hpp`: it takes Lua's `.c` files as the C++ they are compiled as,
   with the library's define and force-included header, into `kpp\Lua\` beside LuaCPPUtilities.kpp
   (convert.cmd and the headline command already build kpp\Lua).
2. Converter work, from the trial below: macros that are member lists (`CommonHeader`,
   `TValuefields`, `ClosureHeader`) expanded in class bodies; macros that name types (`LUA_NUMBER`
   behind lua_Number, `l_noret`); string macros joined to literals (`LUA_QS`).
3. Until the converted Lua compiles almost clean on its own, the game keeps the import. Then the
   switch: `#include <Lua/...>` stops being an import (the converter's Lua rules go), the game's
   code calls the converted lua_*, luaH_* and TValue directly, and lua_internals.c,
   kpp_lua_internals.h, the `included` lines of expand-macros.txt and lua.lib in link.cmd are
   deleted. The Lua smoke test stays as a check of the converted layout against the C++ build's.
4. Lua's own formatting keeps trio (trio.lib stays linked): the converter's trio-to-CRT renames are
   for the game's code, and Lua's tostring and string.format must format as the C++ build does
   (saves, and multiplayer between the two builds).
5. Checks: a Lua script run by both builds with the same output (number formatting, pairs order,
   the math functions to the bit, string.pack), then the game's own Lua tests.

**What it costs, measured.** The trial (Lua's `.c` copied as `.cpp`, converted with today's
converter, built alone the headline's way): 564 error lines, with parse errors in 15 files. The
largest causes are the converter's: the member-list macros (about 200 lines: lua_State 115,
lua_TValue 17, the other GC objects) and the type macros (about 150: SemInfo's `lua_Number r` 81,
`nval` 35, conversions of what they leave unknown). So the switch in step 3 would add about 560 to
the headline today; after step 2, an estimated 100 to 150, compiler gaps in C-style code (unions
of GC objects, casts between them, exceptions as Lua's error mechanism). The game's side should not
change: it compiles against the import now.

**Step 2, where it stands** (2026-10-29). The trial is now `programs\factorio\lua-trial.cmd`: the
converter takes `libraries\Lua` itself (no copies), and the build is the headline's with trio's
headers added. 564 error lines to 48, one parse error left, and each of the 48 is a compiler gap
with a pending spec: a union's pointer member initialized from nullptr in a brace list
(luaO_nilobject_ and dummynode_, behind 36 lines; classes/union_pointer_member_from_brace_list),
C varargs read in a function defined in kpp (6; interop/c_varargs_definition), offsetof (4;
language/offsetof), sizeof of a string literal (LUAC_HEADERSIZE; language/sizeof_string_literal)
and `b < ((i >> 8) & 3)` parsed as template arguments (ldebug.c; language/less_than_parenthesized_shift).
The converter's part was C's macros as the preprocessor reads them (member lists, types, storage
words, aliases, statement arguments, constants over several lines), C's parenthesized declarator
names, assert where an expression stands, and file-local names the library has too (ltablib.c's
sort).

Later the same day the trial reached 0 error lines and no parse errors, once the five gaps had
landed (resolver: offsetof, sizeof of a literal, the parse; codegen: the union's brace list,
va_arg) and the converter kept the backslashes of a local macro's literals (llex.c's
currIsNewline) and the known macros' rewrites inside written-out macros (NILCONSTANT's LUA_TNIL).
The #if evaluator does C's arithmetic now, so luaconf.h is configured as the C++ build has it:
LUAI_BITSINT 32, LUAI_MAXSTACK 1000000, LUAI_UMEM size_t, and lopcodes.h's MAXARG_Bx
`(1<<SIZE_Bx)-1` (with `INT_MAX-20` read as INT_MAX, Lua had the 16-bit configuration and
compiled other bytecode). The compatibility check runs: tests\lua_compat.lua (number formatting
through trio, pairs in insertion order, the game's math functions to the bit, string.pack, bit32,
error messages, metatables, the __gc order) under the converted Lua must print
tests\lua_compat.expected, the same script's output under the game's lua.lib (tests\lua_compat.cpp,
the C++ twin). It passes since 2026-10-29: the converted Lua prints the C++ build's output byte
for byte. The last gap was codegen's: a global made from another global's address was no
constant once that global had been declared extern, and was initialized in file order
(language/global_address_constant_after_extern_declaration, fixed in 097f296; lapi.c's
NONVALIDVALUE had stayed null and lua_type read through it).

**Step 3, the switch, wired.** Once `lua-trial.cmd` prints "Lua compatibility: output as
expected", one commit switches the game from Lua as C to the converted Lua:
1. *Inputs.* The conversion takes the directory `C:\Factorio\libraries\Lua` instead of
   LuaCPPUtilities.hpp alone, with `--ext .cpp,.hpp,.h,.kpp,.c` (no other input has `.c` files):
   convert.cmd's two conversions, measure's, and the headline command in this document. The
   builds (headline, link.cmd, run.cmd) already take kpp\Lua. The converter's Lua rules for
   converting it stay: lua.c and luac.c left out, override_printf.h seen first, trio imported for
   Lua's files only, LUA_CORE, LUA_LIB and the file names luaconf.h tests defined.
2. *The game's includes.* The 25 files that include Lua's headers (lua.hpp 13, lapi.h 6, lua.h 5,
   lobject.h, ltable.h and lauxlib.h 4 each, lgc.h, lstate.h, luaconf.h, LuaCPPUtilities.hpp)
   then reach converted files, and those includes go as any converted header's do. The rule
   that made them imports goes (convert.cpp: `header.rfind("Lua/", 0)` and luaInternals), and
   knownMacros' LUA_T* numbers go too, since lua.h's constants are converted. The function-like
   macros the game uses (lua_pop, lua_tostring, hvalue, ttisnil, setobj, ...) come from the
   converted headers as every included header's do. overrides\expand-macros.txt loses its Lua
   lines: luaconf.h, lua.h, lauxlib.h and the seven `included` internals.
3. *native.* include\kpp_lua_internals.h and lua_internals.c are deleted, with build.cmd's
   lua_internals.obj: the game reaches Lua's internals as kpp code, under kpp names, so there is
   no C++ mangling left to bridge. link-settings.cmd drops lua.lib and keeps trio.lib.
4. *Tests.* convert.cmd's Lua internals smoke test is replaced by the compatibility check on
   kpp\Lua, the same tests\lua_compat.kpp built with the game's kpp\Lua; the old test checked the
   import's layout against the C++ build's and has nothing left to check, so
   lua_internals_smoke.* is deleted. lua-trial.cmd stays, as the check that Lua converts on its
   own.
5. *Errors.* Lua raises its errors as C++ exceptions (ldo.c's LUAI_THROW: `throw(c)` caught by
   `catch(...)`, as the C++ build compiles it). Today lua.lib's MSVC exceptions cross the converted
   game's frames. After the switch they are kpp exceptions through kpp frames, including the
   game's own calls of lua_error and luaL_error. The check covers pcall, error, xpcall and the
   messages.
6. *Measuring.* The headline and the link before and after, paired: kpp\Lua then holds Lua's own
   files too (37 in the trial), and the trial at 0 says they add no lines. The C++ build compiles with /fp:strict
   and win_fp_flags.hpp for determinism. The check compares the math functions, the formatting
   and a float loop bit for bit, and it is the gate for every later codegen change that touches
   floating point.
7. *Order.* lua-trial.cmd passes (it does since 2026-10-29), then the switch commit lands
   (converter, programs/factorio and this document, with the paired numbers), and factorio-in-kpp
   is re-converted (kpp\Lua gains Lua's sources). The game's own Lua tests come after, with the
   game running.

**Step 3, done** (2026-10-29). The switch is one commit, as wired above, with convert.cmd's
conversions taking a fresh kpp\ (an older conversion's files, such as the headers no file
includes any more, no longer linger there). Paired on 185a717, Lua imported against Lua converted:
the headline 4 -> 4, the same lines; the link's unresolved externals 5 -> 5; the build's input
4,097 files and 995,751 lines -> 4,134 and 1,013,119 (kpp\Lua's 37 converted files beside
LuaCPPUtilities.kpp); the import 68 headers -> 65. The game's `--dump-data` (run.cmd) exits 0
with the C++ build's checksums before and after: core 1707682591, base 2202500136, test_mod
2960982019, the prototype list 486241314. Its data stage, where the mods' Lua runs, reached the
checksums at 1.40 s instead of 2.41 s, one run each, not yet a measurement. The compatibility
check is convert.cmd's Lua smoke test now, on kpp\Lua.

### What the parse of the C++ does not see (2026-10-29)

The front end parses the game's C++ to convert it, with the #if branches the configuration drops
blanked. Since 2026-10-29 it also blanks, for the parse only, what is no C++ to it and what the
conversion writes differently (convert.cpp, blankForParse), and the converter writes each one's
replacement where it stood: the empty macros the converter drops (BEGIN_SUPPRESS_CONVERSIONS
before a definition, END_FORCE_OPTIMIZE, FAR in `(VOID FAR* FAR*)&buffer`, FORMAT_ATTR(4, 5)),
FORMAT_STRING( and its `)` around a parameter, and MSVC's structured exception handling. That took
the parse errors in the converted C++ from 20 to 4; those four are X-macro lists the parse cannot
read where they stand (a member initializer list built by CALL_ON_EVERY_STYLE_TYPE, an expression
built by CALL_ON_EVERY_INPUT_ACTION_TYPE_WITH_DATA, two by CALL_ON_EVERY_ID_TYPE), whose
expansions the converter writes all the same.

### Structured exception handling (2026-10-29)

kpp has exceptions (design.md 9: try/catch on Windows SEH underneath) but no SEH filters, so
`__try { A } __except (filter) { B }` becomes `try { A } catch (...) { B }` with the filter dropped
(a todo per use). A `catch (...)` catches kpp exceptions only (the try's filter looks for kpp's
exception code), not a crash in a C function, so the game's four uses get no protection from it:

- SystemUtil's thread naming raises the debugger's MS_VC_EXCEPTION only on Windows before 10 and
  only with a debugger attached, which takes the exception first: the dropped filter changes
  nothing there.
- The two calls into the D3D driver (createDeviceAndSwapChainExpectingCrash, dxgiSwapChainPresent
  in GraphicsInterfaceDX11) caught a driver crash to restart with the blit presentation model or
  ask the player to update the driver. A crashing driver now reaches the game's crash handler,
  which writes a minidump and shows the plain crash message.
- CrashHandler::createMinidumpAndTerminate threw to itself to get the exception pointers for its
  minidump: overrides/src/Util/CrashHandler.kpp writes the dump without an exception record and
  terminates as before.

### Standard input (2026-10-29)

kpp has no iostreams (design.md 4), and the game reads std::cin in one place: the Windows path of
InterruptibleStdioStream::read, the dedicated server's console, `std::getline(std::cin, result)`.
`overrides/src/Util/Streams/InterruptibleStdioStream.kpp` reads the line with the C library's
fgets on stdin instead, piece by piece up to its line break (left out, as getline leaves it); a
partial line at the end of the input counts, an empty one does not, as with getline. unblock()
still ends a pending read by putting an Enter key press into the console's input.

### GDI+ through a port of its classes (2026-10-29)

The game uses GDI+ in two places on Windows: GDIPlus.cpp saves screenshots (startup, the image
encoders, a Bitmap filled through LockBits and saved to a stream with an encoder's parameters) and
GDIPLoaderData.cpp loads a sprite (Bitmap::FromStream, LockBits) when the build does not use WIC.
gdiplus.h is C++: classes whose inline methods call GDI+'s flat interface, the C functions
gdiplus.dll exports. So, as glm, the part the game uses is ported:
`overrides/added/src/Graphics/GdiplusClasses.kpp` has gdiplus.h's Status, Rect, GdiplusStartupInput,
the pixel formats, BitmapData, ImageCodecInfo, the encoder parameters, EncoderQuality, Image and
Bitmap with their names, values and behaviour (an Image owns its GDI+ image and keeps the last
status that was not Ok), each method calling its flat function, declared there `extern "C"`
(gdiplus.lib is on link.cmd's line). The game includes GdiPlus.h inside its own namespace GDIPlus,
so the classes are GDIPlus::Gdiplus, where the game names them; the include itself is dropped as
any other. (The file is not Gdiplus.kpp: the conversion of GDIPlus.cpp is GDIPlus.kpp in the same
directory, the same name to Windows.)

The game's IStream implementation (WindowsWriteStream, which GDI+ writes the encoded image to)
compares the interface id it is asked for with `iid == __uuidof(IUnknown)`. C++ compares the ids'
values there (guiddef.h's operator==); in kpp a REFIID is a pointer, as in C and the COM classes,
so the converter writes `(memcmp(iid, &IID_IUnknown, sizeof(IID)) == 0)`, C's IsEqualIID, for an
id compared with `__uuidof`, and REFIID itself as `const IID*`.

convert.cmd's seventh smoke test checks the port: `tests/gdiplus_smoke.kpp` prints the structs'
layouts, starts GDI+, lists the encoders, writes a 3x2 bitmap through LockBits, saves it as PNG and
JPEG (with EncoderQuality) into memory streams, reads both back (the PNG's pixels), and loads a
stream that holds no image; its output equals `tests/gdiplus_smoke.cpp`'s, the same steps against
the SDK's gdiplus.h.

### StackWalker (2026-10-29)

The crash handler writes its stack traces with Jochen Kalmbach's StackWalker (BSD licence; the
game's copy in `libraries/StackWalker`, with Wube's ShowCallstacks, OnEntrySymbolized and
ShouldLogEntry), which the game's StackWalkerToStream derives from. It is C++ over DbgHelp and
ToolHelp, which it loads with LoadLibrary and GetProcAddress, so it is converted with the game, as
cxxopts is: convert.cmd, link.cmd and the headline command take `libraries/StackWalker` (into
`kpp/StackWalker`), and link.cmd no longer links the game's stack-walker.lib. What its conversion
needed:

- MSVC's C++ forms of the secure CRT functions, which take the destination as an array and its size
  from it (`strcat_s(szTemp, ".local")` through tchar.h's _tcscat_s, `_snprintf_s(buffer, count,
  format, ...)`): `overrides/added/StackWalker/MsvcSecureCrt.kpp` has them as templates over the C
  forms the import declares.
- The narrow names of the Windows functions it calls by their generic ones (GetModuleFileName,
  GetFileAttributes, GetEnvironmentVariable) and tchar.h's _tcscat_s, in the converter's table.
- A `#define` among a class's members (`#define MAX_MODULE_NAME32 255` in StackWalkerInternal)
  becomes a `static constexpr` member of the class, where it was a data member of each object.

Its last line went with 1806a0d: USED_CONTEXT_FLAGS is CONTEXT_FULL, which the import writes
before the constants it is made of (language/auto_global_from_later_global). `(HANDLE) -1` is
written `(HANDLE)(-1)` by the converter (a subtraction from HANDLE to kpp, which codegen turned into
IR clang rejected, losing a whole module at link time; language/c_style_cast_of_negative_number).

### UnitTest++ (2026-10-29)

The game's tests (`C:\Factorio\tests`) are written in UnitTest++, Wube's copy in
`libraries/UnitTest++` (suites with modpacks and dependencies, desync detection runs, a deferred
XML reporter). It is converted with the tests, as cxxopts and StackWalker are with the game:
convert.cmd's whole conversion, the one with the tests, takes `libraries/UnitTest++` (into
`kpp/UnitTest++`), without its Posix directory, which the Windows build leaves out. Its macros
(SUITE, TEST, TEST_FIXTURE, CHECK, CHECK_EQUAL, CHECK_CLOSE, ...) expand in the tests from its
converted headers, as any converted header's macros do, and its classes (Test, TestList,
TestDetails, TestReporter, TestRunner, ...) are converted ones. The headline's conversion does not
take it: no game file uses it.

What it needed besides: a line inside a block comment is no directive (TestSpellcheck.cpp
comments out a test body with its `#ifdef WIN32` ... `#endif*/`); `using std::ostream;` goes and
the file's uses become the library's OutStream, a new base of the library's output streams
(XmlTestReporter writes its report to the stream it is given); WString::insert, setTerminate and
throw_with_nested in the library; crtdbg.h's report settings as they are without _DEBUG.

The check macros as calls (2026-11-02). CHECK, CHECK_EQUAL and the rest all expand to
CHECK_INTERNAL, which wrote a try and three catches out at each of the tests' checks. The converter
now gives CHECK_INTERNAL a definition of its own (convert.cpp's replacedMacroBodies): one call of
UnitTest::checkInternal (overrides/added/UnitTest++/CheckInternal.kpp), which has the try and the
catches once. The condition is a lambda the call evaluates inside its try, and the check's id is
another, written only when the check fails, as the macro evaluates them. The location stays the
use's, the expression text stays the macro's `#value`, and an exception is caught as UnitTest++
catches it. 50,113 checks without an id call the overload without one, and 2,721 `*_SIGNED` ones pass
it. The macros' padding (the spaces before the continuation backslashes) is gone from every
expansion. Measured on factorio-test (tests.cmd's build alone, the same kpp, clean, two rounds
alternating; before is C:\Factorio 4c178a5b915 converted by kpp dd480a7c, after by the same with
this and the five converter changes after it, the type names, the imports and the cleanups among
them, which change little of the IR):
- IR: 1,685 MB to 1,181 MB. The converted tests' text went from 210 MB to 35 MB.
- clang: 10.4-11.4 s to 6.5-6.6 s. The link: 4.9-5.9 s to 4.4-4.6 s.
- Code generation: 13.1 s to 14.9 s, because the functions went from 325,409 to 508,654 (each
  check's lambda and its call's thunk).
- The whole build: 32.3-41.2 s to 28.8-30.4 s.
- factorio-test.exe: 229 MB to 136 MB.
- The game's IR is unchanged (559 MB). The 9,501 tests' CRCs are the same.

The tests package, measured with the game and its tests converted together and built the
headline's way (CommonUtil, Agui, cxxopts, StackWalker, Lua, UnitTest++, src and tests), paired on
12a7ee2: 213 error lines with 204 in the tests without UnitTest++ -> 155 with 137 in the tests
(most of the templates thread's 218 were UnitTest++ not being there). With it, the tests' lines are
about their own code, the test bodies the macros now expand into.

### The unit tests (2026-10-29, evening)

`programs\factorio\tests.cmd` builds the tests from convert.cmd's whole conversion (the directory
given, or FACTORIO_IN_KPP's) as run.cmd builds the game: link-settings.cmd's libraries,
`--keep-going --stub-missing` (a function the code generator left out aborts when a test reaches
it) and the crash report, into kpp\tests-run\factorio-test.exe. It runs them from a write directory
of its own (kpp\tests-run\run, through `--config` and `--write-data`; never %APPDATA%) and reads the
game's data and the tests' saves, images and mods from C:\Factorio, read only, as the C++ build's
factorio-test.exe does. That binary, run the same way (`tests.cmd --baseline`, into
kpp\tests-baseline): `Success: 9006 tests passed`, in 273 s.

A run of everything stops at the first stub or failed assertion it reaches, so the converted tests
are measured one suite per process. `python programs\factorio\suites.py [EXE] [OUT]` runs each
`SUITE(Name)` of C:\Factorio\tests as `factorio-test.exe --suite Name`, 12 at a time, each in a write
directory of its own and for at most 600 s, and keeps each suite's output (OUT\logs\<suite>.txt)
and a line per suite (OUT\suites.tsv: exit code, the runner's test and failure counts, the stub that
stopped it). `python programs\factorio\crashes.py [OUT\logs]` then tallies what stopped the suites
that never print their summary line: the failed assertion, the stub, or the function a crash
happened in and its caller (the frames after the exception's dispatch: the game's handler turns an
access violation into abort(), and a function the linker folded with identical ones, like
`ID<AchievementPrototype, uint16>::operator bool()`, says little alone).

A test of what kpp replaces by design is left out of the conversion rather than left to stop its
suite at a stub: `programs\factorio\overrides\left-out-tests.txt` lists them, one per line as
`Suite/Test: why`, and the converter writes a comment saying why in place of the test's block (it
reports an entry that matches no test). The first: MapDeserialiser/SaveLoadStdVariant, the
serialiser's save and load of generic std::variants, which typed unions replace (design.md 8.5).
Besides, an iterator type's `X::value_type` (and `reference`, `pointer`, `difference_type`,
`iterator_category`) is converted to `IteratorTraits<X>::value_type`, since a Vector's iterator is a
pointer (CreatableEntityTypeIterator's `ListIterator::value_type`).

The tally on ded1074 (convert.cmd's whole conversion, tests.cmd, suites.py, crashes.py): of 554
suites, 428 get to their summary line, with 3742 tests of which 3557 pass and 185 fail; 126 stop.
The build has 35 stubs and 33 error lines. What stops the 126:

| Suites | What | Cause |
|---|---|---|
| 59 | a fault in IntrusiveSet's Hook::unlink, under RobotWithLogisticInterface::setup (a construction robot spawned) | not found yet |
| 32 | a fault in Targeters (addTargeter, clear, hasTargeterWithType, notifyUndoActionsOfEntityDestroyed) | not found yet |
| 14 | a stub, each a different one | functions the code generator leaves out |
| 1 | assertion PumpRailConnector.kpp:526 `targetsBySearch[i] == targets[i]` | not looked at |
| 20 | other faults, aborts and timeouts, one to six suites each | not looked at |

The tallies before: the first, before dbd1c9b's signed shift, had 291 suites stop at one assertion
(BoundingBox.kpp:719). The one on 5eb7aeb had 321 suites finish (2095 of 2180 tests passing); of
the 233 that stopped, 90 did at GenericTargetable.kpp:90 (`this->first->target == this`, a widget's
or ManualCrafter's destructor finding a dead targeter in its list), gone since, most likely with
9f904ce (closures copy, move and destroy their captures; a targeter captured by value was moved
into a Function bit by bit, its old place left in the list), and 62 under
UpgradableEntity::getUpgradeTargetWithFallback (52 faults, 10 at PrototypeList.kpp:89 with the
IDs it gave), a union's own constructor dropping its member initializer, fixed in 3f280db.

#### The failing tests

In the suites that finish, the tests that fail: `python programs\factorio\failures.py [OUT\logs]`
lists each failed check (suite, test, file:line, message) and counts the messages. On ded1074 there
were 185 failed checks; on 4f2556b 137, after ea83927's npos (the game's `Math::min(input.find(separator),
input.size())` was -1, a huge offset: every localised text came out followed by its own suffixes).
Of those 137, three compiler bugs made 88, found by printing each save and load of the converted
code in a scratch tree, and fixed since: InventoryHighlights' `static Type const types[];` came out
empty, so its save wrote no entry and the multiplayer harness's map download misread the controllers
(44, 4833a45); an explicit instantiation never initialized its static members, the Lua template
bindings' metamethod registration (30, f44fad6); `\u` and octal escapes, Lua's `"\033Lua"` signature among them
(14, f366a3d).

On bb197ad 95 failed checks were left; their causes, each a pending spec when found, were: a reference
bound through the wrong conversion function (RailBuilder's signals, 23), a range-for's class-type
loop variable left the element's bytes (`for (std::string name : {"stone-wall", ...})`, 13, and the
TestSelector, CircleIterator and Ghost ones), a requires-expression in a generic lambda always false
(SpriteBank's icon types, about 20), the const operator[] taken on a reference member in a const
member function (MapGenerator's hidden tiles, 9), `super::operator==` over a defaulted <=> (InsertPlan,
8). All fixed by 327e0dd.

On 327e0dd 13 checks failed and 16 suites stopped. The causes found since, each a pending spec
first, fixed by 9e9ab71: the address of an overloaded member among several candidates (RemoveCables,
3), a forwarding constructor beside an explicit copy one (PropertyTree), candidates through one
conversion function ranked by the conversion after it (LuaForce), a typed union's triviality taken
without its alternatives (an Optional<AIState> never destroyed its Targeter: Achievements,
SegmentedUnit, LuaSegmentedUnit, LuaEventFilters, Simulations stopped in Targeters), a `return` in a
destructor skipping its members and bases (CargoBayResizeHelper's Targeter, SpaceMapGui's widgets:
CargoBay, SpacePlatform, SpaceMap, BrowseHistory, AudioGui). The two that stopped many suites were
found with an instrumented conversion: a registry of live Targeters and a stack trace for each one
added from a stack address, matched with the dangling list item at the crash.

On 9e9ab71 7 checks failed and 6 suites stopped; fixed since (by 62acb96): a const reference bound
to a bit-field (Tree, and LuaEntity's neighbour connections, whose `first` is a bit-field too), a
structured binding of a reference member (BuildabilityChecks), a static_cast to a reference through
a conversion function (TrainPriorities), the map deserialiser's key copies (stdlib, aa38d77).

Fixed between 62acb96 and e4c218a: an rvalue reference bound to the lvalue a conversion function
returns (`push_back(lowercaseString)` moved the String out: the server's name in the multiplayer
player list, interrupt names, so TrainGui's two interrupts synced into one), a conditional of a String
and a const char* (LuaInventory), a throwing constructor's built parts (LuaBlueprint), a lambda's
`caller` default argument (the two CallerExpr stubs). suites.py also found the two suites declared
`SUITE (Name)`, with a space (Movement, TestUtil: 23 tests).

The tally on e4c218a: of 556 suites (the C++ build's 549, and 7 that run no tests in either), 555 get
to their summary line, with 8998 tests, all passing. The C++ build runs 9006: the 5 of
LatencyInputFixture, which stops (a declaration that is a statement's whole body is not a block of its
own: pending spec language/declaration_as_statement_body_has_own_block, the codegen thread; its 5 tests
pass with braces around TargeterBase::save's branches), and the 3 left out by left-out-tests.txt. The
build has 1 error line and 1 stub, a closure with a brace init-capture of a UniquePtr taken as
copyable (pending spec templates/brace_init_capture_keeps_closure_move_only, the resolver thread).

### The release build (2026-10-30)

`kpp --release` (config::debug false, the modules compiled as ThinLTO bitcode) had built the game
but never run it: the executable answered its own command line with "Error opening '--benchmark'."
That is opus_compare.c's main (opus's comparison tool, `fprintf(stderr,"Error opening '%s'.\n",
_argv[1])`), whose object is in the game's opus.lib. The game defines wmain only. Left to infer the
entry, lld-link said "found both wmain and main; using latter" when the program's objects were
bitcode, took the archive's main and with it mainCRTStartup; the debug build's COFF objects let it
infer wmainCRTStartup. Since the fix, kpp's driver names the entry itself when the program defines
wmain and no main (`-Wl,/ENTRY:wmainCRTStartup`, main.cpp linkFlags).

The release game then runs: `--version` prints the C++ build's version lines, and the train junction
menu map runs. The build: codegen 9.5 s, 732 MB of IR in 64 modules, clang 3.8 s (62 of 64 modules
from the cache) and the ThinLTO link 156 s, the machine shared; the executable is 69,109,248 bytes
(with --stub-missing and the crash report's /DEBUG link, as run.cmd links it). Its debug build, for
comparison: codegen 6.8 s, clang -O0 4.7 s, link 5.7 s.

No current C++ release build is on disk: C:\Factorio\bin\Releasex64vs2022\factorio-run.exe is Factorio
2.0.67 (build 83883, 2025-09-07), older than the source the conversion reads (2.1.0, build 85837), and
it stops at startup on the current C:\Factorio\data. The current C++ build is the debug one
(bin\Debugx64vs2022\factorio-run.exe, 2026-10-23, 2.1.0 build 85837), run with `--config` on a scratch
config whose write-data is outside C:\Factorio. Paired runs, interleaved, `--benchmark
menu-simulation-train-junction.zip --benchmark-ticks 600` (the same map file, the same mods: core, base
and the three Space Age ones; prototype list checksum 2335390327 in all three):

| Round | kpp debug (-O0) | C++ debug | kpp release (ThinLTO -O2) |
|---|---|---|---|
| 1 | 439.4 ms (avg 0.732 ms) | 729.6 ms (avg 1.216 ms) | 282.5 ms (avg 0.471 ms) |
| 2 | 433.8 ms (avg 0.723 ms) | 731.9 ms (avg 1.220 ms) | 258.4 ms (avg 0.431 ms) |
| 3 | 401.4 ms (avg 0.669 ms) | 767.3 ms (avg 1.279 ms) | 258.7 ms (avg 0.431 ms) |

None of the columns is a release number, and the two debug ones are not like for like. C++ debug is
the game's Debug configuration (fbuild.bff's BuildDebug): /Od, no optimisation, and the debug
runtime /MTd, so MSVC's library runs with _ITERATOR_DEBUG_LEVEL 2 (checked iterators, container
debugging) and the debug heap. kpp debug is -O0 with config::debug's asserts, and kpp's containers
check nothing (Vector's operator[] indexes unchecked). Both kpp builds come from one conversion,
which reads the game as FastDebug (_DEBUG, DEBUG, LUA_USE_APICHECK: the game's debug-only code is in
all three columns), and kpp release turns off only the asserts. All three end with the same checksum
of the game's complete-mode save, 3172640117 after 600 ticks (2920833374 after 1, 2982388606 right
after the load). Two differences from the C++ build had to go first, found by diffing the saves
`--add-tags` writes: a std container's size() sent to a serialiser (`output <<
this->tagsByTagNumber.size()`, 4 bytes in kpp where C++ writes a size_t: the converter writes
`size_t(...)` there since c97380f), and quiet_NaN() as 0.0 / 0.0, the processor's negative NaN in a
debug build (Train::lastSpeed; the library now builds it from its bits).

### The menu simulations against the C++ build (2026-10-30)

Every menu simulation the game ships, 45 maps (base 19, space-age 23, elevated-rails 3), ran
`--benchmark MAP --benchmark-ticks 600` in the kpp release build and in the C++ Debug build above,
and the checksums they print at the end were compared. 40 matched. Five did not: brutal-defeat,
lab, mining-defense, nauvis-biolab and nauvis-rocket-factory. All five matched right after the
load, and every run of a map gave the same checksum in either build.

The method for a map that differs: bisect the tick count with --benchmark. Then both builds run a
copy of the map to that map tick with `--load-game COPY --until-tick T`, which saves the map back
to COPY. Unlike --benchmark, until-tick leaves entity updates paused, so a scratch mod in both
write directories unpauses them (`script.on_configuration_changed(function() game.tick_paused =
false end)`). The C++ build then tags both saves (`--add-tags`) and the two uncompressed level files
are compared; the zips themselves differ even for the same state, because the compression does.

The checksums first differ after 45 ticks (lab), 15 (mining-defense), 82 (nauvis-biolab), 91
(nauvis-rocket-factory) and 103 (brutal-defeat). In the first four the two saves differ in one byte:
a tree's TreeData, `uint8_t color : 4; uint8_t greyProgress : 4;`. In lab the byte was 0x12 before
the tick, C++ wrote 0x22 and kpp 0x13. In nauvis-biolab 0x45 became 0x55 against 0x46, in
nauvis-rocket-factory 0x05 became 0x15 against 0x06, and in mining-defense 0x06 became 0x16 against
0x07 (which the C++ loader wraps to color 0). The code is Tree::damageByPollution's
`this->treeData.greyProgress++`: kpp's code generator incremented the field's storage unit
unshifted, so the tree's color changed instead of its grey progress. In brutal-defeat many trees
change in that one tick (an explosion), and the differing grey progress takes the map's random
generators and more trees apart within it (44 differing ranges). Spec
language/bit_field_increment_and_decrement; the codegen thread fixed it in 4628d243, together with a
bit-field named without `this->`, which was read and written as its whole unit. On master since
then all 45 maps end 600 ticks with the C++ build's checksums in the release build (a scratch patch
of the increment had shown the same before).

`python -I programs\factorio\menu-checksums.py GAME_DIR` repeats the comparison for a build laid out
as run.cmd lays it out: it runs the 45 maps and compares with the C++ build's checksums that
menu-checksums.txt keeps, together with the C++ run's prototype list checksum, so that a run with
other mods reads as not comparable rather than different. `--baseline` measures the C++ build again
(6 minutes); the release game's check takes 83 s.

### A new Factorio source, and checking against an older one (2026-10-30)

At 12:12 C:\Factorio moved from d0495ebfd8a (2026-04-21) to df1c9d1cd3c (2026-10-30), 2,008
commits and 2,786 changed files under src, tests and the converted libraries, and at 12:30 to
4c178a5b915 (3 more files). The conversion's source is never pinned: it is C:\Factorio's HEAD,
moving with each of kovarex's pulls, and every factorio-in-kpp commit message and measurement names
the converted commit. Converted as it is, the full src build has 4,203 headline errors
instead of 0: about 3,400 are NamedBool's new `using Enum::True;` (spec
classes/using_declaration_of_member_enumerator, pending), 328 `std::atomic_int64_t` (the converter
maps the fixed-width atomic names since eaad3565), the rest still to be sorted. The C++ Debug
exe and menu-checksums.txt are of the old source until a C++ build of the new one exists.

A snapshot is for checking a change against an older source (the one the committed conversion,
the C++ Debug exe and the menu checksums are of), never for converting the current one.
A change made meanwhile is checked against the old source from a snapshot: every script that reads
the Factorio tree (convert.cmd, tests.cmd, run.cmd, link-settings.cmd, native\build.cmd, suites.py,
menu-checksums.py) takes it from `FACTORIO` (C:\Factorio unless set), and run.cmd builds into
`GAME` (C:\factorio-in-kpp unless set). The prebuilt libraries and executables (vs2022\, bin\)
stay C:\Factorio's: those were still April's. What it takes:

    git -C C:\Factorio archive d0495ebfd8a src tests libraries | tar -x -C SNAP
    rem src\Info\BuildVersion.hpp is generated, not in git: BUILD_VERSION 85837, VERSION_STRING "2.1.0"
    git -C C:\fik-convert archive d9080751 data | tar -x -C SNAP   (the committed resources: the old data)
    set FACTORIO=SNAP
    convert.cmd C:\fik-convert\kpp   then   tests.cmd C:\fik-convert\kpp, suites.py, ...
    set GAME=C:\fik-convert   run.cmd --version   then   menu-checksums.py C:\fik-convert

The shared one is C:\kpp-sandbox\scratch\convert\d0495 (read only: tests.cmd, suites.py and the
menu maps write into the conversion's and the game's directories, not into it). Its data is a copy,
not a junction: the game resolves a junction, and `read-data/../tests`, where the tests read their
saves and test mods, would then be the tests next to the junction's target. The menu maps compare
only in a game directory without run.cmd's test_mod (other prototypes: "not comparable").

The stdlib C-declaration cleanup (104467d3) was checked so: headline 0, the seven smoke tests,
9,005 of 9,005 tests in 556 suites, all 45 menu maps the C++ checksums. The same tally with master's
stdlib stopped PlanetGeneration in 1 of its 6 runs, and with the cleanup 1 of 15: a deferred async's
function taken by two threads at once (fixed, spec library/shared_future_deferred_runs_once_across_threads).

### Replay against C++ (2026-10-31)

Gameplay without a human: one build records a game, the other replays it. A map made with
`--create SAVE --enable-replay true` records every input action, and the game itself adds a
CheckCRCHeuristic action every 60 ticks with a checksum of a part of the map state (players,
entities by heuristic, electric networks: HeuristicCrcGenerator). The first autosave holds the
replay. `--run-replay SAVE` runs it headless and fails with "Map desynchronisation: tick N" when its
own checksum differs from the recorded one. The C++ build replaying its own recording is the
control.

Recording drove a game window with messages posted to it (WM_KEYDOWN, mouse buttons), which works
behind a locked screen, captured with PrintWindow. Under the lock screen, mouse hover and
hold-to-mine fail, because the lock screen is the window under the cursor and SDL sees the mouse
leave. Typed text fails too: SDL3 drops WM_CHAR without keyboard focus, so there is no console.
Clicks (GUI, building) and keys work. Once the display sleeps, the window shows no new frames and
posted keys no longer dismissed the welcome tooltip, which pauses single player. A fuller session,
with mining and console commands, waits for an unlocked PC. The tools are in
C:\kpp-sandbox\scratch\codegen\replay: drive.ps1, record.ps1 ROOT OUT, and poke.exe EXE SYMBOL args.
poke.exe starts the game suspended and sets a bool global found through the PDB:
GlobalContext::dumpHeuristicEveryTick writes each tick's heuristic state as a file, and with
dumpKeepCount only the last one stays, which gives a replay's length.

The first replay, of a C++ Debug recording in the kpp build of 4c178a5b915, failed at the first
check, crcTick 59. `--until-tick` saves of the same map were byte-identical in both builds at
ticks 1, 30 and 59, but they have no connected player. The per-tick heuristic dumps differed from
tick 0 by 4 bytes, in the player's `<custom-gui-mod-owners>`: CustomGui::save writes a std::set's
size(), a size_t, while kpp's Set::size() is an int. The converter now writes such a size() as
size_t (8d7be404). Other unwrapped `output << X.size()` writes in the game are of its own
containers (BlueprintEntities, CompactDeque, IntrusiveSet: uint32_t; SmallVector, UndoItemStack:
size_t), which have the same width in both builds.

With that one site fixed, a C++ Debug recording of 18,001 ticks (walking, the technology screen, the
inventory, one entity built) replays in the kpp build with exit 0. A kpp recording of 18,002 ticks
(walking) replays with exit 0 in both C++ Debug exes of 2.1.25, the first one and H's final one.
Each run passes about 300 heuristic checks.

### Converting the C libraries (2026-10-31)

**From source first.** factorio-in-kpp's build.kpp builds the 18 C and C++ libraries the game links.
They come from `libraries\` with clang-cl, each with fbuild.bff's sources, defines and include
directories (factorio-in-kpp a6cef7d1). No .lib file and no Factorio checkout is needed. On a clean
clone, debug and release both match C++ on the 45 menu maps, and the unit tests pass 9,501/9,501.

A cold build takes 35.6 s (debug) and 85.2 s (release); the 18 libraries are about 20 s of either. A
debug rebuild after no change takes 1.8 s with the compile server, 1.9 s after touching one zlib file.

**Then into kpp** (kovarex: "we should start converting them to kpp"), one library at a time:
1. crc32fast, ogg, zlib, trio;
2. zstd, minizip, glad, stb, fontstash;
3. opus, opusfile, vorbis, sdl-mixer;
4. imgui, re2, open-vcdiff: their kpp-native C shims go;
5. curl, then SDL.

A converted library replaces its `cLibrary` in build.kpp only when three things hold:
- its differential harness writes byte-identical output, built once with the C library and once
  converted with it (the same driver source both times, inputs from the game's data: 4,539 .ogg,
  8,971 .png, 35 fonts);
- the unit tests still pass 9,501/9,501;
- the 45 menu maps still match C++.

`programs/factorio/harness.cmd NAME` runs a harness. Its driver is `harness/NAME.cpp`, and its inputs are the
files `harness/NAME.inputs` names in the checkout.

**crc32fast is converted** (C++, so no C mode needed). Its harness runs all 11 CRC functions over
every length and alignment and over the 18,317 files of data\ and tests\: 23,774 lines,
byte-identical. With it converted (a root in convert.cmd, resources.cmd, tests.cmd and build.kpp's
`game()`; no `cLibrary`), the game calls the converted `crc32_fast` directly. kpp-native's
crc32fast_c.cpp and the hand-written part of Util/Crc are gone. The unit tests pass 9,501/9,501, and
the 45 menu maps match in debug and release.

**C is new to the converter.** Factorio compiles Lua as C++ (/TP), so everything converted so far
was C++. Each library's .c files compiled as C++ (clang-cl /TP, the library's flags) measure the
distance:

| Library | .c files compiled as C++ | Errors |
|---|---|---|
| zstd, opus, opusfile, glad | 0 of 171 fail | 0 |
| zlib | 1 of 15 fail | 3 |
| trio | 2 of 4 fail | 8 |
| ogg | 2 of 2 fail | 12 |
| minizip | 4 of 8 fail | 18 |
| sdl-mixer | 5 of 8 fail | 11 |
| vorbis | 20 of 22 fail | 362 |
| curl | 79 of 188 fail | 752 |
| SDL | 53 of 230 fail | 1,311 |

The rules behind those errors are `programs/factorio/tests/convert_c/rules.c`: void* to T*, ints
to enums, narrowing in initializers, C++ keywords as names, `register`, tentative definitions,
designated initializers and compound literals as C has them, struct tags and nested structs at file
scope, `sizeof('a')` 4, `int f()`, `char s[3] = "xyz"`, `_Bool`, goto past an initialization,
anonymous members, a dropped const. convert.cmd converts the file as C and runs it, and its output
must be the C build's (`tests/convert_c.expected`). The check stays pending until the C mode has all
of them.

**The converter's C mode** (`kpp --convert --c-sources`, 2026-11-01) takes its inputs as C. The
rules come as the libraries need them; ogg needed three:
- C++'s keywords that C does not have are names: they lex as identifiers and are written with `_`
  (`class_`).
- A void* converted to an object pointer gets the cast kpp needs (`(unsigned char*)malloc(n)`). The
  types come from the declarations: variables, parameters, members, typedefs and functions'
  results. A C library function that returns void* (malloc, realloc, memchr...) is known by name,
  also through a header's name macro (ogg's `#define _ogg_malloc malloc`).
- Every function a C file defines without `static` gets `extern "C"`. The C code that calls it by
  its C name links to it: vorbis, opusfile and sdl-mixer call ogg's functions. `main` keeps kpp's
  linkage (2026-11-29): the program's entry calls it, and kpp has no `extern "C"` main.
- C's math functions keep C's meaning (2026-11-29). A call stays bare (C's function, through the
  math.h import), and each argument of a double parameter that is not a double already gets
  `(double)`, as C converts it: `sqrt((double)(dx*dx + dy*dy))`. kpp's library has C++'s float
  overloads besides: std::sqrt's, and clib's acos, fma, fdim, scalbn... beside C's functions, where a
  bare call finds them. A float argument would take them: a float result, rounded where C's is a
  double, or a float's range (scalbn of a float to 2^200 is infinite). Until then the C mode wrote
  `std::sqrt(x)`: stb_truetype's `(float)(sqrt(a) + sqrt(b) + sqrt(c))` summed floats, and its
  `acos(-sqrt(-27/p3) * q / 2)` took float sqrt and acos, where fontstash.cpp's C++ build on Windows
  has only the double functions (`<math.h>` has no C++ overloads since Visual Studio 2015, `<cmath>`
  does). The game's fonts have no cubic curves and the game calls no stbtt_GetGlyphSDF, so neither ran.
  The converted file's own calls are typed by their declarations (a double argument stays as it is);
  in a macro's expansion (STBTT_sqrt, vorbis's toBARK) the argument is judged by its text, and only a
  cast to double, a double literal or a math call that returns a double stays. A macro named like a
  math function (vorbis's os.h makes rint `floor((x)+0.5f)` on Windows) takes its argument as it is.
  Test: `compiler/tests/cppinput/c_math_functions_take_doubles.c`.
- A library's fallback is a decision (2026-11-29). A `#define X` in an #if group taken only while X is
  undefined (after `#ifndef X`, `!defined(X)` anywhere in an #if or #elif, an #elif or #else after
  `defined(X)`, at any depth) is a fallback: the C build takes it only where no header it reads, a C
  runtime's too, has defined X first. The converter reads no C runtime header, so it took every one. Two
  of them no C build takes: vorbis's os.h `#ifndef M_PI` `#define M_PI (3.1415926536f)`, a float where
  math.h's is a double, and trio's `#if defined(PREDEF_STANDARD_C99) && !defined(isascii)` `#define
  isascii(x) ((x) & 0x7F)`, true of the bytes 0x81 to 0xff: the game's converted trio scans `"42\xC3"
  "7"` as 4207, C as 42 (the game calls no trio scanf). A name only fallbacks define is now none the
  conversion defines, so each #if that tests it while it is undefined is an error unless the library's
  `undefined.txt` lists it, each name checked with clang's `-dM` of every source file (no C build defines
  it first: the library's value is C's). The C runtime's names those fallbacks test are the C mode's
  now: math.h's 13 M_ constants at `#include <math.h>` (on Windows with _USE_MATH_DEFINES, which the
  game's build defines), and NULL, MB_LEN_MAX (Windows 5, Linux 16, FreeBSD 6), DECIMAL_DIG,
  INVALID_SET_FILE_POINTER and clang's `__has_attribute` and `__has_builtin` (true for the few the
  libraries ask that clang has). trio's isascii is a source edit (`c-libraries/trio/source-edits.txt`:
  ctype.h's test, the same on every platform); with MB_LEN_MAX its multibyte format parsing is in, as in
  every C build. The C mode reads defines from directive lines only (a comment's `#define X` made X a
  name the library defines), and off Windows a .c file has GNU C's predefines, as the C build (gnu17):
  it had clang's for C++20, `__STRICT_ANSI__` without `unix` or `linux` (trio's trio_longlong_t was
  `long long` only on Windows; now on every platform, as in C). Of the eight converted libraries only
  trio's code changes. Tests: `compiler/tests/cppinput/c_fallback_after_math_h.c` (the old conversion
  returned 2: M_SQRT1_2 was a float) and `c_fallbacks_are_decisions.c`, which the converter refuses
  (`NAME.expected-errors.txt`). Still open: the libraries' `undefined.txt` were checked against clang-cl
  only, and the Linux C build defines a few of them (glibc's unistd.h, locale.h and fcntl.h: trio's
  _POSIX_VERSION, _XOPEN_VERSION and LC_COLLATE, `__STDC_IEC_559__`, `__STDC_ISO_10646__`; zlib's
  O_CLOEXEC and O_NONBLOCK; minizip's _LFS64_LARGEFILE), where the Linux conversion takes the other branch.
- What vorbis needed (2026-11-29). Each of these made its conversion fail to compile:
  - A macro of storage words whose name is shorter than its first word: os.h's `#define STIN static
    __inline` (`static __inline__` with GCC's predefines). The parse reads a storage macro's words in the
    name's place, and STIN has no room for `static`. Such a name is read as its first word, and the
    conversion writes all its words (mdct.c's butterflies were `static inline extern "C"`). Test
    `c_storage_macro_shorter_than_its_word.c`.
  - A void* converted to an object pointer whose type a macro spells (mdct.c's `DATA_TYPE
    *T=_ogg_malloc(...)`): the cast spelled the type as the declaration does, `(DATA_TYPE*)`, a name kpp
    does not have. The cast has the macros written out, `(float*)`. A file's own macro that names malloc
    is read as malloc, as a header's is. Test `c_void_pointer_cast_through_a_type_macro.c`.
  - A floating constant in braces that initialize an integer (psych_44.h's `{99.}` for an int array):
    C converts it, and a kpp brace initializer does not narrow. The conversion writes the conversion C
    makes, `(int)99.`, through nested braces, arrays, structs and a union's first member. Designated and
    elided braces are left as they are, where kpp's narrowing error remains. Test
    `c_floating_value_in_an_integers_braces.c`.
  - An integer division converted to a floating type (bitrate.c's `bm->avgfloat=PACKETBLOBS/2;`, 15/2
    into a double): kpp asks for the truncation to be said. The conversion writes the conversion C makes,
    `(double)(PACKETBLOBS/2)`, at an initialization, an assignment, a return, a call's argument and in
    braces. Its operands are judged as numbers, macro constants of a number and arithmetic of them; a
    division of constants that divides exactly truncates nothing and is left. Test
    `c_integer_division_into_a_double.c`.
  - A .c file's static that a header it includes names: vorbisenc.c defines `_map_nominal`, and
    modes/residue_44.h's tables point to it. In C the header is part of the .c file's text, and in kpp it
    is a file of its own, where the .c file's private names are not seen. Such a static is the
    program's, its `static` dropped, as a header's own statics are. Test `c_static_named_by_its_header/`,
    cppinput's first case of several files: a directory, the files the conversion writes in
    `c_static_named_by_its_header.expected/`.
  - window.c defines `const float *_vorbis_window_get(int)`, and window.h declares `float *`. C compiles
    each in its own file. In kpp they are one file, where the two are overloads ("ambiguous"). A source
    edit gives the definition the header's type (`c-libraries/vorbis/source-edits.txt`).

  None of these changes another converted library: the eight convert as before.

  The game's link on Linux found one more (kpp-factorio's `scripts/ci/kpp-ci.sh`, with the converted
  vorbis): vorbisfile.h's ov_open_callbacks and ov_test_callbacks take `ov_callbacks` by value, and the
  conversion had left them kpp's linkage, so sdl-mixer's decoder_vorbis.c, which is C, found neither
  (`undefined symbol: ov_open_callbacks`). A function passing a struct by value kept kpp's linkage unless
  a header of c-headers.txt declared it, and a scoped library's interface (interface.txt) counted for
  nothing. It counts now: such a function has C's linkage, and takes the struct as its target's C passes it
  (interop/c_callable_structs_by_value). zstd's conversion changes by the same rule, as the only other
  library: 26 functions zstd.h and zdict.h declare get `extern "C"` (ZSTD_getParams,
  ZSTD_createCCtx_advanced, ZDICT_finalizeDictionary...), which only zstd's own files call. With those 26
  lines, wube/kpp-factorio's zstd prints C's output in zstd's harness on Linux (183 lines, debug and
  release); its files keep kpp's linkage there until zstd's next conversion. Test
  `c_interface_function_passing_a_struct_by_value/`, cppinput's first case with overrides of its own
  (`c_interface_function_passing_a_struct_by_value.overrides/interface.txt`).
- What opus needed (2026-11-29):
  - Include guards written `#if !defined(X)` then `# define X (1)` (celt's entcode.h, entdec.h, entenc.h,
    ecintrin.h and mfrngcod.h). The conversion took each for a fallback, a question undefined.txt must
    answer: its guard rule knew only `#ifndef X` with a #define of nothing or of 1. An #if of
    `!defined(X)` alone is a guard too when its group holds the rest of the file (its #endif ends the file,
    only comments after it), with a #define of nothing, 1 or (1). trio's option defaults, `#if
    !defined(TRIO_C99)` `# define TRIO_C99 1` `#endif` with code after, hold no file and stay questions.
    The nine converted libraries convert as before. Tests `c_include_guard_written_as_if_not_defined/`
    and `c_fallbacks_are_decisions.c`'s STEP.
  - A silent wrong answer of the platforms' merge (--convert-merge-platform). Two texts whose code is the
    same are one, Windows'; the check reads the code without comments but keeps the marks, and it read a
    mark a character at a time. A mark's `*/` with a `*` after it (a macro's use of a type before a cast's
    star, `(/*kpp:if X*/int/*kpp:endif X*/*)`) opened a comment there that hid the code up to the next
    mark's end. opus's ALLOC, `_alloca` on Windows and `alloca` elsewhere, took its type as a macro (opus_int),
    so encode_pulses.c's calls compared the same, and Linux's conversion got Windows' `_alloca`, which its
    build named undeclared. A mark is now read whole. The nine converted libraries convert as before; the
    game's conversion (convert.cmd) is to be checked on Windows. Test: cppinput
    `c_platform_macro_in_a_macro/`, a case converted for Windows and for Linux and merged
    (`NAME.platforms`, a new form of cppinput.ps1): the previous merge wrote Windows' statement for both,
    and the program returned 1 on Linux.
  - Three C forms the converted code did not build with:
    - A comparison whose right side shifts, written without spaces (pitch.c's `for (i=1;i<len>>1;i++)`,
      mdct.c's `i<(N4+1)>>1`): kpp reads `name<...>` as a template-id, so `a < b >> c` is an error
      (design.md 22), and the converter writes the right side in parentheses. It did so only after a `<`
      with space before it, as C++ writes an operator and not a template-id's `<`; in C every such `<` is
      a comparison. Test `c_comparison_with_a_shift_unspaced.c`.
    - An object-like macro naming a function-like one, called (SigProc_FIX.h's `#define silk_LIMIT_32
      silk_LIMIT`, `silk_LIMIT_32(r_Q10, -(31 << 10), 30 << 10)`): C rescans the name with the arguments
      after it, and the converter wrote the name out alone, a call of silk_LIMIT, which no kpp function is.
      It is now that macro's use, through an alias of an alias too. Test `c_alias_of_a_function_macro/`.
    - A header that uses its includer's macros and includes no header (silk's Inlines.h calls silk_RSHIFT,
      silk_SMULWB and the other macros SigProc_FIX.h defines before including it): its conversion knew
      none of them. includer-headers.txt (`Inlines.h SigProc_FIX.h`), which gave a header its provider's
      macros for its #if lines (minizip's crypt.h), gives them for its code too. Test
      `c_header_using_its_includers_macros/` (its `.overrides\includer-headers.txt`).
    The nine converted libraries convert as before with the three.
  - A user's uses of the names a library declares for one configuration (found by the harness's driver,
    converted with `--convert-library opus`): opus_int32 and the other types of opus_types.kpp, which the
    merge declares by a `when` for each platform, and OPUS_SET_APPLICATION_REQUEST, the declaration after
    opus_defines.kpp's `if constexpr` blocks, stayed bare (`'opus_int32' is not declared`). The converter
    read a library's interface for its names with no configuration, so each was an error to it whose
    recovery lost the declarations; it reads it in format mode now, every configuration's declarations.
    stb_image's interface gains 53 names and zlib's 3 (Byte, z_longlong, z_off64_t); the converted game has
    none of them bare (SocketAddress's `.u.Byte` is a member), so its conversion should not change, which
    convert.cmd is to check on Windows. Test: cppinput `c_scoped_library_in_every_configuration.c`, with a
    new form of cppinput.ps1, `NAME.uses\LIB\`, a scoped library the case uses.
  - MSVC's intrin0.h (celt's ecintrin.h includes it where `_MSC_VER >= 1910`, Visual Studio 2017's
    part of intrin.h with _BitScanReverse's declaration): the converter dropped it as a header it did not
    know, so Windows' build of ec_bsr said "'_BitScanReverse' is not declared", which a check of the
    converted opus for Windows on Linux found (`--target windows-gnu`, llvm-mingw). It imports intrin.h for
    it, every platform's as an include of intrin.h is (clang's intrin0.h is MSVC's alone, and MinGW-w64 has
    none). The nine converted
    libraries and vorbis convert as before; opus's c-imports.kpp gains the import. Test: cppinput
    `c_msvc_intrin0_header/` (converted for both platforms and merged; with the import left out, its
    windows-gnu build fails as opus's did).
  - opus's own decisions (c-libraries/opus): undefined.txt answers its 103 #if names, each checked with
    clang's -dM (and -dD for the fallbacks: the first #define of each is opus's own, but glibc's
    __GNUC_PREREQ, which means the same). source-edits.txt makes two of Windows' macros Linux's, which
    mean the same in C: opus_types.h's opus_int8, opus_uint8, opus_int64 and opus_uint64 are typedefs on
    Windows too (they were macros of their types, written out at 50 uses), and silk_assert is the empty
    macro (crtdbg.h's _ASSERTE is `((void)0)` without _DEBUG, which the C libraries' build never defines).
- What opusfile needed (2026-11-29): its scoped library's names inside its own macros. opusfile uses opus,
  converted with `--convert-library opus`, and two of its macro uses kept or broke opus's names:
  - an object macro's body written out in a function-like macro's argument (opusfile.c's
    `OP_MIN(2*chunk_size,OP_CHUNK_SIZE_MAX)`, with `#define OP_CHUNK_SIZE_MAX (1024*(opus_int32)1024)`): an
    argument is written with its rewrites as they are, and the body written out in it had not been qualified
    (`'opus_int32' is not declared`). It is now, as code is;
  - a type macro of the library in an argument (`OP_UNLIKELY(pos!=(opus_int64)_initial_bytes)`, with
    Windows' `#define opus_int64 long long`: opusfile's conversion reads opus's headers without opus's
    source edits): the argument was qualified, `opus::opus_int64`, and the rescan of the expansion then wrote
    the macro out after the qualifier, `(opus::long long)`. A name after `::` is no macro's use in C.
  The eight converted libraries, vorbis and opus convert as before. Test: cppinput
  `c_scoped_library_names_in_macros/` (its `.uses\widening\`, the scoped library, and
  `.overrides\c-headers.txt`); the previous converter's output does not build.
- What Linux arm64 needed (2026-11-29): the game builds for Linux arm64 (wube/kpp-factorio #56, its SSE code's
  scalar side chosen by config::arch), and vorbis's and opus's conversions had x86's code alone. Two steps:
  - the import of intrin.h, x86's alone (kpp refuses it for another processor: design.md, "Stage 7, AArch64"),
    is no longer every platform's in the platforms' merge: the merge writes it in `c-imports-x86.kpp`, which
    requires x86-64, as the game's hand-made zstd and stb_image files are. Test: cppinput
    `c_msvc_intrin0_header/` (its expected files); the previous converter wrote the import in c-imports.kpp,
    which an arm64 build imports too (clang's immintrin.h: "This header is only meant to be used on x86 and
    x64 architecture");
  - a library whose arm64 code differs, `c-libraries\NAME\arm64.txt`, is converted for Linux arm64 too
    (`tools/ports/linux-arm64-predefines.txt`, clang 19's predefines for aarch64-linux-gnu), and convert.cmd makes that
    conversion one with Linux x86-64's by config::arch (`--convert-merge-platform L LA LX "config::arch ==
    Arch::X86_64" "config::arch == Arch::Arm64"`) before the platforms' merges. Its names that only x86-64
    defines go in its undefined.txt. Where the two processors' code differs outside an #if (a macro on one
    side, a function on the other), a source edit makes the two the same kind. Test: cppinput
    `c_arm64_fallback/` with its `.arm64` file (cppinput.ps1 converts such a case for Linux arm64 too and
    merges as convert.cmd does): SSE's cvtss2si on x86-64, floor's fallback on arm64. The merging is the
    platforms' merge's, unchanged; the previous converter fails the case only for intrin.h.
- A library's system headers (2026-11-30). The converter reads no system header, so a library's #if of what one
  defines was an error unless its `undefined.txt` listed the name, which then answered undefined, on every platform:
  SDL3's headers choose by inttypes.h's PRIu32 (SDL_stdinc.h's SDL_PRIu32), glibc's endian.h (SDL_endian.h's byte
  order) and `__has_include(<stdbool.h>)`. `c-libraries/NAME/system-macros-PLATFORM.txt` (windows, linux, freebsd;
  `system-macros-linux-arm64.txt` for Linux arm64) holds them now, as the library's C build finds them:
  - `programs/factorio/system-macros.py NAME PLATFORM --factorio DIR --flags FILE` writes it where the platform's
    headers are. FILE is the flags.txt a release build of the game writes beside the library's objects
    (`build\clib\NAME\flags.txt`, `build\clib-linux\...`, `build\clib-freebsd\...`; CLibraryBuild.cpp): the
    library's flags as kpp compiles it (-O2, Factorio's global defines, its own, its include directories, the target
    and its sysroot or MSVC) and the clang that compiles it. For each system header the library's files include or
    ask about, the file has clang's -dM of the header alone with those flags, the names the library's #if lines test
    and its #define lines use (and the names their bodies use). `missing <H>` names a header the build does not
    find, `failing <H>` one it finds that does not compile alone (clang's arm_neon.h and arm64intr.h off ARM).
  - `depends NAME ...` after a header names the library's macros that change what the header defines (its #if
    lines test them): the script defines each before the header as the library does and compares the -dM of the
    two. windows.h's NTDDI_VERSION follows _WIN32_WINNT, which the game's build defines 0x0601.
  - `optimization NAME ...` names what the header defines otherwise at -O0 than at -O2: the C libraries are -O2 in
    release and final and -O0 in debug (CLibraryBuild.cpp's libraryFlags puts /Od or -O0 after /O2), and a
    library's conversion is one for all three. Such a name is left undefined.
  - The converter: an #include that is no file of the library defines the header's macros from that line on, and
    `__has_include(<H>)` is 1 for a header the build finds (a failing one too, as clang finds it) and 0 for a
    missing one. An #include of a missing header ("the build takes no branch that includes it"), of a failing one,
    or of one whose `depends` macro the library has made otherwise than the build's flags leave it (the predefines,
    the global defines and defines.txt), where the file has no section of the header for the library's values (SDL3's
    contexts, below), is an error, and so is `__has_include` of a header the file does not name.
    Without the file, `__has_include` is undefined (glad.c asks `#ifdef __has_include` first, and its
    undefined.txt lists it), and an #if of `__has_include(<H>)` is an error.
  - __OPTIMIZE__ and __NO_INLINE__: the C mode defined __OPTIMIZE__ for every configuration, as -O2 does. It
    defines neither now, and an #if that tests one, or a header's `optimization` name, is an error unless the
    library's undefined.txt lists it, where each configuration's answer makes the same code (opus_decoder.c's
    #pragma message, which the conversion removes). SDL_assert.h's SDL_ASSERT_LEVEL is 2 under __GNUC__ without
    __OPTIMIZE__ (Linux and FreeBSD debug) and 1 with it: SDL3 needs a decision there, or a conversion per
    configuration.
  - clang's own macros, which no -dM prints and `#ifdef` finds, are defined: `__has_attribute`, `__has_builtin`,
    `__has_feature` and the other feature tests, and __FILE__, __LINE__, __COUNTER__ and the like, whose values the
    converter does not compute (an #if of one is an error). A name in an operand C does not evaluate
    (`defined(_WIN32) || defined(__GLIBC__)` on Windows) is no question to undefined.txt. clangFeatures has SDL3's
    queries: the overflow builtins, the traps, the atomic fences, `__has_attribute(__fallthrough__)` and
    `__has_feature(attribute_analyzer_noreturn)`, each 1 on the four targets.
  No library has its files yet. The 16 converted C libraries' merged conversions are byte-identical; each
  platform's differs only by two marks in zlib's deflate.c, whose `#if defined(__has_feature)` is taken now, as in
  clang, and whose `__has_feature(memory_sanitizer)` is 0, which zlib's undefined.txt lists as written. re2's,
  imgui's and open-vcdiff's 27 conversions (three platforms, three configurations) are byte-identical. Tests:
  cppinput `c_system_header_macros/` (Windows and Linux, merged: PRIu32 before and after inttypes.h, endian.h's
  byte order on Linux, glibc's name in an operand not evaluated on Windows, arm_neon.h found though failing,
  clang's macros) and `c_system_header_errors.c` (six errors). The previous converter refuses the first and
  converts the second without an error and without two of its declarations that the build has (windows10 and
  numbered). Owed on PRACOVNA: each library's files, from its release build's flags.txt for windows, linux and
  freebsd (and Linux arm64 for those with arm64.txt), then convert.cmd. With the Linux files, the headers' names of
  the "Still open" item above (trio's _POSIX_VERSION, _XOPEN_VERSION and LC_COLLATE, zlib's O_CLOEXEC and
  O_NONBLOCK, minizip's _LFS64_LARGEFILE) take the build's branches.
- What SDL_mixer's files needed first (2026-11-30), converting sdl-mixer on Linux with its system headers' file:
  - a `#define` in a comment defines nothing. SDL_begin_code.h keeps MSVC's SDL_MALLOC in a `/** FIXME` block under
    GCC's. The converter's reading of the C macros (CMacros.inl) took the line for a second definition, and a name of
    two definitions is none of the kinds the parse sees through, so the taken one, an attribute, was not read as
    nothing and SDL_calloc's declaration did not parse ("the declaration declares nothing"). The macros are read with
    the comments blanked now (a line comment goes on past a backslash at its end, as C splices the lines first).
    stb_image_resize.h's STBIR_PROGRESS_REPORT, defined twice in its documentation comment, is now read as what it
    is, nothing with its arguments: the merged conversion is byte-identical, and each platform's loses four empty
    #if marks at its uses. Test: cppinput `c_define_in_a_comment.c`; the previous converter fails it.
  - a name in lower case beside a string literal: decoder_wav.c formats `"Couldn't read %" SDL_PRIu32 " bytes"`,
    and the parse read a name beside a literal as a macro only in capitals. In the C and C++ the converter reads
    nothing else stands there, so any name is one now (kpp's own files still may not paste a name).
  - a system header's string macro: SDL_PRIu32 is inttypes.h's PRIu32 where it has one, and the conversion writes a
    string macro out at its uses as its literals, but PRIu32's are in no file it reads. They are in the library's
    system-macros-PLATFORM.txt, and a C library's conversion writes its system headers' string macros out as its
    own (`"%" "u"`), each platform's as its file has them. Test: cppinput `c_string_macro_of_a_system_header/`
    (Windows and Linux, merged; it runs snprintf with the pieced format); the previous converter fails it
    ("expected ')' after arguments").
  The 16 converted C libraries' merged conversions and re2's, imgui's and open-vcdiff's 27 conversions are
  byte-identical.
- printf's `l` is C's long (2026-11-30). The printf rewrite took `%lu` and `%ld` for 32 bits everywhere, as Windows
  has them, so on Linux and FreeBSD, where C's long has 64 bits, `%lu` of a 64-bit value was written `uint32_t(x)` and
  printed its low 32 bits, a silent wrong answer: glibc's PRIu64 is `"l" "u"`, which a library's system headers now
  give its string macros (SDL_stdinc.h's SDL_PRIu64), and `%lu` of a size_t is common in C written for Linux. An l
  conversion's piece is C's long now: where it needs a cast, `(unsigned long)(x)` or `(long)(x)` on every platform,
  and a value that prints the same on the platform is written as it is, a u64 of Linux's `%lu` as of Windows'
  `%llu`, so a PRIu64 format makes one text for the platforms' merge. A value that C passes otherwise than printf
  reads it on one platform only (`%lu` of a size_t, Windows' long being 32 bits) is cast there alone: in a format of
  literals, one text on every platform, that piece is marked as a macro's use is, and the merge writes the statement
  for each platform (`if constexpr (config::platform == Platform::Windows)`); in a format with a macro's text,
  which may be another on another platform, it is not, and the merge refuses a statement whose texts differ. A C
  string macro of several literals (opusfile's `#define OP_URL_SCHEME OP_URL_ALPHA OP_URL_DIGIT "+-."`, glibc's
  PRIu64) is written out at its uses without a TODO line, which Windows' single literal did not have either. The
  16 C libraries' conversions are byte-identical but for opusfile's http.kpp, which loses those two TODO lines;
  re2's, imgui's and open-vcdiff's 27 are byte-identical. The game's conversion changes where an l conversion's
  value is cast: `(unsigned long)(x)` for `uint32_t(x)`, the same value on Windows, and a statement for each
  platform where Windows' cast is Linux's none. Tests: cppinput `c_printf_long_length.c` and
  `c_printf_long_of_a_size_t.c` (Windows and Linux, merged; their runs check the text fprintf wrote); the previous
  converter's Linux conversions wrote `uint32_t(big)` for PRIu64 and `uint32_t(size)` for the size_t, which printed
  1705032704 for 6000000000.
- What SDL_mixer's files needed next (2026-11-30):
  - a macro's argument that its body passes on to another macro, which stringizes or pastes it: C puts the argument
    in with its macros expanded (C11 6.10.3.1), and the converter put it in as it is spelled. `STR(VERSION)` through
    `#define STR(x) STR2(x)` was "VERSION" where C has "3", a silent wrong string, and SDL_mixer_loader.h's
    `MIX_LOADER_SYMCOMBINE(LoadModule_, MIX_LOADER_MODULE)` was LoadModule_MIX_LOADER_MODULE, a name nothing
    declares. Such an argument is expanded first now: the object macros in it (the file's own and its headers'), the
    file's function-like macros with their own arguments expanded so, and __LINE__; a macro's name inside its own
    expansion stays as it is, and an argument that the macro naming it stringizes or pastes itself is its spelling,
    as in C. C and C++ alike. Tests: cppinput `c_macro_argument_expanded_before_another_macro_takes_it.c` and
    `macro_argument_expanded_before_another_macro_takes_it.cpp`, whose programs the previous converter's conversions
    make return 1.
  - C11's `_Static_assert` (SDL's SDL_COMPILE_TIME_ASSERT): kpp spells it `static_assert`, as C23 and C++ do, and a C
    library's texts have it spelled so before anything reads them (outside comments, strings and character
    literals). Test: cppinput `c_static_assert.c`; the previous converter fails it ("the declaration declares
    nothing").
  - integers narrowed in braces: SDL_mixer_metadata_tags.c's `const char key[4] = { buffer[0], ... }` of a Uint8
    buffer and decoder_vorbis.c's `{ VORBIS_AUDIO_FORMAT, vi->channels, vi->rate }`, a long rate for an int freq.
    kpp's brace initialization refuses a narrowing conversion of a value that is no constant, as C++'s does, so the
    conversion writes the conversion C makes, `(char)buffer[0]`. C's long counts as 64 bits in the value and as 32
    in the target, so a cast that one platform's long asks for is written on every platform and the platforms' texts
    are one (on Windows it converts nothing); a signed or unsigned char is an int8_t or a uint8_t. Test: cppinput
    `c_integer_narrowed_in_braces.c` (Windows and Linux, merged).
  - an integer given to an enumeration: decoder_opus.c's OPUS_IoSeek passes its int whence to SDL_SeekIO, whose
    parameter is an SDL_IOWhence. kpp asks for the cast that says it is meant, as C++ does, a literal's too, so the
    conversion writes it at an argument, an initialization, an assignment and a return. Not for the enumeration's
    own enumerators, nor for a conditional choosing between them (zlib's `return last ? finish_started : need_more;`),
    which kpp types as the enumeration; another enumeration's enumerator gets it. Test: cppinput
    `c_integer_given_to_an_enumeration.c`.
  The 16 converted C libraries' conversions (each platform's and the merged ones) and re2's, imgui's and
  open-vcdiff's 27 are byte-identical; the cppinput suite's 107 cases pass, and each of the five new ones fails with
  the previous converter. The game's conversion is not run here (no Windows): convert.cmd is owed on PRACOVNA, and a
  game macro that forwards an argument holding a macro to `#` or `##` converts as C++ preprocesses it now.
- What sdl-mixer's harness needed (2026-11-30):
  - a C cast of a parenthesized expression that a postfix operator follows. The harness's stream of the game's kind
    returns `(Sint64)((Cursor*)userdata)->bytes->size`, which in C casts the whole postfix expression (C11 6.5.4: a
    cast's operand is a cast-expression, here the postfix one). kpp reads `(T)(x)` as a call of the parenthesized
    type, as C++ does, and refuses an operator after it, so the converted driver did not compile. The postfix
    expression gets parentheses of its own now, `(Sint64)(((Cursor*)userdata)->bytes->size)`, after `.`, `->`, `[`, a
    call and a postfix `++` or `--`, where T is a name the parse resolved to a type (a typedef's, a struct's, an
    enumeration's or an alias's). `(T)(U)(x)` stays a chain of casts, and a parenthesized function's call
    (`(first)(&c)->size`) and a cast to a keyword's type (`(int)(values)[1]`), which kpp reads as C does, stay as
    they are. Test: cppinput `c_cast_of_a_postfix_expression.c`, five such casts; the previous converter's conversion
    has an error at each (4ffadf8ac);
  - an empty statement macro as the statement of an if, an else, a loop or a do: a silent miscompile. opus's
    `#define OPUS_PRINT_INT(value) do{}while(0)`, where valgrind is not checked, written without its do/while, is
    nothing, and a conversion without marks dropped its use with the use's `;`, so the statement after it took its
    place: opus_decoder.c's `if (OPUS_CHECK_ARRAY(pcm, pcm_count*st->channels)) OPUS_PRINT_INT(pcm_count);
    st->last_packet_duration = pcm_count;` was converted `if (_opus_false()) st->last_packet_duration = pcm_count;`,
    its soft clip went under such an if too, and one before a `}` or a do's `while` did not compile. With marks
    (convert.cmd's conversions) the `;` stayed and the merge wrote `{}`, so the game's code was right. The
    conversions without marks are harness.cmd's (each C library's, and the libraries one converts for another:
    sdl-mixer's opus), cppinput's and convert.cmd's test programs. Such a use is written `{}` now where no statement,
    block or label stands before it, and nothing, as before, where one does. Test: cppinput
    `c_empty_do_while_macro_as_the_statement_of_an_if.c`, whose conversion by the previous converter does not
    compile and, without its do loop, returns 1 (71d5392ee). Without marks and without a base, the 16 C libraries
    now convert for Linux to the code the game's conversion merges (line breaks aside, and the hand-written files a
    library adds land at libraries\NAME\, where harness.cmd copies them from): a harness tests the game's code.
  - harness.cmd runs convert.cmd's nullptr and unused passes on a scoped C library's conversion too, as on a C++
    library's, with the libraries converted for it (2c6562f82). vorbis's harness did not build without them (17
    errors: 8 names it does not read, 9 literal 0s for pointers), nor opus's and opusfile's (4 literal 0s each).
    Emulated on Linux, harness.cmd's own path (a Linux conversion without marks, the passes, kpp's debug build) prints
    what the C build prints: vorbis's 5,832 lines, opus's 264 and opusfile's 980.
- What SDL3's files needed first (2026-11-30), converting SDL3 on Linux in a trial (no c-libraries\SDL3 yet: its
  sources.txt names the files the Linux build compiles, and its public headers stay C), 1,010 errors before, 648 after:
  - a system header in a context of the library's own. SDL_internal.h, which each of SDL3's files includes first,
    defines _GNU_SOURCE before any system header, and glibc's features.h reads it (string.h declares GNU's functions
    where it is defined); SDL_malloc.c defines __USE_GNU. A header's section has its macros as the build's flags leave
    the library's macros, so each such #include was the error above (259 of the 1,010). The file has a section of the
    header for each context the library's files include it in now, after its first: a second `#include <H>`, then
    `with #define NAME BODY` or `with #undef NAME` lines, the library's values there of the header's `depends` macros
    that are not the build's, then the section's `optimization` and `#define` lines, as the first one has them. The
    converter defines the macros of the section whose `with` lines are the library's values at the #include, and an
    #include that has none is the error it was ("..., and no section of the header there"). A `with` line anywhere
    else, a second section of a header without one and two sections of the same values are errors of the file.
  - system-macros.py finds the contexts as the library's C build makes them: clang's -E -dI -dD of each of its .c
    files with the library's flags, its own #define and #undef lines followed through each file (-dI prints each
    #include, also one that a guard skips: where glibc's memory.h has included string.h, SDL3's own #include of it
    enters nothing, and the converter, which reads no system header, takes a section there). It checks every #include
    of a system header in a file of the library against that
    preprocessing: after the header's text, or at once where its guard skips it, the build has the macros of the
    section the converter takes there. A difference is printed and no file is written. SDL3's Linux file has 72 such
    sections beside its 108 headers' (120 not found, 5 not compiling alone). A header that a library's file includes
    as "math.h" beside <math.h> (SDL3's libm) is one header, named with <>. Test: cppinput
    `c_system_header_in_a_context_of_the_library/` (Windows and Linux, merged: GNU's __USE_GNU after `#define
    _GNU_SOURCE`); the previous converter refuses its file ("a second line of <string.h>").
  - an #include "..." finds its file in the library's include directories (includes.txt) before it looks under the
    roots of the conversion and their parents, as the C build looks in them after the includer's directory:
    SDL_internal.h's `#include "SDL_build_config.h"` found build_config_linux/SDL_build_config.h, the directory of one
    of the files sources.txt names (each is a root), before kpp-native's sdl-linux/SDL_build_config.h, in its first
    include directory, which includes the other and leaves out Wayland and PipeWire, as the game's Linux build does.
    Test: cppinput `c_include_directory_before_an_inputs_directory/`, whose program the previous converter converts
    with the other build's configuration (it returns 1).
  - includes.txt's directories are below the library's directory, the one below `libraries` (libraries\SDL3), also
    when sources.txt names its files: the converter took them below the roots that are directories only, so such a
    library had none. Test: cppinput `c_include_directories_below_the_librarys_directory/`, given its three files
    alone (cppinput.ps1 gives a C case with a .sources file its files, as convert.cmd converts SDL3); the previous
    converter's conversion takes Wayland's branch. With the two, SDL3's errors went from 757 to 648.
  The 16 converted C libraries' conversions, sdl-mixer's and curl's (Linux) and re2's, imgui's and open-vcdiff's 27
  are byte-identical; the cppinput suite's 128 cases pass, and each of the three new ones fails with the previous
  converter. Still open for SDL3: 321 #if names undefined.txt does not list yet, SDL's thread-safety macros (120 parse
  errors: SDL_THREAD_ANNOTATION_ATTRIBUTE__ has three definitions), its dynamic API, the system headers'
  function-like macros it uses (X11's, FD_SET: curl's TLS question), and the Windows and FreeBSD files.
- A header converted once, where an includer gives it other macros first (2026-11-30): a silent miscompile of C and
  C++ conversions alike. The converter preprocesses each header once, alone (with the build's macros, or those of the
  header includer-headers.txt names), converts it so, and an includer went on with the macros the header left. Where
  the includer had defined LEVEL 0 before a header's default (`#ifndef LEVEL` `#define LEVEL 1`), C skips the default
  and keeps 0, and the converter went on with 1: the includer's next `#if LEVEL == 0` took the other branch. Found
  through SDL3's SDL_x11opengl.h, whose `#include <GL/glx.h>` met an APIENTRY that SDL_opengl.h, preprocessed alone,
  had left empty, where clang has GLAPIENTRY. It hit the game's fontstash too: fontstash.h defines STBTT_malloc and
  STBTT_free (its scratch allocator) before it includes stb_truetype.h, whose defaults (malloc and free) the converted
  stb_truetype took. Now:
  - each preprocessed file keeps the names its #if lines read whose value is not its own, by name, with the value
    where the file begins (a system header's `depends` names too, and those of the headers it includes, with which of
    them read each: Preprocessed::reads), only of the names some file's #define or #undef names or a system header
    defines (any other has the build's value everywhere). At an #include where one has another value, in a header C
    does not skip there (its guard defined, its #pragma once file included before), or where the header sets a macro
    the includer has as no header gives it (C may skip the #include in the header that sets it, as one of a header
    included before), the converter preprocesses the header again as C does there, its own such #includes too (200
    deep, as C compilers nest them), and the includer goes on with C's macros. A group C skips there that the
    converter's run took is taken as it took it where it is one C read before (zstd's fse.h's guard of half the file,
    SDL_begin_code.h included again after SDL_close_code.h): nothing it sets is otherwise there.
  - it is an error where the header's conversion is not what C reads there: a line C reads that the converter dropped
    or the other way round (top-level declarations aside, which the converted program has for every file, and the
    prototypes C reads, which kpp's names do without), or a line of its code that uses a macro its lines have or leave
    otherwise there, or a macro of its own made of one. The error names the #include, the name C reads otherwise and
    the line; includer-headers.txt is the remedy where every includer gives the header the same macros first
    (fontstash/includer-headers.txt: `stb_truetype.h fontstash.h`, and the converted stb_truetype allocates as C does).
  - it is an error where the includer's own code uses a macro C has otherwise after the #include than the converter,
    which expands the macros of the header as it preprocessed it: "a line of its code that uses STEP, which C has `2`
    here, after the #include of "step.h" at line 6, and the converter `1`, which converts step.h once, preprocessed
    alone".
  Tests: cppinput `c_header_default_its_includer_defines_first/` and `header_default_its_includer_defines_first/`
  (C and C++), whose programs the previous converter converts to return 1;
  `c_header_converted_otherwise_than_its_includer_reads_it/` and
  `header_converted_otherwise_than_its_includer_reads_it/`, refused (5 and 2 errors), which the previous converter
  converts silently wrong; `pragma_once_header_included_back_where_preprocessed_again/`, whose header C skips where
  step.h includes it back (the previous converter's program returns 1, and preprocessing it again inside step.h, and
  step.h inside it, failed the conversion). The 133 cases pass. The 16 C libraries' conversions, sdl-mixer's and
  curl's (Linux), re2's, imgui's and open-vcdiff's are byte-identical but fontstash's stb_truetype.kpp.
  SDL3's errors went from 648 to 851: the 11 at `<GL/glx.h>` are gone, and 214 are new, 192 header conversions that are
  not what C reads at an #include (80 of them SDL_DECLSPEC, which SDL_internal.h defines empty before it includes
  SDL.h, where each public header alone has `__attribute__ ((visibility("default")))`), 20 includer lines that use such
  a macro (SDL_ELF_NOTE_DLOPEN 11, EGL_ 3, VK_KHR_*_SURFACE_EXTENSION_NAME 2, SDL_FLT_EPSILON, SDL_memcpy, SDL_memset)
  and 2 system headers without a section where _GNU_SOURCE is defined (alloca.h, assert.h). Cost, on Linux, the
  previous converter and this one in turn: the 16 C libraries 11.4 and 11.9 s against 12.1 and 12.2 s; SDL3 24.1 and
  22.3 s against 30.2 and 28.9 s, 507 MB against 536 and 538 MB (773 headers preprocessed again, 253 of them by an
  includer's own #include: 4.1 s); a synthetic C++ project of the game's shape (3,000 #pragma once headers, each
  including 25, and 2,000 .cpp files) 13.4, 13.9 and 14.3 s against 13.9, 14.4 and 14.4 s, 125 MB against 132 MB, the
  same output. Where 200 of its files define a name that a header every file includes tests, 14.2 and 14.7 s against
  15.1 and 14.1 s; where that name changes a macro the header defines, every header those files include after it is
  preprocessed again there, as C may skip the #include of that header in each: 13.5 and 14.0 s against 37.0 and
  36.7 s. The game's conversion time is to be measured on PRACOVNA.
- A system header's function-like macros (2026-11-30). The converter wrote a call of one as it is, a name nothing
  declares (kpp's C import brings a header's functions and constants, not its macros): curl's TLS code calls OpenSSL's
  (BIO_reset, SSL_CTX_set_mode, sk_X509_num, OPENSSL_free, `STACK_OF(X509) *ca`), its multi.c glibc's FD_SET, which
  took the converter's Windows writing (kppFdSet), its mime.c S_ISREG, and SDL3 glibc's INT64_C and UINT64_C and
  Linux's EVIOCGMTSLOTS. Now:
  - system-macros.py lists the names the library's code calls too (`NAME (` outside directives, comments and literals),
    so a header's section has the function-like macros the code calls, and those their bodies use.
  - the converter writes a call of one out as C expands it there, from the library's system-macros-PLATFORM.txt, each
    platform's (stdint.h's UINT64_C pastes UL on Linux, ULL on Windows): the arguments put in, `#` and `##`, then the
    result rescanned; the library's own macro of the name first, and a header has its includers' (two that differ are
    an error: the header is converted once). An object-like system macro in a body is written out too, but for a plain
    constant, a number or the name of one, which the C import declares and the code keeps by name (glibc's __FD_ELT(d)
    is `((d) / (8 * (int) sizeof (__fd_mask)))`, and S_ISDIR keeps __S_IFMT, 0170000); a string literal is written out,
    as the conversion writes a system header's string macro at the library's own uses. A call that is a type is that
    type for the parse: `STACK_OF(X509) *chain`, a parameter's (a parse error) and a local's (a multiplication), is
    `struct stack_st_X509 *chain`. Not written out: kpp's own names (assert, va_start, offsetof,
    alloca, the math classification, and the SSE operations clang's intrinsics headers have as macros, _mm_shuffle_ps
    and _MM_SHUFFLE, which kpp's code generator builds), and a C or POSIX header's macro of a function it declares
    too, whose call stays the function's (`functions NAME ...` after the header: C11 7.1.4, POSIX's 2.1.1; glibc's
    isdigit, whose macro reads its locale's table). Another header promises no such sameness (a debugging allocator's
    `#define my_malloc(n) my_malloc_at(n, __FILE__, __LINE__)` beside its my_malloc), nor does setjmp.h of setjmp
    (C11 7.13.1.1: glibc's macro is _setjmp, which saves no signal mask, unlike its function).
  - a function-like macro is as kpp's C import reads the header, whose declarations the converted code compiles
    against (importIncludeArgs: clang's C for the target, unoptimized, with _GNU_SOURCE on Linux; system-macros.py
    gives it the library's include directories, where a system header finds its own, and none of its defines): glibc's
    fd_set has its member fds_bits there and __fds_bits in curl's C build, and so has __FDS_BITS(set). An object-like
    macro such a body uses must be the same in the two, as the converter writes it out as the section has it; one that
    is not, or a function-like macro the build has not, is an error of the script, which writes no file then. curl's,
    SDL3's and sdl-mixer's Linux files have none, and curl's differs from the build's in __FDS_BITS alone.
  - a rescan finds a macro's call with spaces before its `(`, as C does (glibc's `__FD_SET (fd, fdsetp)`, SDL_gtk.h's
    `(SDL_G_TYPE_CHECK_INSTANCE_CAST ((obj), ...))` in its GTK_MENU): it was left a name.
  - <sys/select.h> is imported by its path (curl's select.c's): the conversion removed it, importing nothing.
  Test: cppinput `c_system_function_macros/` (Windows and Linux, merged: UINT64_C on both, glibc's FD_ZERO, FD_SET and
  FD_ISSET written out on Linux, and its S_ISDIR and S_ISREG, which keep __S_IFMT by name, isdigit the function's call,
  STACK_OF a type for a parameter and a local); the previous converter leaves the calls as they are, which kpp
  declares none of. The 134 cases pass. curl's Linux
  conversion with its regenerated file checks in kpp with 8 errors, from 103 (90 in openssl.c, OpenSSL's macros and
  what its STACK_OF left undeclared; 4 of the Windows FD_SET in multi.c; S_ISREG): 6 literal 0s as pointers and 2
  unused locals, which convert.cmd's nullptr and unused passes do. One of them hides a _GNU_SOURCE difference to fix
  before curl's swap: strerror.c's `0 != strerror_r(err, buf, max)` calls POSIX's strerror_r, an int, in curl's C
  build, and the import declares GNU's, a char* (glibc's string.h under _GNU_SOURCE). The 16 C libraries'
  conversions, sdl-mixer's (its regenerated file the same but its comment) and re2's, imgui's and open-vcdiff's 27 are
  byte-identical. With their previous files, curl's differs in openssl.c and mime.c, at the macros that file had
  already, and in its c-imports.kpp, which imports <sys/select.h>, and SDL3's in 27 files, each a macro written out
  now: its file's (INT64_C, UINT64_C, EVIOCGMTSLOTS) or its own (SDL_gtk.h's casts, through the rescan).
- The declarations of the system functions a C library calls (2026-11-30). C converts a void* to an object pointer, and
  a pointer to const to a pointer to non-const (warning of the const it drops), on assignment and as a call's argument;
  kpp asks for the cast, which the converter writes where it knows both types, and it knew the library's own functions
  only. curl's openssl.c gives OpenSSL's SSL_SESSION_free and ENGINE_free a void* and takes OpenSSL 3's `const RSA *`
  into its `RSA *rsa`, its transfer.c gives fseek its void* `data->state.in`, cookie.c takes into a `const char *` what
  its memrchr macro returns (Curl_memrchr's void*), and curl_threads.c into a curl_thread_t (its macro `pthread_t *`)
  what its malloc macro returns (Curl_cmalloc's): 12 kpp errors of curl's Linux conversion after the fix passes. Now:
  - system-macros.py writes a `declare PROTOTYPE;` line for each system function the library's code or its macros'
    bodies call, as kpp's C import declares it (clang's -ast-print of each header the library includes, read as the
    import reads it, with _GNU_SOURCE on Linux), and compares it with the C build's declaration of each function the
    build's expanded code calls: one of another type or asm label (which names another function) is an error of the
    script, unless the library's `import-differences-PLATFORM.txt` names it with what the converted code does about it;
    a name listed there that does not differ is an error too.
  - the converter types a call its files declare no function of by those declarations, through a function-like macro
    whose body is a call (curl's memrchr, OpenSSL's OPENSSL_malloc of CRYPTO_malloc) and the library's variables of a
    function pointer type (Curl_cmalloc): a void* result given to an object pointer, or to a type an object-like macro
    spells as one, and a void* argument of a system function's object pointer parameter get the cast, as does a pointer
    to const given to a pointer to non-const (a count of its own in CONVERSION.md).
  The check found a silent wrong answer on the cloud's glibc 2.39: curl's C build (without _GNU_SOURCE) calls POSIX's
  strerror_r, an int (asm label `__xpg_strerror_r`), and tests `0 != strerror_r(err, buf, max)`, but the import
  declares GNU's, which returns the message, so the converted code took every message for a failure (the nullptr pass
  made its 0 a nullptr). curl's conversion takes its glibc branch on Linux (its source-edits.txt). glibc 2.38's C23
  strtol, strtoul, strtoll and sscanf (`__isoc23_strtol`, which reads a 0b prefix) differ so too, which the game's
  Debian 11 sysroot (glibc 2.31) has not: a library's committed Linux file is written from that sysroot. Test:
  cppinput `c_system_function_declarations/` (Windows and Linux, merged: fflush given a void*, void* results through
  the library's macro of its function and of its function pointer variable, one into a type a macro spells, a pointer
  to const into a pointer to non-const, and memccpy's through a made-up system macro on Linux); the previous converter
  writes none of its 6 casts. The 138 cases pass. curl's Linux conversion with its regenerated file checks in kpp with
  0 errors after the fix passes, from 12, and a probe built from it with OpenSSL prints strerror_r's message ("Failed
  to connect to 127.0.0.1 port 1: Connection refused"). The 16 C libraries', sdl-mixer's (its regenerated file
  declares 35 functions more), re2's, imgui's, open-vcdiff's and SDL3's conversions are byte-identical, and curl's with
  its previous file differs in cookie.kpp and curl_threads.kpp, 4 casts through its own macros.
- A struct that a C library's core declares and each of its drivers defines in its own files (2026-12-01, SDL3's kpp
  check). SDL_sysvideo.h declares `typedef struct SDL_WindowData SDL_WindowData;` and SDL_Window's `SDL_WindowData
  *internal`; the X11, KMS/DRM and offscreen drivers of the game's Linux build define SDL_WindowData each in a header of
  their own, and C completes the one name in each driver's translation units with that driver's members. kpp has one
  scope for the program: the three definitions were one name declared three times, and the drivers' members were not
  found in the first (SDL_WindowData, SDL_VideoData, SDL_DisplayData, SDL_DisplayModeData, SDL_CursorData,
  joystick_hwdata and SDL_PrivateAudioData: 2,045 of the check's 5,290 errors). Now a struct of the conversion's files
  that two or more of them define (but a .c file's own, which no header names, and a file of another platform's build,
  which none of the build's files includes):
  - is named after its directory in the files that see its definition, a file that includes the definition's and a
    header that only such files include (`x11_SDL_WindowData`, `hidapi_joystick_hwdata`; the file's name where two
    definitions have one directory's), its enumerators qualified so; a file that sees two of them is an error;
  - keeps its name in the core's files, declared and defined nowhere, as C's core sees it;
  - is cast where a driver's code reads a pointer of the core's declarations (`((x11_SDL_WindowData *)window->internal)
    ->xwindow`, `sizeof(*(x11_SDL_WindowData *)window->internal)`, a core function's result), gives one its own
    (`window->internal = (SDL_WindowData*)data`), or compares the two: one pointer type in C, two in kpp.
  Test: cppinput `c_struct_each_driver_completes/` (two drivers complete the core's struct; the previous converter's
  conversion does not build). SDL3's kpp check went from 5,290 errors to 3,245. A macro of the core's that defines a
  driver's function, written out at its use (SDL_egl_c.h's SDL_EGL_MakeCurrent_impl and SDL_EGL_CreateContext_impl, 3
  uses), reads the core's pointer uncast: still an error. The 16 C libraries', sdl-mixer's, curl's and the C++
  libraries' conversions are byte-identical.
- SDL's assert macro, written out at each of its uses in SDL3's converted code (2026-12-01, 608 of the kpp check's
  3,245 errors). SDL_assert reports `SDL_FUNCTION, SDL_FILE, SDL_LINE` and stops in a debugger:
  - SDL_TriggerBreakpoint() is `__builtin_debugtrap()` where SDL_HAS_BUILTIN finds it, a builtin of clang's that no
    header declares ("'__builtin_debugtrap' is not declared", 351): kpp's C import declares it now, wherever C headers
    are imported, and a call is llvm.debugtrap, a breakpoint after which the program goes on (int3 on x86-64), as clang
    emits it and as MSVC's `__debugbreak` already was;
  - SDL_FILE is clang's and GCC's `__FILE_NAME__`, the file's name without its directory, which the converter wrote as
    it is, a name nothing declares (205): it writes it as it writes `__FILE__`, the converted file's C name;
  - a macro without parameters whose body calls SDL_assert (SDL_gpu.c's CHECK_COMMAND_BUFFER, CHECK_RENDERPASS and the
    other passes' checks) was written out with SDL_assert's `__LINE__` and `__func__` as they are (52): C's object
    macros, a .c file's own and a header's, are written out with the use's file, line and function now, as a
    function-like macro's expansion is.
  Tests: spec `interop/c_builtin_debugtrap` (a call that is not reached; on the previous kpp "'__builtin_debugtrap' is
  not declared") and cppinput `c_file_name_and_line_of_the_use.c` (`__FILE_NAME__` through a macro and `__LINE__` and
  `__func__` through a function-like macro an object macro calls; the previous converter's conversion does not build).
  SDL3's kpp check went from 3,245 errors to 2,637, none of them these. The 16 C libraries', sdl-mixer's, curl's and
  the C++ libraries' conversions are byte-identical.
- A case label nested in a loop of its switch's body, Duff's device (2026-12-01, 255 of SDL3's kpp check's 2,637
  errors): SDL_blit.h's DUFFS_LOOP4 and DUFFS_LOOP8 (`switch (width & 3) { case 0: do { op; case 3: op; case 2: op;
  case 1: op; } while (--n > 0); }`) and SDL_draw.h's FILLRECT, written out at their uses in the blitters and
  SDL_blendfillrect.c, and SDL_memset4's in its code. A kpp case label is a statement of its switch's body (design.md
  "No implicit fallthrough" 3): the converter writes each nested one as a label of the function, `switch1Case3:`, and
  gives the switch a case after its last group that jumps to it, `case 3: goto switch1Case3;`, C's jump into the loop
  as a goto makes it (a switch's number counts such switches of its function, whose labels these are). A macro's
  expansion is rewritten before its breaks are read (dropTrailingBreaksInExpansion): a break in such a loop is the
  loop's. A switch whose text it cannot read whole (a switch's body without braces, a brace closing what the text did
  not open) stays as it is, kpp's error. Test: cppinput `c_case_label_nested_in_a_loop.c` (DUFFS_LOOP4 twice in one
  function, SDL_memset4's form in code, a loop's break in code and in an expansion, and a width of 0, which Duff's
  device runs four times, as C's does; the previous converter's conversion does not build). SDL3's kpp check went from
  2,637 errors to 2,382, none of them these: its converted code has 345 such labels in 41 functions, each label once in
  its function and each with one jump. The 16 C libraries', sdl-mixer's, curl's and the C++ libraries' conversions are
  byte-identical.
- A C header's macro whose body is a character constant (2026-12-01, 137 of SDL3's kpp check's 2,098 errors, with the
  OpenGL renderers' function lists written in place in its trial config: in-place-includes.txt, from 2,382). kpp's C
  import makes a constant of an object-like macro that looks like one (macroConstants), and read a character
  constant's letters as names, so none of these was one: D-Bus's `#define DBUS_TYPE_STRING ((int) 's')`
  (dbus-protocol.h, 96), gbm.h's formats (`GBM_FORMAT_XRGB8888`, `__gbm_fourcc_code('X', 'R', '2', '4')`, 28), V4L2's
  (6) and the evdev, joystick and V4L2 ioctl numbers (`EVIOCRMFF`, `_IOW('E', 0x81, int)`, 7). A character constant is
  a number now, an int as C has it (the import cache's version is 17). Test: spec `interop/c_macro_character_constants`
  (alone, cast, escaped, a quote, in a sum, and a letter that a macro of the header names; on the previous kpp
  "'CC_HEX' is not declared"). SDL3's kpp check went from 2,098 errors to 1,961, none of them these, and 798 after the
  game's unused-name pass (from 935). The 16 C libraries', sdl-mixer's, curl's and the C++ libraries' conversions are
  byte-identical.
- A macro that names itself in its body (2026-12-01): a silent wrong answer. C replaces a macro's name no more while it
  rescans that macro's replacement, nor the name of a macro whose replacement it is nested in (C11 6.10.3.4p2), so a
  macro that wraps the function of its name calls the function: stb_image's `#define stbi__err(x,y) stbi__err(y)`
  (with STBI_FAILURE_USERMSG, SDL3's SDL_stb.c). The converter's rescan of an expansion replaced every macro's name
  again in each of its passes, to the 16th: `#define grow(n) grow((n) + 1)` made grow(1) grow(1) with sixteen `+ 1`s
  more, a program that computes something else; SDL3's `stbi__err("unsupported", "Unsupported format conversion")` was
  `stbi__err()`, 134 calls that kpp refuses; and SDL_hidapi_linux.h's `#define udev_new udev_ctx->udev_new` wrote
  `udev_ctx->` seventeen times. Now the rescan keeps C's rule:
  - the names of the macros whose replacement it rescans are marked where it finds them and stay, in a later pass too,
    until the expansion is written;
  - an inner macro's expansion is rescanned on its own, with its name added, and so is an object-like macro's;
  - an inner macro's arguments are text of its use's context, where its name is replaced, each rescanned there, as C
    replaces an argument's macros before it puts the argument in: `MAX(MAX(a, b), c)` in a macro's body replaces both.
  Test: cppinput `c_macro_naming_itself.c` (grow at a use, in another macro's body, in its own argument at a use and in
  a body, stbi__err's form, two macros that call each other's function, MAX(MAX(a, b), c) in a body; the previous
  converter's conversion does not build, "the call of report gives no argument", and its grow(1) is grow with sixteen
  `+ 1`s more). SDL3's kpp check went from 1,961 errors to 1,827 (664 after the game's unused-name pass, from 798): the
  134 calls build, and its trial config edits SDL_qsort.c's `#define assert SDL_assert` into a function-like macro,
  as each of its uses is a call. The config writes SDL_assert as kpp's `assert(condition)`, and C's rescan of the
  object-like one stops at SDL_assert, a function nothing declares, where the previous rescan came back to assert in
  its 16th pass. The 16 C libraries', sdl-mixer's, curl's and the C++ libraries' conversions are byte-identical, and
  SDL3's takes as long (23.2 and 22.9 s with the previous converter, 23.2 and 22.8 s with this one, interleaved).
- A C header holds the string and name macros its includer has where it includes it (2026-12-01, 88 of SDL3's kpp
  check's 1,827 errors). C reads a header at its #include line, with the macros defined before that line; the converter
  gave a header every string and name macro its includers have anywhere (visibleObjectMacros):
  - SDL_hidapi.c includes SDL_udev.h, then SDL_hidapi_linux.h, whose `#define udev_new udev_ctx->udev_new` and 16 more
    wrote SDL_UDEV_Symbols' members `(*udev_ctx->udev_new)(void)`, which kpp does not parse (58 errors);
  - SDL_hidapi.c includes hidapi.h before its `#define hid_device PLATFORM_hid_device` and the other names of hidapi's
    Linux backend, and the converted hidapi.h declared PLATFORM_hid_device where C declares hid_device, which
    SDL_hidapi.c's code after its #undefs names (30 errors).
  Now a header holds what its includer has at its first #include of it (objectMacrosBefore): the includer's text is read
  to that line, each #include of a converted header giving what that header leaves defined, and each #define of the
  includer's own and each #undef in order; a header that no line includes (a forced one) holds all the includer sees, as
  before. A header that C reads again with other macros is converted once, as its first #include reads it: hidapi.h,
  which linux/hid.c includes again after SDL_hidapi_linux.h's `#undef HIDAPI_H__`, declares the plain names, and the
  backend's PLATFORM_ names are those of its definitions (SDL3's trial config leaves linux/hid.c out of the conversion,
  so 23 calls of them, which the previous hidapi.h declared and nothing defined, are errors now). Test: cppinput
  `c_header_macro_its_includer_defines_after_it` (a header's struct whose members a later header's macros name, a name
  macro its includer defines before the #include, which holds, and one the includer #undefs before it, which does not;
  the previous converter's conversion does not build, "expected ')' in declarator"). SDL3's kpp check went from 1,827
  errors to 1,762 (599 after the game's unused-name pass, from 664). The 16 C libraries', sdl-mixer's, curl's and the
  C++ libraries' conversions are byte-identical.
- A macro whose replacement names it, met inside another macro's expansion: an object-like one, or a function-like one
  without arguments (2026-12-01): a silent wrong answer that the rescan of 3fce83414 left. The rescan marks such a name
  where it meets it, so that no later pass replaces it, but a pass that changed nothing else gave back its input,
  without the marks it had made: the rescan of an object-like macro's replacement is such a pass, and the outer rescan
  replaced the name again in each of its passes, to the 16th. `#define level (level + 1)` in `#define addLevel(a) ((a) +
  level)` made addLevel(0) `(0) + level` with sixteen `+ 1`s, a program that computes something else, and SDL3's
  hidapi (linux/hid.c) wrote libudev's udev_list_entry_foreach, whose call of udev_list_entry_get_next
  SDL_hidapi_linux.h makes `udev_ctx->udev_list_entry_get_next`, with `udev_ctx->` sixteen times. A pass's text is kept
  now, also when it only marked a name or renamed a static. Test: cppinput
  `c_object_macro_naming_itself_in_an_expansion.c` (an object-like macro, a function-like one without arguments and a
  member access, each in another macro's expansion; the previous converter's conversion does not build, "Symbols has no
  member 'ctx'", and computes addLevel(0) as level + 16). The 16 C libraries', sdl-mixer's, curl's and the C++
  libraries' conversions are byte-identical, and so is SDL3's with its trial config; with hidapi's linux/hid.c in the
  conversion too, that loop is the one line that changes (SDL3's kpp check: 1,548 errors, from 1,549).
- An ioctl number whose macro takes the size of a struct, a union or an array type (2026-12-01, 30 of SDL3's kpp check's
  1,548 errors). kpp's C import makes a constant of an object-like macro whose body names only type words, typedefs,
  constants and enumerators (macroConstants), and Linux's _IOR and _IOWR write `sizeof(struct hidraw_report_descriptor)`
  (linux/hidraw.h's HIDIOCGRDESC), a tag, and `sizeof(__u8[ABS_CNT])` (linux/joystick.h's JSIOCGAXMAP), brackets, so
  none of these was one: V4L2's VIDIOC_ numbers (20), evdev's EVIOCSFF and EVIOCGID (7), JSIOCGAXMAP and JSIOCGBTNMAP
  (2) and HIDIOCGRDESC (1). A tag in a sizeof's parentheses is a name of the import now where the headers define its
  struct or union (tagNames: one they only declare has no size, and its macro no constant), and so are an array type's
  brackets in them (the import cache's version is 18). Test: spec `interop/c_macro_struct_size` (a struct's, a union's
  and an array type's size, alone and in an ioctl number's macro, beside a macro of a struct the header only declares;
  on the previous kpp "'CS_PAIR_SIZE' is not declared"). The 26 object-like ioctl numbers that SDL3's sources use (19 of
  them no constant before) are C's values, gcc's with the system's headers (in which `__signed__`, which kpp's C import
  does not read yet, was spelled `signed`). SDL3's kpp check went from 1,548 errors to 1,518, none of them these, and
  354 after the game's unused-name pass (from 384).
- GCC's other spellings of signed, volatile and const in a C header (2026-12-01): Linux's asm-generic/int-ll64.h
  declares its signed types `typedef __signed__ int __s32;`, and kpp's C import read `__signed__` as a name, so that
  __s8 ... __s64 were no types and a struct with a member of one had no layout: linux/input.h's input_event, which
  SDL3's evdev code reads ("the layout of input_event: the member value (`__s32 value`) names '__s32', which is not
  declared"), and V4L2's v4l2_buffer, whose size VIDIOC_QBUF holds. drm.h's `__volatile__ unsigned int lock;` was the
  same. A C header's `__signed__`, `__signed`, `__volatile__`, `__volatile`, `__const__` and `__const` are those
  keywords now. Test: spec `interop/c_gnu_alternate_keywords` (each spelling, in typedefs, a struct's members and an
  inline function's parameter, with C's sizes and signs; on the previous kpp "'ga_s8' is not declared"). SDL3's kpp
  check did not show it: a check lays out its structs in code generation, which it does not run while the front end has
  errors ("no code generated"). The 26 object-like ioctl numbers of SDL3's sources are C's values with the system's
  headers as they are now, and input_event's size and members C's.
- A struct, a union or an enumeration defined in a struct (2026-12-01, 64 of SDL3's kpp check's 1,497 errors, with its
  trial config's Steam storage functions written in place). C declares its tag, and an enumeration's enumerators, in the
  scope around the outermost struct, the file's; kpp, as C++, in the struct's. SDL3's Linux joystick driver has `struct
  hwdata_hat { int axis[2]; } *hats;`, `struct axis_correct` and `struct hat_axis_correct` in its struct
  joystick_hwdata, which its functions name (`struct axis_correct *correct = &joystick->hwdata->abs_correct[i];`:
  "axis_correct is only declared"), and its evdev code an unnamed enumeration in an unnamed struct in
  SDL_evdevlist_item, `struct { enum { EVDEV_TOUCH_SLOTDELTA_NONE = 0, ... } delta; ... } *slots;`, whose enumerators
  were declared nowhere kpp looks. The conversion writes such a definition before the outermost struct, and before the
  comment lines on it, `private` as that one, and its name where it was (cHoistNestedDefinitions); an unnamed
  enumeration's member gets its first enumerator's type, `decltype(EVDEV_TOUCH_SLOTDELTA_NONE) delta;`, and GCC's
  attributes after a definition's closing brace, the class's, go with it. An unnamed enumeration in a struct with a
  name stays that struct's, written qualified where it is used (connectdata::TRNSPRT_TCP), in a struct defined in
  another too; a cast to its type, C's conversion of an integer given to it, wrote the parser's name of it, which no
  program has ("'__anon176_251081273' is not declared", 2 in SDL3's X11 code), and writes
  `decltype(x11_SDL_WindowData::X11_SIZE_MOVE_EVENTS_DISABLE)` now. Test: cppinput case `c_struct_defined_in_a_struct.c`
  (structs, a union and enumerations in a struct and in a struct in one, an unnamed enumeration in an unnamed struct,
  casts to unnamed enumerations, #pragma pack and GCC's packed attribute; the previous converter's conversion does not
  build, "hat is only declared"). The 16 C libraries', sdl-mixer's and the C++ libraries' conversions are
  byte-identical; curl's writes two structs at file scope, http.h's struct back and urldata.h's
  dynamically_allocated_data, and its kpp check stays clean. SDL3's kpp check went from 1,497 errors to 1,433, none
  new, and 269 after the unused pass (from 333).
- A void* given to a pointer to an unnamed struct (2026-12-01, 2 of SDL3's kpp check's errors): kpp, as C++, asks for
  the cast C's conversion makes, and the conversion wrote the parser's name of the struct in it, which no program has:
  SDL3's evdev code's `item->touchscreen_data = SDL_calloc(1, sizeof(*item->touchscreen_data));`, whose member is
  `struct { ... } *touchscreen_data;` ("'__anon20_484172308' is not declared"), and its slots in it. The cast names the
  type by what the value is assigned to, as the conversion writes that, `(decltype(item->touchscreen_data))`, once the
  edits inside it are known (cDecltypeCasts); elsewhere, an argument's or a return value's, it stays an error. Test:
  cppinput case `c_void_pointer_given_to_a_pointer_to_an_unnamed_struct.c` (calloc's result and a function's void*,
  through `.` and `->`, a pointer to a const one too; the previous converter's conversion does not build). The other
  conversions are byte-identical.
- A system header's macros of type words and qualifiers (2026-12-01, 86 of SDL3's kpp check's errors): X11's Xlib.h
  has `#define Bool int` and `#define Status int`, its Xfuncproto.h `#define _Xconst const`, and SDL3's X11 code names
  them in its declarations (`static Bool isMapNotify(...)`, `Status status = 0;`) and in the arguments of its
  SDL_X11_SYM, which declares each Xlib function it loads (`SDL_X11_SYM(int, XStoreName, (Display *a, Window b,
  _Xconst char *c), ...)`). The conversion kept the names, of which kpp's C import declares nothing the converted code
  could name: "'Bool' is a variable, not a type", and `_Xconst char *c` a parse error that left the function types
  with such a parameter undeclared ("'SDL_DYNX11FN_XStoreName' is not declared"). Now:
  - system-macros.py keeps a system header's object-like macro of type words and qualifiers (const, volatile, void,
    char, short, int, long, float, double, signed, unsigned) that the library's code names, but stdbool.h's bool,
    true and false, which the conversion writes as kpp's; one that kpp's C import has otherwise is an error of the
    script, as the converted code compiles against the import's declarations.
  - the converter writes such a macro out where a file that reaches it names it (systemTypeMacros: those of the
    file's defines that a system header gave), its words read by the parse in the name's place where they fit
    (`_Xconst char *c` is `const char *c` to it), and in the expansions of the file's macros; a header of the
    library's has the ones of the files whose #include lines reach it, for the parse too (SDL3's xsettings-client.h
    names Bool and includes nothing; its declaration of xsettings_client_process_event is the definition's, and goes,
    as it did while both were Bool; two includers that differ are an error, as the header is converted once).
  Test: cppinput case `c_system_type_macros/` (Bool, Status and _Xconst given to stddef.h in the case's system
  headers: in declarations, a function pointer's, a cast, sizeof, a local macro's arguments, before and after what
  they qualify, and in a header that includes nothing, whose declaration of a function main.c defines goes; the
  previous converter's conversion fails, "expected ';' after expression"). The 16 C libraries', sdl-mixer's, curl's
  and the C++ libraries' conversions are byte-identical (curl's and sdl-mixer's code names none of their system
  headers' type macros). SDL3's, with its system-macros-linux.txt written again (27 `#define _Xconst const`), changes
  in 8 of its X11 files, and its kpp check went from 1,431 errors to 1,345, none new, and 181 after the unused pass
  (from 267).
- MMX's __m64 (2026-12-01, 21 of SDL3's kpp check's errors): SDL3's alpha blitters of 16-bit surfaces (SDL_blit_A.c's
  Blit565to565SurfaceAlphaMMX and Blit555to555SurfaceAlphaMMX) are compiled where the compiler has MMX, as clang
  has on x86-64 (MSVC's x64 build leaves them out), and its audio resampler stores half an __m128 through an __m64
  pointer (`_mm_storel_pi((__m64 *)dst, out)`): "'__m64' is not declared", as kpp's C import leaves out a C header's
  vector typedefs. __m64 is the compiler's own type now, two int32 lanes, and the code generator builds MMX's
  operations (the set forms, conversions, sums wrapping and saturating, products, bitwise ones, shifts, unpacks,
  packs, compares, _mm_empty) and SSE's _mm_storel_pi, _mm_storeh_pi, _mm_loadl_pi and _mm_loadh_pi, with no MMX
  register; a vector given to a vector of another size is an error of its own. Test: spec `interop/mmx_operations`
  (each prints what the same code built by clang 19 prints, at -O0 and -O2) and
  `interop/mmx_vector_of_another_size_is_error`. SDL3's conversion is byte-identical, and its kpp check went from
  1,277 errors (with the trial config's private-names.txt and SDL_INTERNAL) to 1,256, none new, and 92 after the
  unused pass (from 113).
- Functions declared through their type's typedef, and attributes on lines of their own (2026-12-01, 29 of SDL3's kpp
  check's errors): SDL3's evdev keyboard code declares its key handlers through a typedef of their function type whose
  name is in parentheses, `typedef void(k_handler_fn)(SDL_EVDEV_keyboard_state *kbd, ...);`, then `static k_handler_fn
  K_HANDLERS;`, K_HANDLERS a macro of their names. The conversion glued the name to the type (`voidk_handler_fn`),
  wrote such a declaration `private ;` (and `extern "C"  = {};` where it was not static; curl's openssl.c had two,
  `static Curl_recv ossl_recv;`), and kept the macro's, whose functions were then declared twice. Now the typedef is a
  using of the function type, its name in parentheses or not (stb_image_resize's `typedef float
  (stbir__kernel_fn)(float x, float scale);` too, which stayed a typedef), and such a declaration goes as a forward
  declaration does, to its `;`, its names written or a macro's. SDL_stretch.c has `#ifdef __clang__
  __attribute__((noinline)) #endif static void get_scaler_datas(...)`, whose conversion wrote the `private` of its
  static after the attribute: "expected declaration". kpp reads attributes before `private` as C++ reads them before
  `static`, the declaration's (design.md 15), and the conversion writes `private` before an attribute line just above
  the declaration. A forward declaration that goes takes its attributes with it, those on the lines above it and those
  apart from it by a blank line, a comment or a preprocessor line, which stayed and would be the next declaration's.
  Tests: cppinput cases `c_function_typedef_declarations` and `c_attribute_lines_before_declarations` (the previous
  converter's conversions fail, "the declaration declares nothing" and "expected declaration"), spec
  `kpp/private_after_attributes`. Of the 16 C libraries' conversions only stb_image_resize's changes, its two typedefs
  (its harness prints C's bytes in debug and release); curl's loses openssl.c's two `private ;`, sdl-mixer's and the
  C++ libraries' are byte-identical. SDL3's kpp check went from 1,256 errors to 1,227, none new, and 63 after the
  unused pass (from 92).
- GCC's atomic and memory builtins (2026-12-01, 18 of SDL3's kpp check's errors): on Linux SDL3's SDL_atomic.c and
  SDL_spinlock.c call `__sync_bool_compare_and_swap`, `__sync_fetch_and_add`, `__sync_lock_test_and_set`,
  `__sync_lock_release`, `__atomic_load_n`, `__atomic_exchange_n` and `__atomic_thread_fence` (its Windows build
  MSVC's _Interlocked functions), and SDL_memcpy, SDL_memmove and SDL_memset `__builtin_memcpy` and its kin: "is not
  declared", as clang declares them itself. The memory ones are declared by the import beside the others; the atomic
  ones, generic over what their first argument points to, are names the walker types by what they give, and the code
  generator builds every __sync_ and __atomic_ operation on an integer or a pointer of 1 to 8 bytes as clang does
  (design.md, "GCC's atomic and memory builtins"). Specs `interop/gcc_atomic_builtins` (each operation prints what
  clang 19 builds of the same code prints, at -O0 and -O2), `interop/gcc_atomic_order_refused_is_error` and
  `interop/gcc_memory_builtins`. The library conversions are byte-identical, and SDL3's kpp check went from 1,227
  errors to 1,209, none new, and 45 after the unused pass (from 63).
- GCC's aligned attribute after an array's bounds (2026-12-01, 6 of SDL3's kpp check's errors): SDL3's SDL_stb.c holds
  stb_image, whose STBI_SIMD_ALIGN is written out for GCC and clang on Linux, `short data[64]
  __attribute__((aligned(16)));`: "expected ';' after declaration" in kpp code and in the C the converter reads, where
  only an imported header took an attribute after the bounds. It is the declarator's alignment there, as after its
  name (design.md, GCC's packed and aligned attributes). Spec `classes/gcc_aligned_attribute_after_array_bounds` (a
  local, a global and a member, laid out as clang 19 lays them out), cppinput case
  `c_aligned_attribute_after_array_bounds`. The library conversions are byte-identical; SDL3's kpp check, with Vulkan's
  Xlib and xcb surfaces in the trial configuration's import defines on Linux and FreeBSD (12 errors fewer, 1,197), went
  to 1,191 errors, none new, and 27 after the unused pass (from 33).
- A compound literal whose braces a macro holds (2026-12-01, 2 of SDL3's kpp check's errors): SDL_gpu_vulkan.c's
  `return (VkComponentMapping)IDENTITY_SWIZZLE;`, the macro a brace list, which the converter's parse reads as a cast of
  a name, kept its parentheses when the macro was written out at its use, `(VkComponentMapping){ ... }`, "expected ';'
  after return". They go as a compound literal's do, `VkComponentMapping{ ... }` (cCompoundLiteralOfMacro). Cppinput
  case `c_compound_literal_of_a_macro`. The library conversions are byte-identical; SDL3's kpp check went from 1,191
  errors to 1,189, none new, and 25 after the unused pass (from 27).
- A global that the definition of its file's own struct or union declares (2026-12-01, 2 of SDL3's kpp check's
  errors): e_exp.c's `union { Uint64 u64; double d; } inf_union = {...};` was `private extern "C" union { ... }
  inf_union`, the union's `private` and the variable's C linkage, which kpp refuses together. Such a variable is its
  file's, as the type is, with kpp's linkage: no other file can declare it without the type. One declared apart from
  the definition keeps C's linkage (a header's extern declaration names it). Cppinput case `c_variables_of_a_file_type`.
  The library conversions are byte-identical; SDL3's kpp check went from 1,189 errors to 1,187, none new, and 23 after
  the unused pass (from 25).
- Statics that a macro's use at file scope declares (2026-12-01, 3 of SDL3's kpp check's errors): SDL3's Vulkan
  renderer and GPU driver each declare the loader's function pointers with `#define VULKAN_GLOBAL_FUNCTION(name) static
  PFN_##name name = NULL;`, used in a list of uses (VULKAN_FUNCTIONS()) or an included one, and the uses were written
  out with their `static`, which kpp reads as the program's name: "'vkCreateInstance' is declared here and at ...". In
  a file whose statics are its own, a `static` beginning a declaration of such an expansion is written `private`, as
  one the parse reads is (cPrivateStatics); a header's stays, and so does one inside a function the expansion defines.
  The declaration after such a use without a `;` began at the use, which the parse read as a macro before its type, so
  that its `static` stayed and a global's `extern "C"` was not written (sdl-mixer's SetTrackOutputStreamFormat after
  its CHECKTAGPLUSPARAM uses, zstd's HUF_decompress1X1_usingDTable after HUF_DGEN): a use in capitals of a
  function-like macro whose body ends a statement or declaration (CMacros::functionStatement) is a declaration of its
  own there, as a statement macro's use is in a function (cStatementMacroEnds). Cppinput case
  `c_file_scope_macro_statics`. Of the library conversions only sdl-mixer's SDL_mixer.c and zstd's huf_decompress.c
  change, as described (zstd's kpp check is unchanged); SDL3's kpp check went from 1,187 errors to 1,184, none new,
  and 20 after the unused pass (from 23).
- Integer operations narrowed in braces (2026-12-01, 3 of SDL3's kpp check's errors): SDL3's SDL_hidapi_gip.c builds a
  packet's bytes as `Uint8 buffer[] = { ..., header->flags & GIP_FLAG_SYSTEM, ..., fragment_offset >> 24, ...,
  bytes_remaining >> 8 }`, values that are an unsigned int, a Uint32 and an int in C, which converts them to the
  element's type as an assignment would. The conversion knew no type for an operator's value and wrote them as they
  were, and kpp's brace initialization refuses the narrowing of a value that is not a constant, as C++'s does: "a brace
  initialization narrows ... to uint8". An operator's value has the type C gives it now (cIntegerTypeOfValue: a
  shift's its promoted left operand's, an arithmetic or bitwise operator's its promoted operands' after the usual
  arithmetic conversions, a macro constant's by its text), one whose operands' types are not known is an int at least,
  and a value that narrows is cast to the element's type, `(Uint8)(fragment_offset >> 24)`. A constant (literals,
  enumerators and macro constants under operators, cConstantInteger) stays as it is written, as kpp takes one where it
  fits. Cppinput case `c_integer_operations_narrowed_in_braces`. The library conversions are unchanged; SDL3's kpp
  check went from 1,184 errors to 1,181, none new, and 17 after the unused pass (from 20).
- Enumerators that two headers' enumerations declare (2026-12-01, 3 of SDL3's kpp check's errors): SDL3's OpenGL
  and Vulkan renderers each have a header of their shaders, SDL_shaders_gl.h's `typedef enum { SHADER_INVALID = -1,
  SHADER_NONE, SHADER_SOLID, ..., NUM_SHADERS } GL_Shader;` and SDL_shaders_vulkan.h's `typedef enum { SHADER_SOLID,
  SHADER_RGB, ..., NUM_SHADERS } VULKAN_Shader;`, which only the renderer's own files include. C declares the
  enumerators in each translation unit that includes the header, kpp once for the program: "'SHADER_SOLID' is declared
  here and at SDL_shaders_gl.kpp:30". An enumeration of a header one of whose enumerators another header's enumeration
  declares has each of its enumerators named after its header's directory (vulkan_SHADER_SOLID, opengl_SHADER_INVALID),
  as a struct each driver defines is (cDriverTags), in the files that read the header and in a header that only such
  files read, a struct's array bound too (`VkShaderModule vertexShaderModules[NUM_SHADERS];`). All of its enumerators,
  so that a name is written alike on each platform whose conversion has such headers: on Windows the Direct3D
  renderers' declare SHADER_NONE as OpenGL's does, Vulkan's does not. A file that reads one name of two is an error, as
  C's is. Cppinput case `c_enumerators_of_two_headers`. The library conversions are unchanged; SDL3's kpp check went
  from 1,181 errors to 1,178, none new, and 14 after the unused pass (from 17).
- C headers' names that are C++ keywords (2026-12-01, 4 of SDL3's kpp check's errors): Xlib's Visual and
  XVisualInfo name their visual's class `int class;` (`c_class` for a C++ compiler), which SDL3's X11 driver reads,
  `vinfo->class == DirectColor`, converted `vinfo->class_` as every C name that is a C++ keyword is; kpp's C import
  read the keyword as the end of the member's declaration and could not read the structs: "XVisualInfo has no member
  'class_'". The import names such a name as the conversion does, with a `_` after it (cImportKeywordsAsNames, the
  converter's list of C++'s keywords that C has not), which also gives Xlib's `int new;` (XColormapEvent) and
  libdrm's `void *virtual;` (design.md 5, spec interop/c_names_that_are_cpp_keywords). The library conversions are
  unchanged; SDL3's kpp check went from 1,178 errors to 1,174, none new, and 10 after the unused pass (from 14).
- System macros that are calls, members' paths or another macro's name (2026-12-01, 6 of SDL3's kpp check's errors):
  glibc's signal.h `#define SIGRTMIN (__libc_current_sigrtmin ())` and SIGRTMAX, from which SDL3's evdev keyboard code
  counts the signals it may take (`for (i = SIGRTMIN + 2; i <= SIGRTMAX; ++i)`), linux/input.h's `#define
  input_event_sec time.tv_sec`, which its evdev code reads as `event->input_event_sec`, and glibc's bits/endian.h
  `#define __BYTE_ORDER __LITTLE_ENDIAN`, which SDL_endian.h's SDL_BYTEORDER names and its X11 framebuffer code
  compares. The conversion kept the names, of which kpp's C import declared nothing: "'SIGRTMIN' is not declared",
  "input_event has no member 'input_event_sec'", "'__BYTE_ORDER' is not declared". Now:
  - system-macros.py keeps a system header's object-like macro that the library's code names whose body calls a
    function kpp's C import declares after the header (not a function-like macro: linux/hidraw.h's HIDIOCGRDESCSIZE,
    `_IOR('H', 0x01, int)`, is a constant of the import; nor a compiler's builtin: glibc's INFINITY, which kpp's clib
    declares) or is a member's path, but errno, which the conversion writes as kpp's, and C's streams; the functions
    such a body calls get `declare` lines, and one that the import has otherwise is an error of the script, as for
    type macros.
  - the converter writes such a macro out where a file that reaches it names it, after `.` and `->` too, as C expands
    it (systemExpressionMacros: a call of a function a `declare` line declares, or a member's path), and a header of the
    library's has the ones of the files whose #include lines reach it, as type macros are. glibc's sa_handler and
    st_mtime come so too, as the converter's own table of member macros writes them.
  - kpp's C import makes a constant of a reserved name's macro that names another macro, where that one is a constant
    (design.md 5, spec interop/c_internal_macro_naming_another_is_a_constant; the import cache's version is 19).
  Test: cppinput case `c_system_expression_macros/` (SIGRTMIN and SIGRTMAX glibc's calls on Linux, a member's path on
  both platforms through `.` and `->`; errno and INFINITY stay as they were; the previous converter keeps the names,
  "'SIGRTMIN' is not declared"). The library conversions are unchanged; SDL3's, with its system-macros-linux.txt
  written again (SIGRTMAX, sa_handler, st_mtime and two `declare` lines more), changes in those 3 lines, and its kpp
  check went from 1,174 errors to 1,168, none new, and 4 after the unused pass (from 10).
- Macros that define functions (2026-12-01, SDL3's kpp check's last 3 errors after the unused pass): SDL_egl_c.h's
  `#define SDL_EGL_CreateContext_impl(BACKEND) SDL_GLContext BACKEND##_GLES_CreateContext(SDL_VideoDevice *_this,
  SDL_Window *window) { return SDL_EGL_CreateContext(_this, window->internal->egl_surface); }`, and its MakeCurrent
  and SwapWindow, which the KMS/DRM, X11 and Windows drivers use at file scope (`SDL_EGL_CreateContext_impl(KMSDRM)`).
  The conversion wrote such a use as the expansion's text, which it did not convert as code: SDL_WindowData, which
  each driver defines, was not cast to the driver's struct as in the driver's own functions ("SDL_WindowData is only
  declared (no definition in the program): it has no member 'egl_surface'"), a void* given to an object pointer was
  not cast, and a use with a `;` after it "declares nothing". Now a C library's function-like macro whose body defines
  functions (words, a name, its parameters and braces; not a statement's `if (...) { }` or `do { } while (0)`) is
  written out where the library uses it, a line at file scope that is its name and arguments, as C expands it (`#` and
  `##` too, the body's comments kept), before the conversion reads the files (writeOutCFunctionMacros, beside
  spellCStaticAsserts): its functions are converted as the file's own are,
  `((kmsdrm_SDL_WindowData *)window->internal)->egl_surface`, `extern "C"`, and the header's prototypes are no longer
  kept beside them. A macro the library defines twice (under #if, or in two files) is expanded by the conversion as
  before, which knows the definition a use reads. Test: cppinput case `c_macros_defining_functions/` (a header's macro
  whose function reads a driver's struct, a file's macro with a void* initialization, `#`, `##`, variadic arguments and
  their spelling, a comment among the arguments, literals' spaces, a macro defined twice; the previous converter's
  output does not compile, "DriverData is only declared", or does not convert, "declares nothing");
  `c_file_scope_macros_defining_functions` and `c_file_scope_macro_statics` convert their macros' functions as written
  ones now (X11_MakeCurrent `extern "C"`, its declaration dropped; `next` is nextOfmain, as a static function named as
  a library function is). The library conversions are unchanged (sdl-mixer's marked conversion has its
  CHECKPARAMFUNC functions unmarked, the merged one is the same); SDL3's changes in those 3 functions and 3 prototypes,
  and its kpp check went from 1,168 errors to 1,165, none new. After the unused pass it has none before code
  generation, whose checks find 149: 69 void* not cast to an object pointer and 17 between void* and function
  pointers, 21 integers not cast to an enumeration, 8 gotos past an initialization, 8 inline asm statements, 5 const
  char* given to a char*, 15 in the SSE intrinsics of the imported headers and 6 more.
- A library's null pointer as a cast (2026-12-01, 40 of SDL3's 149 code generation errors): vulkan_core.h's
  `#define VK_NULL_HANDLE ((void*)0)`, which SDL3's Vulkan code gives its handles, pointers to structs it never
  defines (`VkSwapchainKHR` is a `struct VkSwapchainKHR_T *`): `rendererData->swapchain = VK_NULL_HANDLE;`,
  `return VK_NULL_HANDLE;`, and VULKAN_GLOBAL_FUNCTION's `vkGetInstanceProcAddr(VK_NULL_HANDLE, #name)`. The
  conversion wrote the expansion, a void* that kpp does not convert to the handle's type without a cast ("a pointer
  (void*) does not convert to VkSwapchainKHR_T* without a cast"); a macro's expansion gets no cast. A use of a
  library's object-like macro whose body is a cast of 0 to void* (`((void*)0)`, `(void *) 0`) is nullptr now, in the
  text and inside another macro's expansion (cLibraryNullPointer), as one of 0 named *NULL is (zlib's Z_NULL); a
  system header's stays, which kpp's C import has and another platform defines otherwise (glibc's RTLD_DEFAULT is
  `((void *) 0)`, FreeBSD's `((void *) -2)`). Test: cppinput case `c_null_pointer_cast_macros/` (the previous
  converter's output: "a pointer (void*) does not convert to thing_T* without a cast"). The library conversions are
  unchanged; SDL3's changes in the 200 uses of VK_NULL_HANDLE, and code generation's errors after the unused pass went
  from 149 to 109, and to 107 after a nullptr pass as convert.cmd's (SDL3's runner had none: a `= { 0 }` of a struct
  whose first member is a handle, which had an error before it in its function).
- Calls through a pointer to a function (2026-12-01, 14 of SDL3's 107 code generation errors): hidapi's devices in
  SDL3 keep the backend's `void *device` beside a table of the backend's functions, which take its `hid_device *`,
  and call them as `device->backend->hid_close(device->device)`. C converts each argument to the pointer's parameter
  as it converts a function's; the conversion converted a direct call's arguments only ("a pointer (void*) does not
  convert to hid_device_* without a cast"). A call through a pointer to a function, a variable's, a parameter's, a
  struct member's, an array's element or a dereferenced one, has its arguments converted to the pointer's parameters
  as a function's are (cConvertThroughPointer): the void* to the object pointer, an int to the enumeration, an
  integer division to a double. Test: cppinput case `c_calls_through_function_pointers.c` (the previous converter's
  output: "a pointer (void*) does not convert to thing_* without a cast"). The library conversions are unchanged;
  SDL3's changes in those 14 calls, and code generation's errors went from 107 to 93.
- void* and pointers to functions (2026-12-01, 16 of SDL3's 93 code generation errors): C compilers convert each to
  the other, an extension of C that POSIX's dlsym needs (its void* is the function's address). SDL3's
  SDL_LoadFunction returns `dlsym(handle, name)` as its SDL_FunctionPointer, which its callers keep in a `void *`
  (`*addr = SDL_LoadFunction(handle, fn);`), SDL_qsort gives its comparison function to SDL_qsort_r as the
  `void *userdata`, and the gtk tray gives a function's name to g_signal_connect's `void *` handler, through a
  pointer. The conversion wrote them as they were, which kpp refuses ("a pointer (void*) does not convert to void()*
  without a cast"). cConvertPointer casts either to the other as it casts a void* to an object pointer, a function's
  name (`f`, `&f`) as a pointer to it; a target that is a pointer to a function of no typedef's name, which the cast
  could not spell, stays an error. Test: cppinput case `c_void_pointers_and_function_pointers.c` (the previous
  converter's output: "a pointer (void*) does not convert to void()* without a cast"). The library conversions are
  unchanged; SDL3's changes in those 16 places and 2 more where a function had an error before, and code
  generation's errors went from 93 to 78 (a goto past an initialization in the gtk tray's function shows now).
- Integers given to an enumeration (2026-12-01, 14 of SDL3's 78 code generation errors): SDL3's X11 driver keeps its
  window's pending operations as bits of an anonymous enumeration, `data->pending_operation |= X11_PENDING_OP_MOVE;`,
  `&= ~X11_PENDING_OP_MOVE;`, which C reads as `x = x | v`, the int converted back to the enumeration as on
  assignment, and its pen events give a Uint32 to the event's SDL_EventType, `event.pproximity.type = event_type;`.
  kpp, as C++, asks for the cast ("a value of type int32 does not convert to the enumeration __anon... without a
  cast"), which the conversion wrote for a value of C's own integer types, not of a typedef of a system header's
  (stdint.h's uint32_t, which SDL's Uint32 is), nor for stdbool.h's true and false or a compound assignment. A value
  of a type exactIntegerName names (uint8_t to uint64_t, size_t, through the library's typedefs) and true and false
  are integers to the C walk now (cArithmeticOf), and a compound assignment to an enumeration in a statement is
  written as C reads it, `x = (decltype(x))(x | v)`, as a step by ++ or -- is (cEnumerationCompoundAssignment, an
  operand that is a name or a chain of members of one). Test: cppinput case `c_enumerations_given_integers.c` (the
  previous converter's output: "a value of type uint32 does not convert to the enumeration EventType without a
  cast"). The library conversions are unchanged; SDL3's changes in 33 lines, and code generation's errors went from
  78 to 64 (with `SDL_UpdateFullscreenMode(window, (SDL_FullscreenOp)false, false)`, in a function whose first error
  was a compound assignment's).
- Gotos past an initialization (2026-12-01, 9 of SDL3's 64 code generation errors): a goto that jumps forward past a
  local's initialization into its scope, to the cleanup at the function's end (SDL3's portal dialog: `if
  (!signal_id) goto incorrect_type; ... SignalCallback *data = SDL_malloc(...); ... incorrect_type: ...`). C allows
  it, the local holding no value at the label; C++ makes it ill-formed ([stmt.dcl] 3), as kpp does ("the goto to
  incorrect_type skips the initialization of a variable in scope at the label"). The local's declaration is written
  as a declaration and an assignment, `SignalCallback *data; data = ...;`, which the goto jumps past as C++ does past
  a scalar's without an initializer (kpp gives it zero, where C leaves it indeterminate): cGotosPastInitializations,
  for a declaration of one local in a block whose initializer is no braces and whose type is no array and has no
  const of its own; any other stays an error of kpp's. Test: cppinput case `c_gotos_past_initializations.c` (the
  previous converter's output: "the goto to cleanup skips the initialization of a variable in scope at the label").
  The library conversions are unchanged; SDL3's changes in the 20 declarations its gotos jump past, and code
  generation's errors went from 64 to 55.
- String literals given to a pointer to non-const (2026-12-01, 4 of SDL3's 55 code generation errors): C types a
  string literal char[N], whose characters the program must not change but may point to as a `char *`, which SDL3
  does for a default or a name it keeps: `char *title = window->title ? window->title : "";`, `info.path =
  "nintendo_joycons_combined";`, X11's `atom_names[1] = "_XSETTINGS_SETTINGS";`. kpp types it as C++ does, const
  char[N] ("a pointer (const char*) does not convert to char* without a cast"). cConvertPointer casts a string
  literal, or a conditional one of whose values is one (cStringLiteral), given to a pointer to non-const, an object's
  or void, as it casts a pointer to const given to one. Test: cppinput case `c_string_literals_to_char_pointers.c`
  (the previous converter's output: "a pointer (const char*) does not convert to char* without a cast"). The library
  conversions are unchanged; SDL3's changes in 13 places, and code generation's errors went from 55 to 51 (Xlib's
  XrmGetResource, which SDL3 calls through a pointer its X11_SYM macro declares, stays: the conversion does not see
  the declaration a macro writes).
- SSE operations that clang's headers build from its builtins (2026-12-01, 5 of SDL3's 51 code generation errors): the
  code generator builds each SSE operation by its name, and one it does not build is the C import's body of clang's
  inline function, which it cannot compile where that is a builtin of clang's: SDL3's audio converters'
  `_mm_cmpge_ss` (`__builtin_shufflevector`) and `_mm_cvt_si2ss` (`__a[0] = __b`), its resampler's `_mm_movehl_ps`
  and `_mm_movelh_ps` and its blitter's `_mm_stream_ps` (`__builtin_nontemporal_store`) were "a call that did not
  resolve yet" and "indexing a non-pointer". The code generator builds them with their kin: the compares of the
  lowest lane (`_ss`, `_sd`; the other lanes the first operand's) and the packed ones that negate a compare or ask
  for order, the conversions into the lowest lane, `_mm_move_ss` and `_mm_move_sd`, the streaming stores of a vector
  or an integer (nontemporal, as clang's), the fences and `_mm_pause`, and `_mm_set_epi64x`. Test: spec
  `interop/sse_lowest_lane_compares_conversions_moves_and_streams` (each prints what the same code built by clang 19
  prints, at -O0 and -O2; the previous kpp: "a call that did not resolve yet"). Code generation's errors went from 51
  to 46, none new. SDL3's SSE3, SSSE3 and AVX2 functions (`_mm_hadd_ps`, `_mm_shuffle_epi8`, `_mm_maddubs_epi16`,
  `_mm256_*`) wait for the functions' target attributes: LLVM selects those instructions only in a function whose
  features have them.
- GCC's target attribute, and SDL3's SSE3, SSSE3 and AVX2 operations (2026-12-01, 10 of SDL3's 46 code generation
  errors): SDL3's audio converters and blitters build their SSE3, SSSE3, SSE4.1 and AVX2 code in functions that
  SDL_TARGETING gives the instruction set (`__attribute__((target("ssse3")))`), the rest of the library having
  x86-64's SSE2. kpp's parser skipped the attribute, LLVM selects no haddps, pshufb or packusdw in a function without
  its instruction set ("Cannot select"), and the operations the code generator did not build by name were clang's
  bodies: `_mm_hadd_ps`'s `__builtin_ia32_haddps` ("a call that did not resolve yet"), `_mm256_set_epi32`'s vector
  literal, `_mm256_loadu_si256`'s `__m256i_u` ("a pointer (__m256i*) does not convert to ?* without a cast"). Now:
  - a function's target attribute gives its definition LLVM's "target-features" of the names (`sse4` is SSE4.2,
    `no-avx` takes AVX away), on a free function, a member function and a template alike. A name that is none of
    x86's, `arch=` and `tune=` are errors, and so is the attribute on a variable; on arm64 it gives nothing, as clang
    ignores x86's names there (the game's zstd has its bmi2 functions on Linux, whatever the processor).
  - the code generator builds SSE3's horizontal sums and differences, SSSE3's `_mm_shuffle_epi8` and
    `_mm_maddubs_epi16`, and the AVX and AVX2 integer operations SDL3 uses with their kin (`_mm256_` sets, loads and
    stores, bitwise operations, sums and differences, high multiplies, `maddubs`, packs, `shuffle_epi8` and unpacks,
    each within its 128-bit halves as the instructions are). One of them in a function whose attribute does not give
    it the instruction set is an error, as clang's "requires target feature", and so is a 256-bit vector given or
    returned by value in a function without AVX, which passes it in two SSE registers where AVX passes it in one
    (clang: "changes the ABI"). A lambda has not its function's attribute, as in clang.
  - kpp's inlining of trivial functions leaves a function with the attribute alone; LLVM inlines it only into a
    caller that has its instruction sets.
  - kpp's C++ back end (`--via-cpp`) writes the features as the function's target attribute, and the builtins of the
    new operations and of the earlier ones it did not write (`_mm_cvtsd_ss`, the fences, `_mm_pause`, `_mm_empty`).
  Tests: spec `interop/gcc_target_attribute_gives_a_function_sse3_ssse3_and_sse41` and `interop/avx2_integer_operations`
  (each prints what the same code built by clang 19 prints, at -O0 and -O2; the previous kpp: the errors above), and
  the errors `interop/sse_operation_without_its_instruction_set_is_error`,
  `interop/avx_vector_by_value_without_avx_is_error`, `interop/gcc_target_attribute_names_instruction_sets_is_error`
  and `interop/gcc_target_attribute_is_a_functions_is_error`. (Merged with master on 2026-12-03, where an SSE
  extension's operation gives its function the extension: only AVX's and AVX2's need the attribute, spec
  `interop/avx_operation_without_avx_is_error`, and a 256-bit vector by value is an error between a function with AVX
  and one without, as clang's rule; design.md, "GCC's target attribute".) Code generation's errors went from 46 to 36, none new.
  The game's kpp check on Linux has 0 errors; its zstd's 8 bmi2 functions, which it calls where the processor has
  BMI2, are built with it now, as in its C build.
- GCC's overflow builtins (2026-12-01, 2 of SDL3's 36 code generation errors): SDL_stdinc.h's
  SDL_size_mul_check_overflow_builtin and SDL_size_add_check_overflow_builtin, inline functions that SDL_calloc's
  callers reach through SDL_size_mul_check_overflow, call `__builtin_mul_overflow` and `__builtin_add_overflow`, which
  clang declares itself, generic over their operands' integer types and the one the result goes to: "a call that did
  not resolve yet". The walker types a call to one of them or to `__builtin_sub_overflow` as bool, and the code
  generator builds it as clang does: whether the result, as if computed with integers of no bounds, does not fit the
  integer the third argument points to, where it is stored wrapped (design.md, "GCC's overflow builtins"). Tests:
  spec `interop/gcc_overflow_builtins` (each prints what the same code built by clang 19 prints, at -O0 and -O2,
  through a C header's inline functions as SDL3's and in kpp code; the previous kpp: "'__builtin_add_overflow' is not
  declared") and `interop/gcc_overflow_builtin_of_no_integer_is_error`. Code generation's errors went from 36 to 34,
  none new.
- GCC's asm statement (2026-12-01, 8 of SDL3's 34 code generation errors): SDL_cpuinfo.c reads the processor with
  inline asm (CPU_haveCPUID's `pushfq` and `popfq` around the ID bit into an `=m` output, its cpuid macro's `cpuid`
  into `=a`, `=S`, `=c` and `=d` around a saved rbx, xgetbv as `.byte 0x0f, 0x01, 0xd0`), and SDL_spinlock.c's and
  SDL_timer.c's spin loops pause with `__asm__ __volatile__("pause\n")`. kpp's parser skipped every asm statement,
  and code generation refused it ("codegen does not support the statement kind AsmStmt yet"). Now the parser reads
  GCC's asm statement and the code generator builds it as clang 19 does: LLVM's inline asm with clang's template,
  constraints, clobbers and attributes, its register outputs stored after it (design.md, "GCC's asm statement").
  What clang refuses is an error with clang's message, and what kpp does not build yet (asm goto, MSVC's `__asm`, x86's
  flag outputs, a class in a register, ...) an error until it is. The parser's recovery after a malformed one no
  longer skips the statement after it. Tests: spec `interop/gcc_asm_statements` (each prints what the same code built
  by clang 19 prints, at -O0 and -O2; its 51 asm calls are clang's IR; the previous kpp: "codegen does not support the
  statement kind AsmStmt yet"), `interop/gcc_asm_statement_clang_refuses_is_error`,
  `interop/gcc_asm_statement_forms_are_not_supported_yet` and `interop/gcc_asm_statement_malformed_is_error`. Code
  generation's errors went from 34 to 26, none new.
- Three of C's conversions the conversion did not write (2026-12-01, 3 of SDL3's 26 code generation errors): a void*
  given to a pointer to a function declared without a typedef, whose type cSpelling does not spell (SDL3's tray keeps
  `dlsym(libappindicator, "app_indicator_new")` in its `static AppIndicator *(*app_indicator_new)(...)`), is cast to
  `decltype` of what is assigned, or of the declaration's name, as a pointer to an unnamed struct is; a parameter
  declared as an array is a pointer to its element, as C adjusts it (hidapi's Steam driver gives its `const void *data`
  to `SetFeatureReport(..., const unsigned char uBuffer[65], ...)`); and a conditional that chooses between a pointer
  of the core's declarations to a struct each driver completes and NULL is the core's pointer, cast where the driver's
  code keeps it (X11's `SDL_WindowData *parent_data = parent ? parent->internal : NULL;`). Test: cppinput case
  `c_casts_to_function_pointers_array_parameters_and_driver_conditionals` (the previous converter's output: "a pointer
  (void*) does not convert to int32(int32)* without a cast", "a pointer (const void*) does not convert to const uint8*
  without a cast", "a pointer (DriverData*) does not convert to a_DriverData* without a cast"). The library
  conversions are unchanged; SDL3's changes in 6 lines, and code generation's errors went from 26 to 23, none new.
- A bool cast to a pointer (2026-12-01, 1 of SDL3's 26 code generation errors): SDL_gamepad.c keeps `(const void
  *)true` in a hash table as a set's value, which C++ reads as reinterpret_cast of an integral value, the address 1,
  and code generation refused ("codegen does not support a conversion from bool to const void* yet"). It is built as
  clang builds it, and the conversion without a cast is an error, as C++'s. Tests: spec
  `language/cast_of_a_bool_to_a_pointer` (it prints what the same code built by clang 19 prints, at -O0 and -O2) and
  `language/bool_to_a_pointer_without_a_cast_is_error`. Code generation's errors went from 23 to 22, none new.
- Function-like macros used as statements (2026-12-01, 13 of SDL3's 22 code generation errors): SDL_gpu_vulkan.c's
  TRACK_RESOURCE, a loop and the statements that grow an array with `commandBuffer->array = SDL_realloc(...)` (8
  uses), SDL_qsort.c's PreInsertion and its kin (`first = base;`, a void* assigned to a char*, 3), SDL_x11window.c's
  CHECK_WINDOW_DATA (`return SDL_SetError(...)`, a bool from a function returning an enumeration) and SDL_gtk.c's
  SDL_GTK_SYM, a use of SDL_GTK_SYM2, whose body starts with one of SDL_GTK_SYM2_OPTIONAL (a void* assigned to a
  function pointer). The conversion wrote such a use as its expansion's text, which it did not convert as code ("a
  pointer (void*) does not convert to VulkanBuffer** without a cast"). Now a use of a C library's function-like macro
  that is a statement, where one starts in a function's body, is written out as C expands it there before the
  conversion reads the files (writeOutCStatementMacros, after writeOutCFunctionMacros), where the definition C reads
  there is known: the use's own file #defines the macro before it, under the same #if branches, with no #undef, other
  #define, #include (a file, a system header's too, may define it again) or popped macro between them. The uses of
  such macros that start the expansion's statements are written out too, as C rescans it, and the comments among the
  arguments before or after one are written once, before it. A do/while statement stays a use (the conversion writes
  its body without the wrapper), and so does a macro that names itself, one with __VA_OPT__ or GNU's
  `, ## __VA_ARGS__`, a use with an #if among its arguments, and one whose argument names a macro of the library's
  that C expands before it puts the argument in, where a macro it goes to stringizes or pastes it (`SHOW(LIMIT);` of
  `#define SHOW(x) puts(STR(x));`, which the text written out would make `puts("LIMIT")`). The conversion's own
  expansion stringized a system header's macro there as written, where C expands it first (`SHOW(EINVAL)` wrote
  "EINVAL", where C writes "22"): the next point. Test: cppinput case
  `c_statement_macros_written_out.c` (the previous converter's output: "a pointer (void*) does not convert to Buffer**
  without a cast", "a value of type int32 does not convert to the enumeration Result without a cast" and two more;
  without the check of stringized arguments, `NAME_INTO(name, LIMIT);` is written `strcpy(name, "LIMIT");`);
  `c_case_label_nested_in_a_loop.c` includes a header after its macros, as SDL_blit.h's are a header's, so that its
  uses stay the conversion's expansions. The C++ library conversions are unchanged; the C ones change where their
  files use their own statement macros (zstd, zlib, stb_image, sdl-mixer and curl): the same code, converted as code
  (a printf argument of the specifier's type no longer cast, `size_t const` written `const size_t`, zlib's
  `(charf *)Z_NULL` a nullptr), their errors unchanged. SDL3's changes in 6 files, and code generation's errors went
  from 22 to 9, none new: 8 through the system headers' types and macros (alsa's and pulseaudio's enumerations,
  glibc's __rlimit_resource, X11's CARD8 as an XSettingsType and its None as a pointer, EGL's EGL_NO_CONTEXT as an
  SDL_GLContextState*) and a string literal given to Xlib's XrmGetResource through the pointer SDL's X11_SYM declares,
  which the conversion does not see.
- A system header's or the build's macro in an argument that C expands before a macro it is passed on to stringizes
  or pastes it (2026-12-01): SDL3's `SDL_assert_release(viewport != NULL)`, whose SDL_assert_release(condition) is
  SDL_enabled_assert(condition), which keeps `#condition` as a failed assertion's message. C expands NULL in the
  argument first (C11 6.10.3.1): "viewport != ((void*)0)" with clang's stddef.h, "viewport != ((void *)0)" with the
  UCRT's. The conversion wrote "viewport != NULL": it expanded the library's own macros there, no system header's
  (preExpandedSpelling). Now it expands the system headers' object-like macros that the library's
  system-macros-PLATFORM.txt has for the file (systemObjectsOf; a header's, those of the files that include it, as
  systemTypesOf has them) and the build's (the platform's predefined ones, the UCRT's NULL among them, and the
  library's defines.txt; not one that only `defined` reads, math.h's INFINITY on Windows), and a header's that its
  includers have otherwise is an error where it is stringized or pasted so. Every argument stringized or pasted after
  its expansion in the libraries' conversions (the 16 C ones, sdl-mixer's, curl's, SDL3's) was logged once: this NULL
  is the only system macro among them. A system macro that the file does not list stays as written (system-macros.py
  lists the names the library's #if and #define lines and calls use, and the type and expression macros its code
  names), and the C++ conversions have no system headers' macros to expand. The writer of macros that define
  functions (writeOutCFunctionMacros) leaves a use to the conversion where C expands an argument before a macro it
  goes to stringizes or pastes it, or leaves the macro's own name in its expansion, as the statement writer does
  (CMacroUseChecks): `DEFINE_NAMED(limit_text, LIMIT)` of `#define DEFINE_NAMED(NAME, VALUE) static const char
  *NAME(void) { return STRING_OF(VALUE); }` returned "LIMIT", where C returns "12". Tests: cppinput case
  `c_system_macros_expanded_before_stringizing` (the previous converter's program returns 2, "pointer != NULL") and
  `c_macros_defining_functions` (its "LIMIT", and `answer(answer_and_one)` of a macro named as the function its body
  calls, which C leaves a call: the previous converter wrote `return static int (void) { return answer() + 1; } + 1;`).
  SDL3's conversion changes in that message alone, its code generation's errors 9 as before; the other libraries'
  conversions are unchanged.
- A C library's system headers' typedefs and enumerations (2026-12-01, 6 of SDL3's 9 code generation errors). The
  converter writes the cast that kpp asks for and C leaves implicit where an integer becomes an enumeration, and it
  knew the library's own enumerations only: SDL3's threadprio.c gives an int to glibc's getrlimit, whose parameter is
  an `__rlimit_resource_t`, an enumeration with _GNU_SOURCE; its ALSA and PulseAudio drivers initialize
  snd_pcm_format_t and pa_stream_flags_t with 0, give 0 to pa_context_connect's pa_context_flags_t and an `|` of
  enumerators to pa_context_subscribe's pa_subscription_mask_t (C's `|` is an int); and xsettings-client.c gives X11's
  CARD8, an unsigned char, to SDL's XSettingsType ("a value of type int32 does not convert to the enumeration
  __rlimit_resource without a cast"). Now:
  - system-macros.py writes a `declare` line for each typedef and enumeration of the library's system headers that its
    code names, where its files declare no typedef of the name (SDL_opengl.h has its own of GL/glext.h's PFNGL...PROC
    types), and for those that the `declare` lines' functions and these declarations name, each after those it names,
    as kpp's C import declares them (clang's -ast-print, as for the functions): an enumeration with its enumerators, a
    typedef of a struct or union as `typedef struct X N`, without its members, and not a typedef of a vector or of a
    name that is a word of kpp's (glibc's `typedef int wchar_t`).
  - the converter reads them (FileConverter's cSystemTypes and cSystemEnumerators) and types by them a name of a type
    or an enumerator that the library's files do not declare (cNamedTypeDecl, cSystemEnumeration): an integer given to
    a system enumeration (an initializer, an assignment, `|=`, a system function's argument) gets the cast, and an
    enumerator of it does not, as with the library's own; a system typedef of an integer type is an integer (CARD8). A
    name that is a typedef's and another type's tag is neither (C keeps the two apart, the lookup by name cannot);
    `typedef enum X X` is the enumeration's. A `declare` line that declares nothing of its own, and a name that two of
    them declare, are errors.
  Test: cppinput case `c_system_typedefs_and_enumerations` (on Linux: an int given to getrlimit and to a function
  pointer of its type, an `__rlimit_resource_t` initialized with 0 and with an enumerator, an `|` of two assigned to
  it, a u_char given to the library's enumeration): the previous converter refuses its type lines ("4 of its 5 declare
  lines declare no function of a name of its own"), and without them its output fails kpp's check with that message.
  SDL3's conversion changes in 11 lines and its code generation's errors went from 9 to 4: the 6 are fixed, and one
  that was behind one of them shows (code generation names a function's first error), which the next change fixes. The
  other libraries' conversions are unchanged, curl's and sdl-mixer's with their files written again too.
- An assignment's value where a C library's drivers each complete a struct of the core (2026-12-01): SDL_pulseaudio.c's
  `h = device->hidden = (struct SDL_PrivateAudioData *)SDL_calloc(...)` gives its h, a pointer to its driver's struct,
  the value of an assignment to the core's member, which the converter took for the driver's (an expression's side was
  its own: a local's, a cast's, a member's), so it wrote no cast ("a pointer (SDL_PrivateAudioData*) does not convert
  to pulseaudio_SDL_PrivateAudioData* without a cast"). An assignment's side is now its left side's (cDriverSideOf),
  whose type C gives it. Test: cppinput case `c_struct_each_driver_completes` (its b driver's
  `made = window->internal = ...`; the previous converter's output: "a pointer (DriverData*) does not convert to
  b_DriverData* without a cast"). The library conversions are unchanged; SDL3's changes in that line, and its code
  generation's errors stay 4: one that was behind it shows, pulseaudio's `paspec.format = format;`, an int given to the
  enumeration that a system struct's member is.
- A C library's system headers' structs and unions (2026-12-01, 1 of SDL3's 4 code generation errors): SDL3's
  PulseAudio driver gives an int to `paspec.format`, whose struct pa_sample_spec is PulseAudio's, its format a
  pa_sample_format_t ("a value of type int32 does not convert to the enumeration pa_sample_format without a cast"): the
  converter knew the typedefs and enumerations of the system headers, not the members of their structs. Now
  system-macros.py writes a `declare` line for each struct and union of the library's system headers that its code
  names, by its tag (`struct timeval`) or a typedef's name (`pa_sample_spec`), with its members, as kpp's C import
  declares it (`struct X { ... }` beside `typedef struct X Y`, and `typedef struct { ... } Y` for one without a tag),
  and for the types its members name, but not one that the library defines itself, nor one with a member of a name kpp
  has as a keyword (X11's XVisualInfo's `int class;`), whose members the converter does not know, as before; the
  converter keys a struct's or union's definition by "struct TAG" (C has one namespace of their tags) and finds a
  member of a system header's struct by it (cNamedTypeDecl, cMemberOf): an integer given to a member of a system
  enumeration type, a member given to the library's enumeration and a void* member given to an object pointer get the
  casts, as with the library's own. Test: cppinput case `c_system_struct_members` (on Linux, with _GNU_SOURCE: an int
  given to fcntl.h's f_owner_ex's `enum __pid_type type`, a void* of sys/uio.h's iovec and of sys/epoll.h's
  epoll_event's union epoll_data_t, stdlib.h's div_t's rem given to the library's enumeration): the previous converter
  refuses its struct lines, and without them its output fails kpp's check ("a value of type int32 does not convert to
  the enumeration __pid_type without a cast"). SDL3's conversion changes in that line and in ALSA's table of
  `enum snd_pcm_chmap_position` initialized with 0, now `(snd_pcm_chmap_position)0`, and its code generation's errors
  went from 4 to 3, none new. The other libraries' conversions are unchanged, curl's and sdl-mixer's with their files
  written again too (curl's has 40 struct and union definitions).
- A C library's system headers' macros of an integer 0 (2026-12-01, 1 of SDL3's 3 code generation errors): SDL3's X11
  toolkit tests `data->ctx == None` of a GC, a pointer, and X11's X.h has `#define None 0L`, which C takes for a null
  pointer constant there (C11 6.3.2.3) and kpp's C import has as an integer constant, which is no pointer ("an integer 0
  is no pointer: write nullptr (design.md 4)"); the nullptr pass (fix-null.py) writes nullptr for a literal 0 only. Now
  the converter writes nullptr for a system header's object-like macro whose body is an integer 0 (zeros and a suffix,
  in parentheses or not) where the code gives it to a pointer or compares it with one (an initializer, an assignment, a
  return value, an argument of the library's functions and of the system's, either side of `==` and `!=`:
  cZeroMacroToNullPointer), and leaves it where that is an integer (X11's XIDs: `Window window = None;`);
  system-macros.py lists such a macro where the code names it (zero_macro), as it does the type and expression macros.
  Test: cppinput case `c_system_zero_macro_as_null_pointer` (on Linux: None given to a pointer, compared with one either
  way round, returned as one, given to a function's pointer parameter, and given to a Window): the previous converter's
  output fails kpp's check ("an integer 0 is no pointer: write nullptr"). SDL3's conversion changes in that line, and
  its code generation's errors went from 3 to 2, none new. The other libraries' conversions are unchanged, curl's,
  sdl-mixer's and SDL3's with their files written again too (SDL3's lists 43 more macros, `#define Success 0` and
  `#define CurrentTime 0L` among them, curl's 9).
- A C macro constant whose expansion is a cast to a typedef's name (2026-12-01, 1 of SDL3's 2 code generation
  errors): SDL3's kmsdrm driver gives SDL_egl.h's EGL_NO_CONTEXT, `#define EGL_NO_CONTEXT EGL_CAST(EGLContext,0)` as
  Khronos's headers have it, to an SDL_GLContext, a pointer to a struct. C types the use by its expansion,
  `((EGLContext) (0))`, a void*, which it converts to any object pointer; kpp asks for the cast ("a pointer (void*) does
  not convert to SDL_GLContextState* without a cast"). The converter writes the macro out at its uses, as every macro
  constant of a C library, but typed nothing by it: the parse reads its name as a name it does not know. Now the C walk
  types such a name by its text (cMacroTextAt, with the function-like macros it calls expanded too, as C does:
  preExpandedSpelling) where that is a cast to a typedef's name of the whole of one operand (`((T) (x))`, `(T)x`:
  cMacroCastType), the library's typedef of the name (cLibraryTypedefs, beside cLibraryCallees) or, where it has none,
  a system header's (cSystemTypes); the void* then gets the cast any other does (cConvertPointer). Test: cppinput case
  `c_macro_cast_to_pointer` (EGL's cast macro given to a pointer to a struct in an initializer, an argument, an
  assignment and a return value, and to its own type, which takes no cast; on Linux, a cast to glibc's timer_t, a void*,
  too): the previous converter's output fails kpp's check with that message. SDL3's conversion changes in that line,
  `(SDL_GLContext)((EGLContext) (0))`, and its code generation's errors went from 2 to 1, none new. The other libraries'
  conversions are unchanged.
- Declarations that a C macro's expansions make at file scope (2026-12-01, SDL3's last code generation error):
  SDL_x11dyn.h declares a pointer to each X11 function SDL calls with its SDL_X11_SYM,
  `#define SDL_X11_SYM(rc, fn, params) typedef rc(*SDL_DYNX11FN_##fn) params; extern SDL_DYNX11FN_##fn X11_##fn;`,
  whose uses SDL_x11sym.h lists (in place there: in-place-includes.txt). SDL_x11modes.c gives the literal "Xft.dpi" to
  X11_XrmGetResource's `char* str_name` (SDL_x11sym.h's prototype; Xlib's has a const char*), which C converts and kpp
  asks a cast for ("a pointer (const char*) does not convert to char* without a cast"). The parse reads each use as a
  macro's, whose expansion the conversion writes out, so its declarations were in none of the files the C walk reads,
  and the call had nothing to convert its arguments by. Now the conversion reads them: in each C text as the
  configuration preprocesses it (its #if branches chosen), the expansion of each use of a function-like macro alone on
  its lines at file scope, of the definition that the text's own #define gives there (none where an #undef, another
  #define, an #include or a pragma that pops a macro comes between them), whose first word is typedef or extern
  (cFileScopeMacroDeclarations: the system headers' macros of type words written out, the library's empty macros
  nothing, and not one that names another macro of the library's, which C would expand again), each parsed as C on its
  own; a name that two different expansions declare is none of them. The C walk looks a name up there where no file
  declares it (cMacroDeclared): a call's arguments are converted by the parameters of the variable's pointer type or of
  the function, a typedef's name is its type and a variable's name has its type. Test: cppinput case
  `c_macro_declarations_at_file_scope` (a list header in place in a header that declares a typedef and a variable for
  each function through such a macro, and in the source that defines the variables; main.c gives literals to their
  char* parameters): the previous converter's output fails kpp's check with that message. SDL3's conversion reads 691
  such declarations, all of which parse, and changes in that call only,
  `X11_XrmGetResource(db, (char*)"Xft.dpi", (char*)"String", &type, &value)`; its code generation's errors went from 1
  to 0 (after the unused and nullptr passes, which convert.cmd runs too). The other libraries' conversions are
  unchanged.
- A C header's code given its includers' object macros where C reads them (2026-12-01, a silent miscompile found
  building SDL3): a C header is converted once, and its code gets the object macros that the files including it define
  (a library header written for its includer to configure, as SDL_rect_impl.h is). The converter gave it those of the
  first file that includes it, in input order, and of that file the last #define of each name, not the one in force at
  the #include, with no error: SDL_rect.c defines RECTTYPE, SCALARTYPE and the functions' names and includes
  SDL_rect_impl.h twice, for SDL_Rect's functions and then SDL_FRect's, and the conversion had SDL_FRect's alone (the
  link missed SDL_GetRectIntersection, SDL_GetRectUnion and SDL_GetRectEnclosingPoints); a header that a.c includes
  with FACTOR 2 and b.c with 3 was multiplied by 2 in b.c's code too. Now each name that the header's code uses and its
  includers give it (an identifier of its code lines, or of the bodies of its own macros that the code uses, which the
  library or its configuration defines somewhere, and which neither the header defines or undefines before its use nor
  a header that it reaches gives) is read at each #include of it that C reads, up the include chain to the source
  files: the value in force at that line, the file's #defines and #undefs and the headers it reads before it applied in
  order. A header that an include guard or `#pragma once` holds counts at the #include that first reaches it in its
  translation unit only, the innermost guarded file of the chain deciding; a guard group inside a header (`#ifndef G`
  and `#define G` around a part of it, as zstd.h has) holds only the uses and #include lines inside it; an #include in
  a comment is none. One value for every #include is given to the header's conversion (none undefines the name); two
  different values are an error that names the two #include lines, and the remedy is in-place-includes.txt, the header
  written in place at each #include as a template header is: SDL3's configuration has SDL_rect_impl.h in place in
  SDL_rect.c. Tests: cppinput case `c_header_given_otherwise_by_its_includers` (its expected errors: scale.h given
  FACTOR 2 and 3 by two sources, shape_impl.h included twice by one source with SHAPE_TYPE and AREA redefined between,
  and level_user.h given LEVEL 1 through a guarded header and 2 directly), which the previous converter converts
  without an error, and `c_header_given_its_includers_macros_where_read` (a guarded header included again after its
  macro is redefined, which C skips; a header given a macro by its includer's includer; a guard group that a later
  #include skips), where the previous converter wrote step.h's `x + STEP` as `x + 2`, not `x + 1`, and left user.h's
  UNIT a name private to units.kpp. SDL3's conversion gave 13 such errors, all SDL_rect_impl.h's, and with it in place
  none: its only changes are SDL_rect.kpp, which has both sets of functions now, and SDL_rect_impl.kpp, which is no
  more, and its code generation's errors stay 0. The other libraries' conversions are byte for byte unchanged.

- setjmp's second return (2026-12-02, a silent miscompile found converting libpng): libpng's errors longjmp to the
  setjmp of png_create_png_struct, png_free_jmpbuf and png_safe_execute (the simplified API's), or to a program's own
  `setjmp(png_jmpbuf(png_ptr))`. clang marks each declaration and call of setjmp, _setjmp, sigsetjmp, __sigsetjmp,
  _setjmpex, savectx, getcontext and vfork returns_twice, which tells LLVM that the call may return a second time,
  after a longjmp, where what was live across it is read again; kpp marked none, and in a release build LLVM kept
  values that were set before setjmp and read after its second return in stack slots that it gave values of the path
  to longjmp too, as though setjmp returned once. A C function of those names is marked so now, its declaration and
  each call (codegen::Emitter::returnsTwice). Test: spec `interop/c_setjmp_returns_twice` (twelve values set before
  setjmp and read after its second return, twelve more live across a call on the path to longjmp), whose release
  build by the previous compiler prints "kept 11438" where C prints 2028; its debug build is right. The game's kpp
  calls no setjmp yet (Lua's errors are C++ exceptions, and UnitTest++ imports setjmp.h and calls none of it):
  libpng's swap brings the first.
- float.h's negative limits (2026-12-02, libpng's png_pow10): `if (power < DBL_MIN_10_EXP)` names float.h's
  DBL_MIN_10_EXP, which is clang's predefined `__DBL_MIN_10_EXP__`, `(-307)`. The C import keeps a predefined macro
  of two underscores only where it is a number, and took none in parentheses with its sign for one, so DBL_MIN_10_EXP
  named a macro the program did not have, and code generation stopped at png_pow10 ("codegen does not support an
  unresolved name (__DBL_MIN_10_EXP__) yet"). A negative number in parentheses is a number now, as integerTypes reads
  it (macroConstants; the imports' cache is at version 20). Test: spec `interop/c_float_negative_limits`
  (DBL_MIN_10_EXP, DBL_MIN_EXP, FLT_MIN_10_EXP and FLT_MIN_EXP printed), where the previous compiler stops with that
  error.
- stddef.h's offsetof and clang's attribute tests in a C library's #if (2026-12-02, libpng's first conversion
  errors): pngconf.h asks clang for the warn_unused_result, noreturn, malloc and deprecated attributes
  (`__has_attribute(__noreturn__)`) and for the unavailable attribute's message (`__has_extension(...)`) before it
  defines PNG_USE_RESULT, PNG_NORETURN, PNG_ALLOCATED, PNG_DEPRECATED and PNG_PRIVATE, and pngpriv.h aligns its
  buffers by offsetof where `#ifdef offsetof` holds, after pngconf.h's `#include <stddef.h>`. The C mode had an
  answer for neither ("an #if tests __has_attribute(__noreturn__), which nothing the conversion reads defines and the
  library's undefined.txt does not list"). clangFeatures answers the five tests 1, as clang 19's -E of them does for
  x86_64-linux-gnu, aarch64-linux-gnu, x86_64-unknown-freebsd14.3 and clang-cl's x86_64-pc-windows-msvc, and the C
  mode's defines have offsetof on every platform (a body that no #if reads). Test: cppinput case
  `c_offsetof_and_libpng_attribute_tests.c`, which the previous converter does not convert (those errors).
- An #if line whose macros are no expressions of their own (2026-12-02, libpng): png.c checks its list of known
  chunks, the X macro PNG_KNOWN_CHUNKS, with a PNG_CHUNK of operators: `#if 0 PNG_KNOWN_CHUNKS < 0` where it is
  `!= (index) || ((index)+1)` (the indexes count up from 0), and `#if PNG_KNOWN_CHUNKS 0` where it is
  `!PNG_CHUNK_NAME_VALID(png_ ## cHNK) ||` (each chunk's name macro is valid). The converter's evaluator reads a
  macro's body as an expression of its own and could not read them ("the converter cannot evaluate `#if 0
  PNG_KNOWN_CHUNKS < 0` as the compilers do ..."). A line it does not read so is read again with its macros written
  out first, as C's preprocessor writes them before it evaluates the line (C11 6.10.1p4; IfEval::writeOutMacros): a
  function-like macro's parameters replaced by its arguments, each written out first unless `#` or `##` takes it as
  written, `##` joining the words beside it, the result read again with what follows and without the macros it was
  made by (6.10.3.4), a name so left being 0; `defined`'s operand, clang's feature tests and __has_include are left as
  written. Test: cppinput case `c_if_line_macros_written_out_first.c` (the X macro's list of operators, an operator
  after a number, a macro that names itself, a macro's use in another's arguments, a name that `##` makes), which the
  previous converter does not convert ("cannot evaluate" at each).
- Enumerators and cases that an object-like macro writes (2026-12-02, libpng): pngstruct.h's
  `typedef enum { PNG_KNOWN_CHUNKS PNG_INDEX_unknown } png_index;`, whose PNG_CHUNK writes `PNG_INDEX_IHDR = (0),` and
  so on, and pngrutil.c's png_chunk_index_from_name, a switch in which PNG_KNOWN_CHUNKS writes
  `case png_IHDR: return PNG_INDEX_IHDR;` and so on before its default. The parse read a function-like macro's use as
  enumerators or as a statement, but an object-like one's as an expression, which these are not ("expected ';' after
  declaration", "expected ';' after expression"). In C and C++, a name in capitals before another enumerator is now a
  macro's enumerators (MacroDecl), and one before a case's label, a default or its block's end a macro's statements
  (MacroStmt), which the conversion writes out. Test: cppinput case `c_object_like_macro_enumerators_and_cases.c`,
  which the previous converter does not convert (those errors).
- A void* member that a function-like macro reads (2026-12-02, libpng): pngerror.c's png_safe_error returns to the
  simplified API's setjmp with `longjmp(png_control_jmp_buf(image->opaque), 1)`, where png_control_jmp_buf is, in
  libpng's C build, `#define png_control_jmp_buf(pc) ((pc)->error_buf)`, a void* member, which C converts to
  longjmp's jmp_buf. The conversion writes the macro out at its uses, and its C walk read the use as a call of a
  function it did not know, which it typed nothing, so the argument got no cast ("a pointer (void*) does not convert
  to __jmp_buf_tag* without a cast"). A call of a local function-like macro whose body is a member of one of its
  arguments, through `->` and `.`, the argument in parentheses or not, has the member's type now (cMacroMemberType),
  and its void* gets the cast any other does. Test: cppinput case `c_void_pointer_member_through_a_macro.c`, whose
  conversion by the previous converter has no casts, which kpp refuses with that error.
- A cast of a unary expression whose operator is a binary one's too (2026-12-02, libpng): the simplified API tests the
  byte order with `*(png_const_bytep) & le` (pngread.c, pngwrite.c), which a parse that does not know png_const_bytep
  for a type reads as `&` of `(png_const_bytep)` and le, and kpp too ("codegen does not support the type
  png_const_bytep used as a value yet"). Where the parenthesized name is a type, the C walk gives the unary expression
  parentheses of its own, `*(png_const_bytep) (& le)`, to the end of C's cast-expression (C11 6.5.3 and 6.5.4: unary
  operators and casts, then a postfix expression with its `.`, `->`, `[]`, `()`, `++` and `--`), each cast of a chain
  its own (`(byte_t) * (bytes_t) & le`); a parenthesized value before the operator stays a binary expression (`(x) -
  1`) (cCastOfUnary, cCastExpressionEnd). Test: cppinput case `c_casts_of_unary_expressions.c`, whose conversion by the
  previous converter kpp refuses with that error.
- Declarations through C macros, and casts that a C macro writes as its argument (2026-12-02, libpng's other
  conversion errors): pngconf.h and pngpriv.h declare libpng's functions through macros. PNG_FUNCTION(type, name,
  args, attributes) writes `attributes type name args`, PNG_INTERNAL_FUNCTION writes `extern` before it, PNG_EXPORTA
  `extern type (PNGAPI name) args` and PNG_CALLBACK `type (PNGCBAPI name) args`, a pointer to a function's type, and
  their attribute macros have a definition for each compiler (PNG_NORETURN, PNG_ALLOCATED; PNG_DEPRECATED is
  `__attribute__((__deprecated__))` in pngconf.h and nothing in pngpriv.h, which the library's own files include
  first). The parse read each use as a macro's call, which declares nothing ("the declaration declares nothing",
  "expected ';' after declaration"). A function-like macro whose expansion is storage words and then its arguments in
  their order, any of them in parentheses, its other arguments left out or put first as attributes that lay nothing
  out (CMacros::declaration and attributeOnly, found in each macro's expansion with the other macros written out as
  the preprocessor writes them: cDeclarationMacros), is read as that expansion where a use gives those arguments
  attributes or nothing (blankForParse's declarationSeen), and written so once the edits inside the arguments it
  keeps are known (Preprocessed::declarationUses, as a local macro's use is): 154 uses in libpng. A calling
  convention's macro before a name in parentheses, PNG_CALLBACK's and pngrutil.c's own definition `png_uint_32 (PNGAPI
  png_get_uint_32)(png_const_bytep buf)`, which the parse read as a variable's initialization, goes with the
  parentheses in C (parseDeclaratorParts for --c-sources, convertTokens, and cUnwrapDeclaratorNamesIn in an
  expansion outside function bodies): 8 in libpng. And libpng's C definitions of its casts, `#define png_voidcast(type,
  value) (value)` and `#define png_aligncast(type, value) ((void*)(value))`, are read as the argument in parentheses,
  after the body's (void*) where it has one (CMacros::keepParenthesizedArgument), so that the conversion types the
  value and writes the cast C's assignment makes of a void*. Such a use has no marks, as an identity macro's has none:
  a platform whose definition differs fails the merge ("the platforms differ outside an #if group"), not the code.
  Test: cppinput case `c_libpng_declaration_macros.c`, which the previous converter does not convert ("the declaration
  declares nothing"). The other libraries' conversions are unchanged, curl's, sdl-mixer's and SDL3's too, apart from
  the marks of such macros' uses in the platforms' conversions (vorbis's MULT_NORM in mdct.c, one file of opus's, of
  curl's and of sdl-mixer's, 8 of SDL3's), which the merges write as before.
- clang's answer to the fallthrough attribute by its plain name (2026-12-02, libbacktrace's first conversion error):
  internal.h defines ATTRIBUTE_FALLTHROUGH, which the decompressors of elf.c write where a case runs on into the next,
  as `__attribute__ ((fallthrough))` where `__has_attribute (fallthrough)`. The C mode had clang's answer for the
  attribute's name with its underscores (`__fallthrough__`) alone, and the #if was an error ("an #if tests
  __has_attribute(fallthrough), which nothing the conversion reads defines and the library's undefined.txt does not
  list"). It is 1, clang 19's answer on each of the four targets, as the other spelling is, and the cases end with
  kpp's `fallthrough;`. Test: cppinput case `c_libbacktrace_fallthrough_attribute_test.c`, which the previous converter
  does not convert (that error). The other libraries' conversions are unchanged, curl's, sdl-mixer's, SDL3's and
  png's too.
- C macros that cast an integer to void* (2026-12-02, libbacktrace): glibc's sys/mman.h has `#define MAP_FAILED
  ((void *) -1)`, which mmap returns on an error and with which mmap.c and mmapio.c compare its result, and dlfcn.h
  has RTLD_DEFAULT and RTLD_NEXT the same way. kpp's C import makes a constant of a macro whose body is numbers, casts
  to the C types it knows and their operators (macroConstants), and `void` was none of those, so the converted files
  did not compile ("'MAP_FAILED' is not declared"); only an import whose scan of its declarations took `void` for a
  function's name (valueNames, of libpng's `extern void ( png_set_sig_bytes) (...)`: the game's) had such constants.
  `(void *)` is a cast's type there now, and such a macro a void* constant of the value C's cast makes (all ones for
  -1); stddef.h's NULL, `((void *)0)`, stays out (kpp writes nullptr, and a program that names NULL is an error: the
  game's import loses NULL and SDL_thread.h's SDL_BeginThreadFunction and SDL_EndThreadFunction, NULL on Linux, which
  nothing names), and the import's cache is written again (its key's version 21). Test: spec
  `interop/c_macro_casts_to_void_pointers`, which the previous compiler does not compile ("'SPEC_FAILED' is not
  declared").
- A C typedef whose GCC mode is its type's own size (2026-12-02, libbacktrace): clang's unwind.h has `typedef
  uintptr_t _Unwind_Word __attribute__((__mode__(__unwind_word__)));`, and _Unwind_Sword of intptr_t the same way;
  _Unwind_GetIPInfo returns an _Unwind_Word. The parse leaves out a C typedef with a mode attribute, as a mode makes a
  type of another size, which kpp's types cannot say (c_typedef_with_aligned_or_mode_attribute_is_not_imported), so
  backtrace.c's and simple.c's unwind callbacks, which assign _Unwind_GetIPInfo's value to a uintptr_t, did not
  compile ("codegen does not support an operator with a class on the right that no function defines yet"). A mode of
  8 bytes on every target kpp builds for (word, unwind_word, pointer and DI, with or without their underscores: x86-64's
  and arm64's) on a type of 8 bytes on every target (long long, intptr_t, uintptr_t, int64_t and uint64_t; not long, 4
  bytes on Windows) is the type's own size, and such a typedef is kept, its type's (pendingGnuModeEightBytes,
  eightBytesOnEveryTarget); glibc's register_t, an int of the word's mode, stays out. Test: spec
  `interop/c_typedef_with_mode_of_its_own_size_is_imported`, which the previous compiler does not compile
  ("'spec_unwind_sword' is not declared").
- A C conditional of a null pointer constant and a pointer (2026-12-02, libbacktrace): dwarf.c's dwarf_lookup_pc
  assigns `ddata->addrs_count == 0 || pc + 1 == 0 ? NULL : bsearch (...)` to its `struct unit_addrs *entry`. The
  conditional has the pointer's type, void* (C11 6.5.15), which C assigns to an object pointer without a cast, but
  the C walk typed a conditional as its second operand, NULL, which the game's Linux build defines as 0L, so the
  conversion wrote no cast, which kpp refuses. A conditional whose second operand is a null pointer constant (an
  integer 0, NULL, or a macro whose body is an integer 0 or C's cast of 0 to void*, in parentheses or not:
  cNullPointerConstant) has its third operand's type where that is a pointer (cTypeOf), and the assignment or the
  initialization gets the cast any other void* gets. Test: cppinput case `c_null_or_pointer_conditional_assigned.c`,
  whose conversion by the previous converter kpp refuses ("a pointer (void*) does not convert to range* without a
  cast"). The other libraries' conversions are unchanged by it.
- GCC's noinline attribute (2026-12-02, a silent wrong answer found by libbacktrace's harness): backtrace_full,
  backtrace_simple and backtrace_print are `__attribute__((noinline))`, as each skips its own frame (skip + 1) before
  the frames its caller asks to skip, and so is the harness's function that calls them. The parse skipped the
  attribute, so kpp's release build inlined that function into its caller, and each trace with a skip of 1 to 3 had a
  frame fewer than the C build's; and backtrace_full inlined into its caller (the game's walkStackAndPrintToStream)
  would skip that caller's frame in place of its own. It is kpp's [[noinline]] now (ATTR_NoInline). Of the other
  conversions only SDL3's SDL_stretch.c writes it (get_scaler_datas, on Linux). Test: spec
  `interop/c_gnu_noinline_is_a_frame_of_its_own` (Linux, release: _Unwind_Backtrace counts the frames), which prints 0
  with the previous compiler, where C's is 2.
A converted C library keeps its headers as C. The converted files import them and define what they
declare, and the C libraries that use it import them too. `programs/factorio/c-libraries.cmd` lists
the converted C libraries. Each has a directory `c-libraries/NAME` holding the conversion's
overrides (`expand-macros.txt`, the headers whose macros the converted code expands) and
`includes.txt` (its header directories, below its directory, in the order its C build looks in them, before
the directories of its files). convert.cmd converts each one on its own into the checkout
and into `kpp\`. resources.cmd leaves out only its .c files, and the builds compile it with the game
instead of linking its .lib.

**ogg is converted** (C mode). Its harness (`harness/ogg.c`) covers:
- the bit packers in both bit orders: writes of 0 to 32 bits, copies, truncations and alignments,
  then reads, looks and advances past the end;
- framing round trips through ogg_stream and ogg_sync, fed in pieces;
- every .ogg file of data\: 4,539 files, 99,012 pages and 4,111,636 packets.

Its output is 5,578 lines, byte-identical between the two builds. ogg's own
`oggpack_writecopy_helper` clears the buffer when an aligned copy has to grow it: it tests
`endbyte + bytes + BUFFER_INCREMENT > storage` for the error. Both builds do that, so the driver
copies rarely, to keep each round's other writes. With ogg converted (build.kpp: a root and its
header directories, no `cLibrary`), the game links vorbis, opusfile and sdl-mixer against the
converted ogg. The unit tests pass 9,501/9,501 with their CRCs checked against C++ Debug's, and the
45 menu maps match, in debug and in release.

**What zlib, glad, minizip and trio needed** (2026-11-01). Each library's directory
`c-libraries/NAME` can also hold:
- `c-headers.txt`: its interface headers (zlib.h, zconf.h). They are parsed with the library but
  never written, and every include of one imports it. A line that gives a path names the header of that path's end,
  where another file of the library has its name: SDL3's `include\SDL3\SDL_dialog.h`, beside the dialog drivers'
  src/dialog/SDL_dialog.h, which is converted; a name alone that two files have is an error. An include of one by a
  path from its file that none of the library's include directories gives is imported by its path from the
  libraries' directory, as the game's import names it: SDL3's `"../../video/khronos/vulkan/vulkan.h"`,
  `SDL3/src/video/khronos/vulkan/vulkan.h` (2026-12-01, cppinput c_interface_header_named_by_its_path,
  c_interface_header_included_by_a_relative_path).
- `defines.txt`: the library's own defines from build.kpp, `NAME` or `NAME=VALUE` a line; one of some
  platforms only after their names and a colon, as build.kpp's `define(NAME, Platform::Linux)` gives it
  (`linux freebsd: HAVE_CONFIG_H`, curl's, which includes Linux's curl_config.h; the platforms are windows,
  linux and freebsd; 2026-11-30, cppinput c_define_of_some_platforms).
- `inputs.txt`: other libraries' interfaces it uses, parsed with it. minizip parses zlib.h.
- `links.txt`: the C libraries both of the harness's builds link. minizip's harness uses the C
  zlib, so the two builds differ only in minizip.
- `system-macros-PLATFORM.txt`: its system headers' macros as its C build finds them on that platform
  (`system-macros-linux-arm64.txt` for Linux arm64), written by `programs/factorio/system-macros.py` from a release
  build's flags.txt (2026-11-30, "A library's system headers" above), and their function-like macros its code calls, as
  kpp's C import reads the headers ("A system header's function-like macros" above), their macros of type words and
  qualifiers, and of an integer 0, that its code names ("A system header's macros of type words and qualifiers", "A C
  library's system headers' macros of an integer 0" above), and the declarations of its system functions and types
  (typedefs, enumerations, structs, unions) that its code names, as kpp's C import has them ("The declarations of the
  system functions a C library calls", "A C library's system headers' typedefs and enumerations", "A C library's system
  headers' structs and unions" above). An include of one of its headers is imported, as C includes it: the converter
  imported the system headers it knew by name only, and removed the other includes (2026-12-01: SDL3's X11, D-Bus, ALSA
  and evdev headers, curl's sys/ioctl.h, stdbool.h and libgen.h; cppinput c_system_header_macros' endian.h).

The converter's C mode grew with them:
- **The C build's configuration.** C sources are preprocessed as factorio-in-kpp builds the C
  libraries: as C, with NDEBUG, Factorio's global defines and clang-cl's predefines for C on x64.
  They used to get the game's C++ FastDebug configuration (`__cplusplus`, `_DEBUG`, no
  `__x86_64__`).

  Each wrong predefine changed a branch. Without `__x86_64__`, zlib's crc32 braided 32-bit words
  against 64-bit tables, and the harness caught it. trio recognises C89 by `_MSC_EXTENSIONS`.
  gzlib.c opened its files without `O_BINARY`, which comes from fcntl.h, and its reads stopped at
  the first 0x1A byte.

  The configuration does not read system headers, so the C runtime's limits and open flags the
  libraries test are listed with the predefines. A library's `system-macros-PLATFORM.txt` gives them from
  the headers (2026-11-30, "A library's system headers" above); the list can go once every converted library
  has its files.
- **Macros the parse sees through:** those that are nothing (`FAR`, `ZEXPORT`), one keyword
  (`local`, `ZEXTERN`), their argument (`OF`, `TRIO_PROTO_SCANF`), nothing with their arguments
  (`Assert`, `Tracev`), their other arguments in parentheses (trio's K&R `TRIO_ARGS2`) or a pointer
  (glad's `APIENTRYP`).
- **Macro constants are written out at their uses,** after `.` and inside macro expansions too, as
  the preprocessor does. A C macro holds in one translation unit; a kpp constant is a name of the
  whole program. As constants, gzguts.h's `COPY 1` met inflate.h's enumerator COPY, inftrees.h's
  MAXBITS met Lua's, and crc32.c's W met the game's.

  The first of these compiled silently: inflate stored 1 as its mode, and its next call returned
  Z_STREAM_ERROR. That clash is pending in `language/enumerator_and_constant_of_one_name` (A).
- **A header holds in its includers' macros:** trees.h's tables are `D_CODES` long, a macro of
  deflate.h.
- **Smaller rules:**
  - `#  include` is an include;
  - a `#define` inside a struct is global;
  - names `config` (kpp's configuration namespace) are renamed;
  - `Z_NULL` is `nullptr`;
  - Windows' TCHAR names are the narrow ones (the C libraries build without UNICODE);
  - calls through function pointers, and the C library's typed pointer parameters (`wcslen`,
    `strncpy`...), get their void* casts.

**zlib and glad are converted.**
- **zlib's harness** (`harness/zlib.c`) covers:
  - checksums and their combine;
  - deflate at every level, strategy, window and memory level, with flushes, `deflateParams` and a
    dictionary;
  - inflate in pieces;
  - `compress2`/`uncompress2`, gz files and damaged streams;
  - round trips of the data's .lua and .cfg files, and the core graphics' PNG IDAT streams.

  Its output is 4,075 lines over 3,986 files, byte-identical.
- **glad's harness** (`harness/glad.c`, written by `harness/glad.py` from glad.h) loads through a
  fake loader for six GL versions. It prints every `GLAD_GL_` flag and which of its 2,584 pointers
  were set: 114 lines, byte-identical.

With ogg, zlib and glad converted (build.kpp: their roots, `--ext .kpp` for the game's roots, as
these directories keep their C headers), the unit tests pass 9,501/9,501 with their CRCs checked,
and the 45 menu maps match, in debug and in release. The game draws through D3D, so the menu maps do
not reach glad; its harness does.

**zstd is converted** (2026-11-01). It needed more of the C mode:
- **The library's include directories are the conversion's too:** zstd's files include `"mem.h"`
  from `common\`.
- **A configured import:** `c-headers.txt` says `zstd.h kpp_zstd.h`. zstd's files define
  `ZSTD_STATIC_LINKING_ONLY` before including zstd.h, and kpp's import has no defines. So an
  include of zstd.h imports `kpp_zstd.h`, which defines the macro and includes zstd.h.
  `c-libraries/zstd` holds that header, and the converter writes it beside zstd.h. The builds add
  the converted directory to their C includes, and resources.cmd keeps `kpp_*.h` there. (Until
  2026-11-03: zstd is scoped now, design.md 16, its zstd.h converted into its scope with the
  static linking API its files define, so nothing imports zstd.h; the mechanism stays for a
  library that keeps such a header as C.)
- **More macros the parse sees through:**
  - several storage words, through other macros and attributes (`MEM_STATIC`,
    `FORCE_INLINE_TEMPLATE`);
  - a multiplication after a number (`16 KB`);
  - `restrict`.
- **A file's own object macros by the range they hold in:** divsufsort.c defines `STACK_SIZE`
  twice. Their bodies are rescanned for function-like macros (`MAX`), and an `#undef` of an
  included macro ends it. zstd_common.c `#undef`s the alias `ZSTD_isError`, which had made the
  function a call of itself.
- **Clashing statics are renamed:** a .c file's static whose name another file of the library
  declares gets its file's name (cover.c's and fastcover.c's `g_displayLevel`).
- **Includes of the library's own converted headers are removed, whatever their name:** the game's
  rule took zstd_internal.h for zstd's interface by its prefix.
- **A function passing structs by value keeps kpp's linkage** if no interface header declares it
  (COVER_computeEpochs). kpp's C-callable functions pass no struct values yet.
- **Two compiler gaps the converter works around, each with a pending spec:**
  - consts after a type's name (`U32 const x`) are written first, for
    `language/east_const_after_type_name` (A);
  - array parameters are written as pointers, for `language/array_parameter_is_pointer` (D):
    zstd's `ZSTD_blockCompressor` type.

  `(T1)(T2)(x)` becomes `(T1)((T2)(x))`.

zstd's harness (`harness/zstd.c`) covers:
- every .lua file and core PNG of data\ at levels -5 to 19;
- streaming in pieces with flushes, checksums, window logs and long-distance matching;
- a dictionary trained from 400 files and used through a CDict and a DDict on 1,000 more;
- damaged frames.

Its output is 2,658 lines over 2,643 files, byte-identical. With ogg, zlib, glad and zstd
converted, the unit tests pass 9,501/9,501 with their CRCs checked, and the 45 menu maps match, in
debug and in release.

The drivers of zlib's and ogg's harnesses called `nextRandom` twice in one expression, whose order
C leaves open. zstd's differed between the two builds, so each driver now makes one call a
statement.

**minizip is converted**, once codegen copied large structs with a memcpy
(`classes/large_struct_copy_through_pointer`, B, 12662dba). It parses zlib's interface
(`inputs.txt`). Its harness (`harness/minizip.c`) covers:
- three archives written with every compression level, extra fields and comments, then read back
  in pieces, located and positioned;
- the 35 saves of tests\, every entry read and checked against its CRC.

Its output is 987 lines, byte-identical. This minizip's `zipOpen64` and `unzOpen64` take wide
paths on Windows, as the game passes them. With ogg, zlib, glad, zstd and minizip converted, the
unit tests pass 9,501/9,501 with their CRCs checked, and the 45 menu maps match, in debug and in
release.

**fontstash is converted.** It is a header-only library: fontstash.cpp defines
FONTSTASH_IMPLEMENTATION and includes fontstash.h, which includes stb_truetype.h into it. The game
compiles that as C++ and imports fontstash.h as C. So the conversion takes the two headers
(`sources.txt`) with the implementation's defines (`defines.txt`), and the C mode grew:
- a header given alone is the library's interface, as c-headers.txt's are: the functions it
  declares get C linkage, also those taking a struct by value (`fonsAddFontSdfMem`'s
  FONSsdfSettings, 12 bytes, which MS x64 passes as a pointer to a copy, as kpp does). A header that a .c file of
  the library includes is that file's text, not one given alone, where the library's list of files names it too
  (SDL3's sources.txt, 2026-12-01: its headers' statics were private to them, and a struct a .c file defines that
  they name private to that file; cppinput c_listed_header_included_by_a_c_file);
- a C++ overload of an interface function keeps kpp's linkage (fontstash.h's three-parameter
  `fonsAddFontSdf`, outside its `extern "C"`).

Its harness (`harness/fontstash.c`) covers every font of data\core\fonts, plain and with the
game's SDF settings, with a fallback font:
- texts in six scripts at four sizes, with spacings, blurs and alignments;
- the metrics, the bounds, the iterator's quads and fonsTextWrapSize;
- what the render callbacks get: every atlas update's pixels and every draw's vertices;
- the atlas grown when full, as the game does.

Its output is 3,267 lines over 35 fonts, byte-identical. With ogg, zlib, glad, zstd, minizip and
fontstash converted, the unit tests pass 9,501/9,501 with their CRCs checked, and the 45 menu maps
match, in debug and in release. The harnesses of the other five stay byte-identical with these
rules (their globals now have C linkage).

**The swap had a silent miscompile those gates could not see** (found 2026-11-01, when B's
c4039685 made it a link error). stb_truetype.h, without STB_RECT_PACK_VERSION, defines a fallback
rect packer of its own: the types stbrp_coord, stbrp_context, stbrp_node and stbrp_rect, and static
stbrp_init_target and stbrp_pack_rects, private to fontstash.cpp's translation unit. The conversion
dropped the statics' `static` (a C++ header's statics are copies in every includer), and kpp lets a
kpp declaration take the place of an imported C one of the same name in every file
(`interop/kpp_declaration_of_an_imported_c_name`, pending, A). So TextureProcessor, which imports
imgui's stb_rect_pack.h, had stb_truetype's stbrp_context (20 bytes, not 72) and stbrp_node (1 byte,
not 16) for the GPU compression's staging rects, which only a game with graphics reaches. Now:
- a C header given alone keeps its statics' `static` (it is the implementation's one file);
- `c-libraries\fontstash\private-names.txt` names the six, which the conversion renames with their
  file's name in each file that uses them (stb_truetype_stbrp_context), types inside structs too;
- a function whose declaration names a private name keeps kpp's linkage: stb_truetype's
  stbtt_PackFontRanges* take the fallback's stbrp_rect, and their C view in the imported fontstash.h
  takes stb_rect_pack's (C allows two types across translation units, kpp has one program).
The game's IR now allocates stb_rect_pack's 72-byte stbrp_context and 16-byte nodes and calls its C
stbrp_init_target and stbrp_pack_rects (kpp-native's header_only.c, the same C object as the C++
build's). TextureProcessor's own packing stays unchecked against C++: it runs only when the game
compresses textures on the GPU, with graphics.

**One source for each entity** (A's clash check, b719c5ea, found 78 names the converted game declared
twice). fontstash.h and stb_truetype.h stay C imports (`c-libraries\fontstash\c-headers.txt`), as
the game imports them; a header given alone that the library's defines configure otherwise than
its import (FONTSTASH_IMPLEMENTATION) is converted without what its import declares: the header as
the program imports it, without defines.txt, is the interface, its declarations go to their `;`,
and the converted file imports the header itself (131 declarations). The three stbtt_PackFontRanges*
functions take the fallback's stbrp_rect and join the private names. The others:
- minizip's crypt.h `#if ZLIB_VERNUM < 0x1270` (its own z_crc_t) was evaluated without zlib.h's
  macros, which every includer includes first: `c-libraries\minizip\includer-headers.txt`
  (`crypt.h zlib.h`) configures a header with what such a provider leaves defined;
- zlib's inflate.h enumerator OS, beside an imported constant OS: `c-libraries\zlib\private-names.txt`;
- StackWalker's `#ifndef INVALID_FILE_ATTRIBUTES`: the converter's Windows SDK defines have it.

**stb_image is converted** (it waited for the compiler). Its implementation is in stb_image.hpp and
stb_image_write.h, which stb_image.cpp compiles as C++ with its PNG writer deflating through zlib
(`zlib_compress_stb_adapter`, hand-written in kpp: `c-libraries/stb_image/added`). The conversion
takes the two headers like fontstash's, and the C mode grew:
- a typedef of a function type, `typedef void stbi_write_func(...)`, is written
  `using stbi_write_func = void(...)` (`language/typedef_of_function_type`, A);
- a variable a C file defines without static gets C linkage, `= {}` when C leaves it zero:
  `stbi_write_png_compression_level`, which the game sets;
- a library define that is a name is written out at its uses (`STBIW_ZLIB_COMPRESS`);
- `extern "C"` replaces a keyword macro's rewrite of the same word (`STBIWDEF` as `extern`), where
  the two edits had cancelled.

Its harness (`harness/stb_image.c`) decodes the 524 core images and their truncated copies and
writes them as PNG, TGA, BMP and JPEG. Not HDR, and no copy with a byte changed: this stb's
stbi_write_hdr_core reads row i at `data + comp*x*i*x`, past the image, and its zlib reads zeros
past the end of its data, so a changed byte in an IDAT can decode for hours (in C as in kpp; the
game does neither). B's c06cec46 took the two specs it waited for (`language/nullptr_cast_to_integer`,
stbi__errpuc's `(size_t)(... ? NULL : NULL)`, 25 places; `language/conditional_of_two_arrays`,
stbiw__encode_png_line's `y ? mapping : firstmap`). The harness then found TGA's and BMP's headers
wrong: stbiw__writef and stbiw__outfile read their own format (`"111 221 2222 11"`, the digits
are byte widths), which kpp checks as printf's, and the converter had dropped the arguments the
"format" does not read. It drops none in C now (it is for the game's own printf mismatches), so
kpp reports the three calls, and stb_image waits for `language/variadic_with_own_format`: which
C-variadic functions are printf-like.

kovarex retired the printf check (design.md 14, D's 958c39bd: a C-variadic call is never
format-checked), and stb_image's harness is byte-identical (4,230 lines). Like fontstash's, its two
headers stay C imports (`c-libraries\stb_image\c-headers.txt`): the game imports them (MemoryBitmap,
SpriteLoaders), and their conversion keeps only the implementation. The `/alternatename` pragma in
`native\header_only.c` goes: the converted stb_image_write defines `stbi_write_png_compression_level`
under C's name, which the game sets. With the eight converted libraries
(ogg, zlib, glad, zstd, minizip, fontstash, trio, stb_image) the unit tests pass 9,501/9,501 in
release and 9,500/9,501 in debug with their CRCs checked against C++ Debug's (the one, MultiplayerRandomConnections, fails
only under load, as test-matrix.md records, and passed 3 of 3 alone), and the 45 menu maps match, in debug and in release.

**trio waits for the compiler.** Its array bounds are enumerators of an enum whose flags each
double the one before, which the evaluator now takes (`language/enum_chain_of_doublings_is_constant`,
D, 5bcdc929). The C mode grew:
- a library define that is empty goes at its uses, also through another name for it (defines.txt's
  `TRIO_PUBLIC=`, and triostr.h's `#define TRIO_PUBLIC_STRING TRIO_PUBLIC`), and a `const` after
  one is no east const (`TRIO_PUBLIC_STRING TRIO_CONST char *`);
- a printf-style call's 64-bit arguments are no longer written `size_t(...)` in C, where they have
  their C types (the widening is for the game's container sizes) and a scanf's are pointers
  (`trio_sscanf(buffer, "%lld", &value)`).

Its harness (`harness/trio.c`) prints integers, strings and doubles (limits, subnormals,
infinities, NaNs, powers of 2 and 10, pseudo-random bit patterns) in every conversion, Lua's
formats among them, through each of trio's printf entry points, scans them back with trio_sscanf,
and reads every number of the game's 2,120 Lua files. B's specs took what it waited for
(`language/conditional_of_two_arrays`, `language/extern_c_definition_after_prototype_with_static_local`,
`interop/c_header_inline_functions`: floorl and ceill), and its output was then the C build's but for
one line: a negative zero printed `0`. The conversion had answered two of trionan.c's `#if` lines
otherwise than C: float.h's `(FLT_RADIX == 2) && (DBL_MAX_EXP == 1024) && (DBL_MANT_DIG == 53)`
(TRIO_IEEE_754, the sign of zero) and math.h's `defined(fpclassify)` (C99's classification), names
of headers the converter does not read. The C libraries' build defines have them now; checked so in
every converted library: each name a conversion took as undefined in an `#if` (its notes) against
what clang-cl, with the library's flags, defines in each of its source files (`-dM`). The others
are trio's `defined(INFINITY) && defined(__STDC_IEC_559__)` and glad's and minizip's
WINAPI_FAMILY_PARTITION, which C answers the same. And so that the next library cannot take a branch
C does not: a C library's `#if` name that nothing the conversion reads defines is an error now
(kpp exits 1), unless its `c-libraries\NAME\undefined.txt` lists it: the names that check found
undefined in the C build, and the few it defines whose every `#if` was read and is answered the same
(the header-only libraries' `__cplusplus`, their `extern "C"` wrappers). A name only the library's
fallbacks define counts as one nothing defines (2026-11-29, the C mode's rules above). B's 4a797289 took
`interop/c_math_classification_macros` (fpclassify, FP_NORMAL and FP_SUBNORMAL through the import).

**trio is converted.** Its harness is byte-identical (2,278 lines, the negative zero too). In the game
its math.c's FreeBSD helper type `ieee_double_shape_type` met Lua's lmathlib.c's, each private to its C
file: `c-libraries\trio\private-names.txt` renames trio's. Lua and CommonUtil format through it as
before, now through the converted trio (its functions keep C's linkage: trio.h stays their import).
The rename reaches into macro expansions too (math.c's EXTRACT_WORDS names the type: before, those
uses had bound to Lua's type, of the same layout). With ogg, zlib, glad, zstd, minizip, fontstash and
trio converted, the unit tests pass 9,501/9,501 with their CRCs checked against C++ Debug's, and the
45 menu maps match, in debug and in release.

**vorbis converts, checked on Linux** (2026-11-29; its Windows gates are still to run). It is a scoped
library whose C functions keep C's names: the game's one caller is sdl-mixer's decoder_vorbis.c, which is
C. It needed the converter's rules in "What vorbis needed" above, and two new files in `c-libraries\NAME`:
- `exclude.txt`: the library's files its conversion leaves out, as the game's build does. vorbis's is
  barkmel.c, a program with its own main (c-libraries.cmd's CLIBEX_NAME, harness.cmd).
- `c-sources.txt`: C files both of the harness's builds compile, below FACTORIO\libraries. vorbis's are
  ogg's, which vorbis calls and the game no longer builds as C. harness.cmd compiles them with the
  driver, and links their objects into the kpp build.

Its includes.txt also names ogg's header directories, which the converted files import. Its harness
(`harness/vorbis.c`) runs the encoder at several qualities and bitrates. It then reads every .ogg file
of data\ through vorbisfile, as SDL_mixer reads it, with seeks and with damaged and cut streams. On
Linux (clang 19, the game's sources of 895f5a5b, 4,543 .ogg files), both builds print the same 5,832
lines, in debug and in release. So does a third build, its driver left C and linked with the converted
vorbis as sdl-mixer's C is: the game's own boundary, which the converted driver does not cross.

The swap is on wube/kpp-factorio's branch claude/project-thread-6qpo9g: the converted files in
libraries/vorbis, and build.kpp using them instead of the C library. On Linux the game links with it
(`kpp-ci.sh --configurations debug --targets factorio-test --sysroot /`, this machine's headers) and its
tests pass but for two that open IPv6 sockets, which that machine has none of (9,586 tests,
TCPSocket.TCPSocketLogic and UDPSocket.UDPSocketLogic: "Address family not supported by protocol").
Still to run on Windows:
- harness.cmd vorbis (its exclude.txt and c-sources.txt steps have not run there yet);
- then the unit tests and the 45 menu maps in debug and release with the swap, and vorbis in
  c-libraries.cmd's list.

**opus converts, checked on Linux** (2026-11-29; its Windows gates are still to run). It is opus 1.4, a
scoped library whose C functions keep C's names (interface.txt: opus.h, opus_defines.h, opus_types.h,
opus_multistream.h and opus_projection.h): the game's one caller is opusfile, which is C. It needed the
converter's rules in "What opus needed" above, and its own decisions in `c-libraries\opus`:
- defines.txt: USE_ALLOCA and OPUS_BUILD, as the game's build has them;
- exclude.txt: src\opus_compare.c, opus's comparison tool, a program with its own main;
- includer-headers.txt: `Inlines.h SigProc_FIX.h`;
- undefined.txt (103 names) and source-edits.txt (two), as "What opus needed" says.

Converted for Windows, Linux and FreeBSD and merged, it has no problem in the merge's report. The game's
data has no .opus file, so its harness (`harness/opus.c`) makes its own sound, with integers alone. It runs
the encoder and both decoders over about 200 configurations: each rate, mono and stereo, the three
applications, every frame duration, SILK, hybrid and CELT, FEC with lost packets, DTX and settings changed
along the way. It also runs the mode and bandwidth switches, the repacketizer, multistream (the surround
families), projection (ambisonics), damaged and random packets, and the calls the API refuses. On Linux
(clang 19, the game's sources of 895f5a5b), the C build (-O2) and the converted one, in debug and in
release, print the same 264 lines. So does a third build, its driver left C and linked with the converted
opus as opusfile's C is, which calls opus's variadic ctls through C's call: the game's own boundary.

The C build runs 93.8% of opus's lines (llvm-cov, 17,799 of 18,974), and every function but six that
opus's float build never calls:
- silk_regularize_correlations_FLP, silk_residual_energy_covar_FLP and silk_LPC_inverse_pred_gain_FLP,
  which nothing calls;
- silk_biquad_alt_stride2_c, which only the fixed-point build calls;
- opus_ifft_c, which only opus's own tests call;
- opus_alloc_scratch, which USE_ALLOCA leaves unused.

Nine bugs planted in the converted opus, one at a time, each make its output differ from C's: a constant of
celt's band energies, silk's quantization offset, the tonality analysis, the multistream decoder's 16-bit
output, the repacketizer's padding (three: the count of 255s, the last byte and opus_packet_pad's move), the
pitch analysis and celt's concealment of a lost packet.

Built for Windows on Linux (`--target windows-gnu`, llvm-mingw), the converted opus and its harness compile
and link in debug and in release, with the intrin0.h import above and the unused pass's two marks on
Windows' OPUS_GNUC_PREREQ (`[[maybe_unused]]`, which convert.cmd's unused pass writes on Windows too).
vorbis's conversion passes the same check. Neither harness ran for Windows: Wine does not start on the
Linux machine of the check.

The swap is on wube/kpp-factorio's branch claude/project-thread-6qpo9g, as vorbis's: the converted files in
libraries/opus, and build.kpp using them instead of the C library (opusfile keeps opus's C headers). On
Linux the game links with it and its tests pass but for the two IPv6 ones (9,586 tests). Still to run on
Windows:
- harness.cmd opus;
- then the unit tests and the 45 menu maps in debug and release with the swap, and opus in
  c-libraries.cmd's list.

**opusfile converts, checked on Linux** (2026-11-29; its Windows gates are still to run). It is opusfile
0.12 (its files' copyright years end at 2020; none names a version), a scoped library whose C functions keep
C's names (interface.txt: opusfile.h): the game's one caller is sdl-mixer's decoder_opus.c, which is C. It
uses opus, its sibling (uses.txt), whose names it writes qualified (`opus::opus_multistream_decode_float`),
and ogg's C. The game's opusfile has no OP_ENABLE_HTTP: http.c is its file: URLs alone, and wincerts.c is
empty. It needed the converter's rule in "What opusfile needed" above, and its own `c-libraries\opusfile`:
- inputs.txt and c-headers.txt: ogg's and opus's headers, parsed and not written (opusfile tests
  `#if defined(OPUS_SET_GAIN)`);
- undefined.txt: its 35 #if names;
- links.txt: the C opus, which the harness's C build links and its kpp build replaces with the converted
  one; c-sources.txt: ogg's, as vorbis's. harness.cmd's conversion of a used library now leaves out the
  files its exclude.txt names too (opus's opus_compare.c, which has a main).

Converted for Windows, Linux and FreeBSD and merged, it has no problem in the merge's report. The nullptr
pass finds no literal 0, and the unused pass marks the two parameters of Windows' OP_GNUC_PREREQ, as
opus's. The game's data has no Ogg Opus file, so its harness (`harness/opusfile.c`) makes 48 with ogg and
opus: mono to 7.1, chained, beside another logical stream, with granules that wrap, jump or start late,
empty links, cut, damaged and reordered pages and broken headers. It reads each as SDL_mixer does
(op_open_callbacks, op_test_callbacks) and from memory, with each read function, seeks by sample and by
byte, each gain with dither and without, and a decode callback. It also runs the tags and picture
parsers, opus_head_parse and op_test, and reads the chained file from disk through opusfile's stdio
functions and file: URLs. On Linux (clang 19, the game's sources of 895f5a5b), the C build (-O2) and the
converted one, in debug and in release, print the same 980 lines. So does a third build, its driver left C
and linked with the converted opusfile and opus, as sdl-mixer's C is. The C build runs 96.9% of opusfile's
lines (llvm-cov, 2,923 of 3,018) and every function but op_fdopen, which takes a file descriptor.

Eleven bugs planted in the converted opusfile, one at a time, each make its output differ from C's:
- the head's version check and the tags' comment count check;
- a gain tag's sign, the tag names' case and the track gain;
- the granules' arithmetic and a seek's discard count;
- the dither's random numbers and the rounding without dither;
- the memory stream's seek from the end and a URL escape's hex digit.

Three of these needed cases added to the harness: heads of family 0 at each version and length, a tags packet
of empty comments, and a file: URL with escapes. opusfile's op_unescape_url_component writes an escape's
character in place of its % and keeps the two digits after it, so `harness-%4F%6b.opus` names
`harness-O4Fk6b.opus`, which the harness writes for it. That is one of four quirks of opusfile's own that both
builds share:
- the unescaping;
- a seekable file whose first link is empty skips the next link's sound;
- a read at a last link that is empty returns -632, as op_decode_clear resets od_buffer_size but not
  od_buffer_pos;
- op_test_memory leaks 24 bytes when op_test_open fails.

Built for Windows on Linux (`--target windows-gnu`, llvm-mingw), the converted opusfile and its harness
compile and link in debug and in release; the harness did not run there. Still to run on Windows:
- harness.cmd opusfile, on a checkout from before opus's swap, whose build still has opus.lib (links.txt);
- then the unit tests and the 45 menu maps in debug and release with the swap, and opusfile in
  c-libraries.cmd's list.

**vorbis, opus and opusfile on Linux arm64** (2026-11-29). The game builds for Linux arm64, and the first
conversions of vorbis and opus had x86-64's code alone: vorbis's os.h converts SSE2's cvtsd2si
(vorbis_ftoi), opus's float_cast.h SSE's cvtss2si (float2int), and opus's and opusfile's c-imports.kpp
imported intrin.h. Built for linux-arm64, opus and opusfile stopped at immintrin.h's `#error`, and vorbis at
"codegen does not support the x86 intrinsic _mm_load_sd for aarch64-unknown-linux-gnu". With "What Linux
arm64 needed" above and `c-libraries\vorbis` and `c-libraries\opus`'s arm64.txt, undefined.txt (arm64's
names) and source-edits.txt (os.h's default vorbis_fpu_setround and vorbis_fpu_restore are functions, and
float_cast.h's last float2int; each of opus's calls passes a float, so the function's value is the macro's),
Linux's code is x86-64's under `config::arch == Arch::X86_64` and C's own fallback under
`config::arch == Arch::Arm64` (`floor(f+.5)`, `floor(.5+flt)`; the game's opus has no config.h, so no
HAVE_LRINTF). Windows' and FreeBSD's code is as before, and opusfile's differs only by the import. The merge
of the merged Linux text with FreeBSD's writes x86-64's code once per platform (vorbis's os.kpp).

Checked on Linux (clang 19, the game's sources of 895f5a5b), after the nullptr and unused passes (run here for
linux-arm64 too, where they find nothing more):
- on x86-64 the three harnesses print C's output as before (vorbis 5,832 lines, opus 264, opusfile 980), in
  debug and in release;
- arm64's code on x86-64: the merged files with their two arch conditions swapped, built for x86-64 Linux,
  against C's sources with float_cast.h's and os.h's x86 branches off (`#if 0` at float_cast.h:65 and
  os.h:148), as an arm64 C build takes them. The fallbacks round a half up where SSE's conversions round it
  to even, so that C build's output differs from x86-64's in 777 of vorbis's lines, 166 of opus's and 91 of
  opusfile's; the converted code prints it byte for byte, in debug and in release;
- for linux-arm64 (`--target linux-arm64`, a focal arm64 sysroot), the three harnesses with the merged
  libraries compile and link in debug and in release. None ran: no arm64 machine or emulator was used.
  On a Linux host, kpp compiles its exception personality (Driver/Runtime.cpp) for aarch64 without the
  sysroot, and clang then reads the host's x86-64 glibc headers (`bits/libc-header-start.h` not found); a
  clang that adds the sysroot was used. A Windows host has no such headers to read.

**sdf converts, checked on Linux** (2026-11-29; its Windows gates are still to run). It is the first of the
header-only C libraries the game compiled into kpp-native's header_only.c (in Factorio's C++, inside its own .cpp
files): Mikko Mononen's signed distance field generator, which the game runs on a sprite's alpha
(AtlasBuilder's generate_sdf: sdfBuildDistanceFieldNoAlloc at radius 8, in a margin of 8 empty pixels). A scoped
library (interface.txt: sdf.h; the game writes `sdf::sdfBuildDistanceFieldNoAlloc`), its `c-libraries\sdf` needs
no undefined.txt. Its three macro constants are constants of its scope; SDF_BIG, `1e+37f`, is a TODO of the report,
as the converter takes no literal with an exponent's sign for a constant (nothing but sdf.h uses it, where its use
is written out). Such a library has no .lib of its own, so harness.cmd now builds one with an
`implementation.c` (header_only.c's part of it: `#define SDF_IMPLEMENTATION` and the header) beside the driver,
with the flags of the library its clib.txt names (kpp-native), and links none of that library's .lib.

Converted for Windows, Linux and FreeBSD and merged, it has no problem in the merge's report, and the nullptr and
unused passes find nothing (for linux-arm64 too). Its harness (`harness/sdf.c`) draws its own images with integers
alone (each pixel's coverage counted on 8 by 8 subsamples): discs, rings, boxes, edges at an angle, triangles,
strokes, hairlines, a sprite in the game's margin, full pixels beside empty ones (the generator's special case),
noise, a ramp, solid images and a tile whose gradient nearly cancels, at sizes from 1 by 1 to 256 by 256. It gives
each to the three functions, at radii from 0.5 to 64, with rows longer than the image and in place, and prints a
hash of the output with the bytes around it and of sdfBuildDistanceFieldNoAlloc's scratch memory (each pixel's
squared distance and nearest point). On Linux (clang 19), the C build (-O2) and the converted one, in debug and in
release, print the same 7,709 lines. The C build runs all 240 of sdf.h's lines and every branch but two:
`gy < 0.000f` after gy's fabsf, and malloc's failure.

Nine of eleven bugs planted in the converted sdf, one at a time, make its output differ from C's:
- the slack, the number of passes and the left neighbour's comparison;
- the special case, the gradient's normalization and the nearest point's sign;
- the borders and the output's scale;
- sdf__edgedf's sqrt taken in float, which shows only in the scratch memory's hash (149 lines).

The other two change a float's last bit where no byte of the output shows it: a comparison with `1.0f-a1` in
place of `1.0-a1`, and sdfCoverageToDistanceField's sqrt in float. Factorio's C++ compiles sdf.h as C++, in
BitmapUtil.cpp, where its two `sqrt` of a float take <cmath>'s float overload if the headers before it declare one
(not checked here); header_only.c compiled it as C, and the conversion keeps C's double, the kpp game's.

Built for Windows (`--target windows-gnu`, llvm-mingw) and for linux-arm64 (the focal sysroot), the converted sdf
and its harness compile and link in debug and in release; neither ran. The swap is on wube/kpp-factorio's branch
claude/project-thread-6qpo9g: libraries/sdf with build.kpp, the game's use of it, header_only.c without sdf's part
and BitmapUtil's call qualified. On Linux the game links with it and its tests pass but for the two IPv6 ones
(9,586 tests; none of them builds a distance field). Still to run on Windows:
- harness.cmd sdf (its C build takes kpp-native's flags.txt, which every checkout's build writes);
- then the unit tests and the 45 menu maps in debug and release with the swap. For sdf in c-libraries.cmd's
  list, programs\factorio\native\header_only.c loses sdf's part, as the game's did.

**stb_rect_pack converts, checked on Linux** (2026-11-29; its Windows gates are still to run). It is stb_rect_pack
0.10, header-only, which the game packs the sprites it compresses with (TextureProcessor: a staging texture's
blocks, one rectangle at a time). Factorio's copy is imgui's, libraries\imgui\stb_rect_pack.h, so its
`c-libraries\stb_rect_pack` has a directory.txt naming the directory of its sources where it is not the library's
name (harness.cmd reads it; convert.cmd and c-libraries.cmd do not yet, for no listed library has one). A scoped
library (interface.txt: stb_rect_pack.h; the game writes `stb_rect_pack::stbrp_pack_rects`), its C functions keep
C's names: nothing clashes with them, as imgui's own copy is static to imgui_draw.cpp and stb_truetype's fallback
packer is fontstash's private names. Factorio's TextureProcessor.cpp made it static to itself (STBRP_STATIC);
header_only.c compiled it extern, and so does the conversion. undefined.txt: STBRP_LARGE_RECTS, STBRP_STATIC,
`__cplusplus`, the fallbacks STBRP_ASSERT and STBRP_SORT (assert and qsort, C's), and `_DEBUG`, which only a
debug C runtime defines: kpp-native's is /MT, so the C build never ran its checks of the skyline, which assert
alone. STBRP__NOTUSED, `(void)(v)` for MSVC and `(void)sizeof(v)` for the others, is written as one
`if constexpr` of config::platform.

Converted for Windows, Linux and FreeBSD and merged, it has no problem in the merge's report, and the nullptr
and unused passes find nothing (for linux-arm64 too). Its harness (`harness/stb_rect_pack.c`) packs the game's
way (one rectangle of a sprite's size in blocks at a time, into targets of the game's shapes, a new target when
one does not fit), batches with each heuristic, fewer nodes than the target's width (widths rounded up) and
running out of nodes allowed, and rectangles of no width or height, larger than the target, as large as it and
many of one size (whose order C's qsort decides, in both builds). It prints where each rectangle went and the
skyline after each call (each node's place and which node it is) and the free list's length. On Linux (clang
19), the C build (-O2) and the converted one, in debug and in release, print the same 1,628 lines. The C build
runs 205 of stb_rect_pack.h's 215 lines; the other 10 are rect_width_compare, which nothing calls, and the
default of stbrp_setup_heuristic's switch, which no context reaches.

Nine of ten bugs planted in the converted stb_rect_pack, one at a time, make its output differ from C's:
- the sort's second key, the unsort and the empty rectangles' test;
- the waste's sum, the quantized width, bottom-left's comparison and best fit's height test;
- the skyline's sentinel, and the stitch of the skyline after a placement (in debug its asserts stop it).

The tenth, best fit's tie-break by `xpos <= best_x`, picks the same place. Built for Windows (windows-gnu) and
for linux-arm64, the converted stb_rect_pack and its harness compile and link in debug and in release; neither
ran. The swap is on wube/kpp-factorio's branch: libraries/stb_rect_pack with build.kpp, the game's use of it,
header_only.c without its part, and TextureProcessor's types and calls qualified (`stb_rect_pack::stbrp_node`)
without its two forward declarations. On Linux the game links with it and its tests pass but for the two IPv6
ones (none of them packs a sprite). Still to run on Windows:
- harness.cmd stb_rect_pack;
- the unit tests and the 45 menu maps in debug and release with the swap. For stb_rect_pack in c-libraries.cmd's
  list, c-libraries.cmd and convert.cmd read its directory.txt (CLIBSRC_NAME, CLIBINC) and write the conversion
  to libraries\stb_rect_pack, where the game has it (not libraries\imgui, imgui's), and
  programs\factorio\native\header_only.c loses its part.

**jc_voronoi converts, checked on Linux** (2026-11-29; its Windows gates are still to run). It is Mathias
Westerdahl's Voronoi diagram generator 0.3, header-only, from which the game picks the connections it draws
between a logistic network's roboports and to one about to be placed (Triangulation: of a cell's neighbors, those
whose Voronoi regions share an edge, kept in LogisticCell's `edges` for rendering, not as game state).
Factorio's copy is C++ (it rounds the bounds with std::floor and std::ceil), which kpp-native's jc_voronoi.cpp
compiled with Triangulation.cpp's configuration. The conversion reads it as C (`c-libraries\jc_voronoi`):
- defines.txt: the implementation, JCV_REAL_TYPE double, fabs and sqrt, and kppMathAtan2 for JCV_ATAN2: the
  game's deterministic Math::atan2, which Triangulation defines for C and the library declares in a hand-written
  file (`added\libraries\jc_voronoi\kppMathAtan2.kpp`);
- source-edits.txt: std::floor and std::ceil written as C's floor and ceil (of a double, the same functions), and
  the game's distance, a function-like macro, which defines.txt does not give: the larger of the two magnitudes,
  defined before the library's Euclidean fallback;
- undefined.txt: `__cplusplus` (the C++ build's, which jc_voronoi.h tests for its declarations' `extern "C"` and
  for MSVC C's `inline`), and the fallback JCV_PI, a float (3.14159274f), which the conversion keeps a float: the
  angle the edges are sorted by adds 2 * JCV_PI in float's precision.

A scoped library (interface.txt: jc_voronoi.h; the game writes `jc_voronoi::jcv_diagram_generate`), its C
functions keep C's names. Its structs keep `#pragma pack(push, 1)` as `[[packed]]` (jcv_site is 28 bytes,
jcv_diagram 60). Converted for Windows, Linux and FreeBSD and merged, it has no problem in the merge's report; the
nullptr pass writes 37 literal 0s as nullptr, and the unused pass finds nothing (for linux-arm64 too).

Its harness (`harness/jc_voronoi.c`, with a copy of the game's atan2) builds the diagrams of:
- one to three points, collinear points, squares (four points on a circle) and grids of them, staggered too, as
  roboports are placed, at negative and at large map positions;
- random map positions, from 5 to 5,000, clustered, transposed, with duplicates, on lines and in four clusters,
  and a cell beside, inside and on a grid (the game's preview);
- arbitrary doubles, points in a rectangle, outside it and on its border, and 400 small diagrams of 3 to 8 points;
- a diagram generated again before it was freed.

Each is built through jcv_diagram_generate_useralloc (its blocks filled with a pattern, their sizes logged) and
through jcv_diagram_generate (the game's call). The harness prints the public structs' sizes and offsets, and
for each diagram every edge (its sites' indices, its ends and its line) and every site's edges in their order
(neighbor, ends, angle), the doubles as their bits (a hash for more than 40 points). On Linux (clang 19), the
C++ build (-O2) and the converted one, in debug and in release, print the same 6,125 lines. The C++ build runs
829 of jc_voronoi.h's 840 lines. The other 11 are unreachable: the edge pool, which nothing fills; a block of
more than 16 KB; two half edges whose sites are at one point (duplicates are removed first); popping or peeking
an empty queue.

Sixteen of eighteen bugs planted in the converted jc_voronoi, one at a time, change its output or stop it (an
assert, a crash, or a loop that the memory cap ends):
- JCV_PI as a double, jcv_site not packed, the sort's x order, the distance as the smaller magnitude;
- an edge's line divided by the other difference, the clipping's two rejections, which side of a half edge a
  point is, atan2's arguments swapped, the angle's wrap at 0, the edges' sort on ties, an edge's ends not flipped;
- a corner gap's test, the bounds' floor as ceil, the margin, the first two points' duplicate kept.

The other two do not: the event queue's tie-break by `>=` (two events at one place, in the other order), and the
parallel test's threshold in double precision (no determinant falls between float's 0.00001 and double's).

Built for Windows (windows-gnu) and for linux-arm64, the converted jc_voronoi and its harness compile and link in
debug and in release; neither ran. kpp-native's C++ compiled for linux-arm64 with the flags kpp gives the C
libraries (-O2; this sysroot has no C++ headers, so the host's stood in) has 19 fused multiply-adds (16 fmadd, 3
fmsub; 16 at -O0) in the functions that place the edges: clang contracts by default (-ffp-contract=on), and
x86-64's baseline has no FMA. kpp's build of the conversion has none (-ffp-contract=off, design.md 2), so the
game's triangulation on arm64 now rounds as x86-64's does (it decides only which connections are drawn).

The swap is on wube/kpp-factorio's branch: libraries/jc_voronoi with build.kpp, the game's use of it, kpp-native
without jc_voronoi.cpp and include/kpp_jc_voronoi.h, src/c-imports.kpp without its import, and Triangulation's
types and calls qualified (`jc_voronoi::jcv_point`). On Linux the game's debug build links with it, and its 9,586
tests pass but for the two that open IPv6 sockets, which that machine has none of; the Roboport suite's 63 tests
generate 229 diagrams and check each roboport's edges against its neighbors. Still to run on Windows:
- harness.cmd jc_voronoi (it compiles implementation.cpp on its own, with all of kpp-native's flags);
- the unit tests and the 45 menu maps in debug and release with the swap. For jc_voronoi in c-libraries.cmd's
  list, programs\factorio\native loses jc_voronoi.cpp and include\kpp_jc_voronoi.h, as the game's did.

**stb_image_resize converts, checked on Linux** (2026-11-29; its Windows gates are still to run). It is Jorge L
Rodriguez's image resizer 0.96 (stb), header-only, through which the game scales a sprite's alpha before its
signed distance field (AtlasBuilder: one channel, by the sprite's pre-scale, into an image with a margin of 8,
from its scratch memory) and the loading screen's company logo (four channels): BitmapUtil::imageResize calls
stbir_resize_uint8_generic, linear, with no alpha channel, clamped edges and the default filters (Catmull-Rom up,
Mitchell down). kpp-native's header_only.c compiled it with BitmapUtil.cpp's configuration. Factorio's copy is
libraries\stb_image\stb_image_resize.h, so `c-libraries\stb_image_resize` has a directory.txt (stb_image); the
game has the conversion at libraries/stb_image_resize, a library of its own. The conversion reads it as C:
- defines.txt: the implementation, and kppStbirMalloc and kppStbirFree for STBIR_MALLOC and STBIR_FREE (names, so
  the calls keep their arguments): the game's stbirCustomMalloc and stbirCustomFree, which BitmapUtil defines for
  C and the library declares in a hand-written file (`added\libraries\stb_image\kppStbirAllocation.kpp`);
- source-edits.txt: its inline (MSVC's `__forceinline`, none elsewhere) and its unused parameters' casts (MSVC's
  `(void)(v)`, `(void)sizeof(v)` elsewhere) made one text for every compiler. Without them the merge keeps the
  whole implementation twice, Windows' and Linux's and FreeBSD's (4,281 lines, differing in those words alone),
  and a harness on Linux runs only the second; with them it is one (2,305 lines);
- undefined.txt: STB_IMAGE_RESIZE_STATIC, its debug and option switches (STBIR_DEBUG_OVERWRITE_TEST,
  STBIR_NON_IEEE_FLOAT, STBIR_NO_ALPHA_EPSILON, STBIR_SATURATE_INT, STBIR__SATURATE_INT), `__cplusplus`, and the
  fallbacks the C build took (STBIRDEF, STBIR_ASSERT, the default filters, STBIR_PROGRESS_REPORT,
  STBIR_MAX_CHANNELS, STBIR_ALPHA_EPSILON).

A scoped library (interface.txt: stb_image_resize.h; the game writes
`stb_image_resize::stbir_resize_uint8_generic`), its C functions keep C's names. Converted for Windows, Linux and
FreeBSD and merged, it has no problem in the merge's report, and the nullptr and unused passes find nothing (for
linux-arm64 too).

Its harness (`harness/stb_image_resize.c`, which defines the allocator as the game does) resizes:
- the game's two ways, at its sizes and scales: a sprite's alpha into a framed image from the scratch memory
  AtlasBuilder sizes, and the logo through malloc;
- every data type (8, 16 and 32 bits, float) in both color spaces, with 1 to 5, 8 and 64 channels, with no alpha
  channel and with one, first or last, with each of its flags;
- with each filter and edge mode on each axis, up, down, at the same size and mixed; at subpixel scales and
  offsets, from regions, with rows longer than the image in the input and the output; through the easy and medium
  APIs;
- with a context one byte too small (the allocation fails) and an alpha channel past the channels (refused), and
  in 1,500 random small configurations.

For each call it prints the result, the memory asked for and a hash of the output with the bytes around it and in
its rows' padding (none may change), a small output in full. On Linux (clang 19), the C build (-O2, its asserts
on) and the converted one, in debug and in release, print the same 5,481 lines. The C build runs 1,322 of
stb_image_resize.h's 1,358 lines. The other 36:
- the zero filter's support, which nothing calls;
- the edge's branches that a pixel within the margin never takes (the returns marked NOTREACHED, a reflection past
  twice the image);
- the switches' defaults for an unknown edge, type or color space, and refusals that an assert comes to first
  (channels, filters, memory);
- the ring buffer's reset when its last scanline is popped, which neither loop reaches, and a break at the
  coefficients' width in the normalization.

The library's own checks of its coefficients are asserts. The game's C build compiled them out (kpp builds the C
libraries with NDEBUG); the conversion keeps them as kpp's assert, as every converted library keeps C's
(Factorio's C++ debug build has them too), so kpp's debug build stops where one fails. They fail at many sizes
(from 1 to 48 pixels each way):
- the box filter where the sizes' ratio is not whole;
- the triangle downsampling where it is not whole;
- Catmull-Rom downsampling by 7 or more;
- at subpixel offsets (a coefficient's sum outside 0.9 to 1.1, or a zero inside a filter's range).

The harness keeps to the configurations they pass (for Catmull-Rom, downsampling by less than 6). They never fail
for the game's call: its default filters pass every check on each axis from 1 to 2,048 pixels at scales from 0.05
to 1.5 (478,804 calls). Where the image is no larger than the filter's margin, a reflected edge reads past the
image (it reflects -n, which may be past the other end). The harness reflects only larger images, and the game
clamps.

Twenty-three of twenty-four bugs planted in the converted stb_image_resize, one at a time, change its output (or
stop the debug build at the library's asserts):
- the sRGB table's index and mantissa bits, the sRGB curve's linear slope, Catmull-Rom's and Mitchell's constants;
- the reflected and wrapped edges, the zero edge's last row, the center's shift, a region's shift axis, the
  default vertical filter;
- the alpha epsilon, a negative alpha's reciprocal, 8-bit rounding, 16-bit sRGB's scale, the normalization's
  scale, sRGB's alpha flag, the table of the channels in the color space;
- the ring buffer's spare entry, the decode buffer's margin, a fourth channel's index in the horizontal and the
  vertical resampler, the memory asked for.

The other one, the reciprocal of a zero alpha as 1 instead of 0, cannot change an output: where alpha is 0 the
colors were multiplied by it.

Built for Windows (windows-gnu) and for linux-arm64, the converted stb_image_resize and its harness compile and
link in debug and in release; neither ran. kpp-native's C compiled for linux-arm64 with the flags kpp gives the C
libraries has 112 fused multiply-adds (66 fmadd, 43 fmla, 1 fmsub, 2 fnmsub) in the resamplers, the filters and
the encoder. kpp's builds of the conversion have none, so on arm64 the resized sprites now round as x86-64's do.

The swap is on wube/kpp-factorio's branch: libraries/stb_image_resize with build.kpp, the game's use of it,
header_only.c without its part, src/c-imports.kpp without its import, and BitmapUtil's call qualified
(`stb_image_resize::stbir_resize_uint8_generic`). On Linux the game's debug build links with it, and its 9,586
tests pass but for the two that open IPv6 sockets. Still to run on Windows:
- harness.cmd stb_image_resize;
- the unit tests and the 45 menu maps in debug and release with the swap (the menus load the sprites whose
  distance fields follow the resize). For stb_image_resize in c-libraries.cmd's list, c-libraries.cmd and
  convert.cmd read its directory.txt and write the conversion to libraries\stb_image_resize,
  programs\factorio\native\header_only.c loses its part, and overrides\src\Graphics\BitmapUtil.kpp's comment names
  the library.

**stb_dxt converts, checked on Linux** (2026-11-29; its Windows gates are still to run). It is stb_dxt 1.08b,
Fabian Giesen's DXT compressor as Sean Barrett ported it to C, header-only. The game compresses the sprites it
loads into BC1, BC3, BC4 and BC5 with DXTCompression, its own compressor, SSE where it has it, which calls
stb_dxt's internals, static in stb_dxt.h ("stb_dxt's internals" below): stb__InitDXT and the single-color tables
it fills, stb__OMatch5 and stb__OMatch6, and stb__CompressAlphaBlock for BC4 and BC5, on every processor;
stb__MatchColorsBlock and stb__DitherBlock where it dithers; and without SSE, stb__EvalColors,
stb__OptimizeColorsBlock and stb__RefineBlock too. kpp-native's header_only.c compiled it and gave those C names
of their own (kpp_stb__*). Factorio's copy is libraries\stb_image\stb_dxt.h (directory.txt: stb_image); the game
has the conversion at libraries/stb_dxt. The conversion reads it as C (`c-libraries\stb_dxt`):
- defines.txt: the implementation (not header_only.c's STB_DXT_STATIC, which made the functions that file's own);
- source-edits.txt: the seven internals and the two tables the game uses made the library's (not static), so the
  game writes `stb_dxt::stb__OptimizeColorsBlock` and `stb_dxt::stb__OMatch5`;
- undefined.txt: STB_DXT_STATIC, STB_DXT_USE_ROUNDING_BIAS, `__cplusplus`, STBI_FABS (the implementation's
  misspelling of STBD_FABS at its include of math.h, which it includes either way), and the fallbacks the C build
  took (STBD_ABS, STBD_FABS, STBD_MEMSET).

implementation.c, harness.cmd's C side, compiles stb_dxt.h as header_only.c did, with the internals under the
conversion's names. Two changes to the converter's C mode, each with a cppinput case:
- the game's C++ names for stb_dxt's internals (knownMacros: stb__InitDXT is kpp_stb__InitDXT, ...) are no longer
  written in a C file, such as stb_dxt.h converted: there they are the library's own
  (`c_keeps_its_names_that_the_game_renames`);
- in C, a file's prototype of a scoped library's function and its extern declaration of the library's variable,
  with no body or initializer and not static (the harness's of the internals), declare the library's: they are
  removed and the uses qualified, as a C++ redeclaration of a library's name already was
  (`c_own_declarations_of_a_scoped_librarys_names`).

With them, the other 15 libraries of c-libraries convert byte for byte as before (their CONVERSION.md differs in
the output's path alone), and stb_dxt's conversion in the internals' names alone. A scoped library (interface.txt:
stb_dxt.h), its C functions keep C's names. Converted for Windows, Linux and FreeBSD and merged, it has no problem
in the merge's report; the nullptr pass writes 2 literal 0s as nullptr (the extreme colors' pointers), and the
unused pass finds nothing (for windows-gnu and linux-arm64 too).

Its harness (`harness/stb_dxt.c`) prints the tables before and after stb__InitDXT, and calls:
- each internal on its own, on 2,000 to 4,000 blocks of each of 13 kinds (noise, a constant color, one whose alpha
  alone varies, two colors, a gradient, near a constant, grays, one channel, a palette, extremes, a sprite's edge,
  steps, colors across the gray axis), with endpoints from the block as the compressor finds them, at random and
  equal, and masks of four kinds; stb__EvalColors for every endpoint against its complement, every second endpoint
  for two first ones and 200,000 pairs at random; stb__CompressAlphaBlock at strides 1 to 4 on eight kinds of
  alpha;
- the library's three functions in each mode on the same kinds of blocks;
- the game's compressor without SSE (DXTCompression's other branch, as it has it) on five sprites it draws at
  seven sizes, into BC1, BC3 (dithered in high quality too), BC4 and BC5, with borders of 0 to 2 pixels and the
  padding of BitmapUtil's copyAnd4x4BlockCompressWithDuplicatedBorder.

It prints a few results of each in full and the rest as hashes. On Linux (clang 19), the C build (-O2) and the
converted one, in debug and in release, print the same 1,446 lines. The C build runs all of stb_dxt.h's 359 lines
and takes each of its 126 branches; at -O0 it prints the same, and AddressSanitizer and MemorySanitizer find
nothing. UndefinedBehaviorSanitizer finds left shifts of negative values in the dithered match and a mask shifted
past int's range (`lmask << (y*8)`): C leaves them undefined, and kpp (C++20's rules) defines them as clang's C
build computes them.

All 36 bugs planted in the converted stb_dxt, one at a time, change its output:
- the 8-bit multiply's rounding, a 16-bit color's green mask, the interpolation's weights and the fourth color;
- the single-color tables' tolerance, tie-break, quantization offset and 6-bit expansion;
- dithering's weight and green table, the match's half point, its tie at c0, and its dithered scale, error and row
  shift;
- the mean's rounding, the covariance, the power iteration's count, the luma fallback's threshold and green
  weight, the axis's scale, the extremes' tie, the clamp's upper bound;
- the refinement's singular test, its average's rounding, weights, green scale and rounding, and its count;
- the constant block's and the swapped endpoints' masks, the alpha bias, first value and index swap, DXT5's alpha
  channel and BC5's second channel.

The thirteenth kind of block came from the luma fallback's green weight, which the first twelve missed:
stb__OptimizeColorsBlock falls back to luma weights where its power iteration finds no axis, which near a constant
color, the only other blocks that reach it, no change of a weight by one reorders. Colors in the plane across the
gray axis, in pairs about a middle color and with equal ranges, make the ranges where the iteration starts the
covariance's null vector, so the fallback orders colors that differ by up to 48.

Built for Windows (windows-gnu) and for linux-arm64, the converted stb_dxt and its harness compile and link in
debug and in release; neither ran. header_only.c's stb_dxt compiled for linux-arm64 with the flags kpp gives the C
libraries has 27 fused multiply-adds (24 in stb__OptimizeColorsBlock's covariance and power iteration, 3 in
stb__RefineBlock). kpp's builds of the conversion have none, so on arm64, where the game compresses with these
internals alone, they round as on x86-64.

The swap is on wube/kpp-factorio's branch: libraries/stb_dxt with build.kpp, the game's use of it,
DXTCompression's calls and tables qualified (`stb_dxt::stb__CompressAlphaBlock`, `stb_dxt::stb__OMatch5`),
BitmapUtil's mode the game's own constant (`DXTCompression::STB::STB_DXT_NORMAL`, 0 as the import's macro was),
kpp-native without header_only.c, whose last part stb_dxt was, and include/kpp_stb_dxt.h, and src/c-imports.kpp
without its import. On Linux the game's debug build links with it, and its 9,586 tests pass but for the two that
open IPv6 sockets; four of TestBitmapUtil's compress images into BC3 and BC4, there with SSE, through the
library's tables (a constant block) and stb__CompressAlphaBlock (BC4). Still to run on Windows:
- harness.cmd stb_dxt;
- the unit tests and the 45 menu maps in debug and release with the swap. For stb_dxt in c-libraries.cmd's list,
  c-libraries.cmd and convert.cmd read its directory.txt and write the conversion to libraries\stb_dxt,
  programs\factorio\native loses header_only.c and include\kpp_stb_dxt.h, and the converter loses its knownMacros
  entries for the internals and its import of kpp_stb_dxt.h for `<stb_image/stb_dxt.h>`, so that the game's C++
  names are the library's.

**open-vcdiff converts, checked on Linux** (2026-11-30; its Windows gates are still to run). It is open-vcdiff,
Google's RFC 3284 (VCDIFF) encoder and decoder, in C++. The game applies the updater's patches with its decoder
(Updater::processDiff calls VCDiffDecoder::Decode) and links no encoder. kpp-native compiled the library as C++
and gave the game a C function of its own (native/open_vcdiff_c.cpp's kppVcdiffDecode), on which
overrides/added/src/OpenVcdiff.kpp declared the game's VCDiffDecoder. It is the first C++ library converted as the
game's code is, not in C mode, and the first beside crc32fast; its directory is `cxx-libraries\open-vcdiff`:
- sources.txt names the decoder's seven .cc files (addrcache, codetable, decodetable, headerparser, logging,
  varint_bigendian, vcdecoder). They are given beside the library's directory, whose headers the conversion
  reads (its --ext has no .cc), so the encoder's six .cc files are not converted. Neither are its 11 headers,
  which no decoder file includes;
- uses.txt names zlib, the converted one, whose adler32 checksum.h calls (`zlib::adler32`);
- c-sources.txt names zlib's adler32.c, for the C++ build's link.

The conversion takes the game's overrides, among them two source edits of logging.h:
- `std::cerr.flush()` is `fflush(stderr)`: kpp's std::cerr writes to C's stderr and has no flush of its own;
- VCD_DFATAL is VCD_ERROR in every configuration, as in the library the game linked (build.kpp's fromSource
  defines NDEBUG and not DEBUG). With DEBUG's text in debug, each of its 27 uses would differ between the
  configurations, which the merge cannot write as one.

One change to the converter came with it, with a cppinput case (`stream_insertion_macro_written_out_at_its_uses`).
An object-like macro that is another name for one that starts a stream insertion is written out at its uses, as
that one is: `#define VCD_DFATAL VCD_ERROR`, where VCD_ERROR is `std::cerr << "ERROR: "`. It stayed a TODO, and its
27 uses named nothing. The case's other two macros had been LOG_ERROR and LOG_WARNING. Those are the names of the
game's own logging macros, which the converter knows, so they are now REPORT_ERROR and REPORT_WARNING. With the
change, the 74 cppinput cases pass, and the 16 libraries of c-libraries convert byte for byte as before.

It was converted for Windows, Linux and FreeBSD in debug, release and final, and merged. Its 13 files have no
problem in the merge's report. The this pass writes 543 `This::`, all in the library; the explicit-by-default,
nullptr and unused passes find nothing. With a file that calls it as the game does, it checks with 0 errors for
Linux and windows-gnu in debug, release and final.

Its harness (`harness/open-vcdiff.cpp`) is C++, since the library has no C interface. It writes its deltas itself
(RFC 3284, with open-vcdiff's SDCH extensions) and decodes each one twice: as the game does, and through the
streaming decoder in chunks. Its cases are:
- every opcode of the default code table, and sizes written after it;
- each address mode (SELF, HERE, the NEAR and SAME caches);
- copies from the source segment and from the target (overlapping ones too), runs, and instructions of size 0;
- windows whose source segment is the dictionary's, the target's (VCD_TARGET) or none, one window or many;
- the standard format and SDCH's (interleaved sections, Adler-32 checksums);
- custom code tables, valid ones and ones the decoder refuses;
- headers and windows wrong in each way the decoder checks, each limit at its largest value and one past it,
  deltas cut at every length, and random damage to valid ones;
- the decoder's limits, and its calls in the wrong order;
- deltas between the files of harness/open-vcdiff.inputs, written by a greedy encoder of its own, as the
  updater's are.

For each case it prints whether the decoding succeeded, the size and a hash of what it decoded, and whether that
is the target the delta was written for. The library's messages go to stderr, after their case's number, and
harness.cmd now compares what both builds write there too. That holds for every library, so the C libraries'
harnesses need a run with it on Windows; of their drivers, only crc32fast's writes to stderr.

On Linux (clang 19), the C++ build (-O2) and the converted one print the same in debug and in release: 12,021
cases, 12,053 lines, and 33,267 lines on stderr. The C++ build runs 84.9% of the library's 1,538 lines. Leaving
out the encoder's EncodeAddress and VarintBE's encoding functions (143 lines, which the decoder never calls), it
runs 93.5% (1,305 of 1,395). Most of the rest are the decoder's checks of its own state (VCD_DFATAL's "Internal
error: ..."), which no delta reaches. At -O0, AddressSanitizer and UndefinedBehaviorSanitizer find nothing, and
the build prints the same.

The harness found two things:
- kpp printed a usize of 2^31 or more as its low 32 bits, as an i32: `std::cerr << size`, where StderrStream's
  operator<< for i32, i64 and u32 tied and kpp called the first one declared, silently. kovarex/kpp#66 makes such
  a tie the error C++'s ambiguous operator is, and gives std::cerr its u64 inserter. The numbers above are with
  #66's kpp; without it, stderr differs in 8 lines.
- open-vcdiff reads through a null pointer on a delta whose code table has 254 NEAR addresses and no SAME ones.
  Its first SAME mode, 2 + 254 as an unsigned char, is 0, so every mode is a SAME mode, of a cache it has none
  of. The harness leaves that case out. It tries 253 and 1, the largest it takes, and 254 and 1, which it refuses.

38 bugs were planted in the converted decoder, one at a time. 37 change its output:
- the address caches: the NEAR cache's next and first slots, the SAME cache's slot of an address, the HERE, NEAR
  and SAME modes, the first NEAR mode, a negative address, and the caches' size limits, each alone and together;
- varints: the overflow check and the digit mask;
- the code table: an opcode's second instruction, a size read from the stream, the rewind on a size cut short, a
  mode on an ADD or a RUN, a table's largest mode, and a NOOP's size;
- windows: a RUN's data byte, a COPY across the source and the target, the checksum's length and range, the
  window's checksum, the planned target size, the interleaved section's end, the rewind on an instruction's data
  cut short, the window, file and planned size limits, a chunk's leftover bytes, and checksums and interleaving
  outside SDCH;
- the header: the source segment's length, position and end, secondary compression of addresses, and the delta
  encoding's length.

The 38th bug, `<` for `<=` where a COPY lies wholly in the source segment, copies the same bytes: through the
split path, all of them from the source and none from the target. Five of the 37 got past the harness at first,
each at a limit no case reached. Each one's case is in it now:
- cache sizes of 128 and 127, 255 together;
- 254 and 1, which the decoder refuses as too many together rather than as too many NEAR addresses;
- window limits at the longest window's length and one below it;
- the largest checksum, 0xFFFFFFFF;
- a NOOP of size 1, as an opcode's first instruction and as its second.

The swap is on wube/kpp-factorio's branch, and build.kpp converts open-vcdiff with the game. libraries/open-vcdiff
holds the 13 files in place of the C++ sources, and is one of the game's roots, as crc32fast is. Its cLibrary and
its link go. src/OpenVcdiff.kpp and kpp-native's open_vcdiff_c.cpp go too, since Updater calls the library's own
VCDiffDecoder. utils/packager/Main.cpp, which includes the encoder, is not built from that repository.

Still to run on Windows:
- harness.cmd open-vcdiff, and the other libraries' harnesses with stderr compared;
- convert.cmd with open-vcdiff's decoder converted with the game. It is given as harness.cmd's cxx path gives it:
  the seven .cc files beside the library's directory, with zlib. programs\factorio then loses
  overrides\added\src\OpenVcdiff.kpp and native\open_vcdiff_c.cpp, and native\build.cmd's and
  link-settings.cmd's open-vcdiff;
- the unit tests and the 45 menu maps in debug and release with the swap.

**imgui converts, checked on Linux** (2026-11-30; its Windows gates are still to run). It is dear imgui 1.53, which
the game draws its debug windows with (DebugTools, ImguiSDL, DebugInfoRenderer). kpp-native compiled it as C++, and
the game called it through a generated C interface ("dear imgui through a generated C interface" above). It is the
second C++ library converted as the game's code is, after open-vcdiff; its directory is `cxx-libraries\imgui`:
- no sources.txt: the conversion takes imgui's directory, imgui.cpp, imgui_draw.cpp and imgui_demo.cpp with
  imgui.h, imgui_internal.h and imconfig.h;
- uses.txt names stb_rect_pack, the converted one. imgui_draw.cpp packs a font atlas's glyphs with the
  stb_rect_pack.h of imgui's directory, which is the game's stb_rect_pack library (c-libraries\stb_rect_pack is
  converted from that file), so the conversion calls `stb_rect_pack::stbrp_pack_rects`;
- system-libraries.txt names imm32, for imgui.cpp's Win32 IME function, whose `#pragma comment(lib)` the
  conversion drops. user32, for its clipboard, kpp links itself.

The conversion takes the game's overrides, among them:
- in-place-includes.txt, new, which kpp --convert reads: the headers a file includes as its own code, made by
  the macros the file defines before them. Each is written in place of the file's #include, as the preprocessor
  reads it, and converted as that file's code. stb_textedit.h is written in imgui_internal.h, in its namespace
  ImGuiStb (its declarations, for `#define STB_TEXTEDIT_STRING ImGuiTextEditState`), and in imgui.cpp (its
  implementation, after the functions and keys it calls). fontstash's stb_truetype.h is written in
  imgui_draw.cpp, static to that file (STBTT_STATIC) and allocating through imgui;
- source edits of imgui_internal.h, imgui_draw.cpp, imgui_demo.cpp and imgui.cpp. imgui_internal.h's ImVec2 and
  ImVec4 operators, which it declares only for a file that defines IMGUI_DEFINE_MATH_OPERATORS, are the
  program's: every file that includes it asks for them. The `#define snprintf _snprintf` under _MSC_VER goes, so
  snprintf is C's on every platform. MSVC's _snprintf leaves a text it cuts short unterminated, and one call cuts
  short: AddFontFromFileTTF's 32-character font name, which "NotoSansArabic-SemiBold.ttf, 13px" overfills.
  imgui.cpp's va_copy for Visual Studio before 2013 (`dest = src`) goes: kpp writes C99's va_copy as LLVM's, and
  x86-64 Linux's va_list, an array, cannot be assigned. imgui_internal.h's own placement new goes too:
  ImNewPlacementDummy, with the global operator new and delete that take one, declared so as not to include
  <new>. IM_PLACEMENT_NEW and IM_NEW write kpp's `new (ptr) T`, which gives the place it is given, as that
  operator new did. Declared, they were global allocation functions of the program's, and with one, every
  new-expression of the game without a class's own calls ::operator new (design.md, "Allocation functions").
  There the new of a type aligned to more than 16 bytes is an error, not built yet, and the game has one: Map's
  `new TransportLineManager` (alignas(64)). Six of imgui's new-expressions change.

Nine changes to the converter came with it, eight with a cppinput case (the 82 cases pass, and the eight new ones
fail with the kpp before them):
- MSVC's sized integer types are kpp's integers: `unsigned __int64` is u64, where imgui.h's ImU64 was
  `u32 __int64`;
- a default argument carried from a header's declaration to its definition is written as code is, so NULL is
  nullptr (imgui.h and imgui_internal.h default 100 parameters to NULL);
- a data member under sizeof, which the parser reads as a type, is named through this:
  `sizeof(_Channels[0])` in ImDrawList::ClearFreeMemory. kpp's own `sizeof(v[0])` of a class with an operator[]
  stopped in its code generator (the spec `language/sizeof_of_a_subscript_of_a_class_object`, pending until
  kpp gave it the size of what the operator returns, 2026-11-30);
- a macro constant defined in a namespace that the code after the namespace names goes before the namespace:
  imgui.cpp's 15 STB_TEXTEDIT_K_ keys, which InputTextEx switches on;
- in-place-includes.txt, above;
- a scoped library's interface header among a C++ conversion's inputs is left to the library: its names are
  the library's, and it is parsed only for its macros (imgui's stb_rect_pack.h);
- a file that has a scoped library's interface header written in place has its own copy of the library, whose
  names are the file's. Converted beside fontstash, whose stb_truetype.h it is, imgui_draw.cpp had 283 names
  qualified as fontstash's (`fontstash::stbtt_uint8`);
- a static function declared in an `extern "C" {` block and defined after it, as stb_truetype's are, is
  private, and its prototype goes, also where a macro writes the `static` (STBTT_DEF under STBTT_STATIC). Built
  beside fontstash, 44 of them were C functions of fontstash's names, declared with two types; and where the
  `static` was the keyword, the block was closed twice;
- imgui's macros are known: IMGUI_API (on 434 lines of imgui.h) and its printf-format checks, IM_FMTARGS and
  IM_FMTLIST, are nothing, and imgui_internal.h's IMGUI_VERSION is imgui.h's, which every includer includes
  before it.

With them, the 16 libraries of c-libraries and open-vcdiff convert byte for byte as before. A header written in
place from below the base (fontstash's stb_truetype.h) does not get the source edits of that file; none is needed.

It was converted with its harness for Windows, Linux and FreeBSD in debug, release and final, and merged. The 9
files, the library's 7 and the harness's 2, have 18 groups whose Windows and POSIX texts differ, none between the
configurations, and no problem in the merge's report. The nullptr pass writes 16 nullptr, all in stb_truetype,
and the this pass makes 35 fixes; the explicit-by-default and unused passes find nothing. The library and the
harness check with 0 errors for Linux and windows-gnu in debug, release and final.

Its harness (`harness/imgui.cpp`) is C++, and drives imgui headless as the game does, through its whole interface:
- font atlases: the default font and the 35 fonts of data\core\fonts (harness/imgui.inputs), at several sizes,
  oversamplings and glyph ranges, merged, with custom rectangles. It prints the textures' hashes, each font's
  metrics and glyphs, and text measured and wrapped;
- a script of inputs on its own window, each widget's rectangle recorded, then clicked, double-clicked, dragged,
  typed into and scrolled: buttons, checkboxes, text inputs (stb_textedit's editing, selection and undo, the
  clipboard, callbacks), sliders, drags and power sliders across 0, color editors, pickers and a hex color,
  combos, lists, trees, a window's menu bar and the main menu bar, popups, modals, tooltips, child windows,
  columns, the list clipper, drag and drop, logging, filters with an exclusion, plots, fonts and styles, and a
  canvas drawn with every primitive of the draw list;
- imgui's demo window with every header and tree node of two levels open, the style editor and the metrics
  window, with a seeded monkey in them;
- the settings, written to an .ini file and read by another context.

Each of its 992 frames prints a hash of its draw data, its counts and imgui's outputs. On Linux (clang 19), the
C++ build (-O2) and the converted one print the same 4,227 lines, and nothing on stderr, in debug and in
release. So does harness.cmd's own path, a Linux conversion in one configuration with the nullptr pass, compiled
with --this-pointer, and so does the converted imgui built beside the converted fontstash. Its Windows
conversion builds and links for windows-gnu in debug and in release; without imm32, ImmGetContext is unresolved.

The C++ build (-O0) runs 89.1% of imgui.cpp's lines (7,367 of 8,270), 93.6% of imgui_draw.cpp's (1,929 of
2,061), 74.1% of imgui_demo.cpp's (1,848 of 2,495), 69.2% of stb_textedit.h's (425 of 614) and 38.6% of
stb_truetype.h's (1,059 of 2,745). AddressSanitizer and UndefinedBehaviorSanitizer find nothing, and the build
prints the same. LeakSanitizer finds 12 allocations of 1,456 bytes: columns' data, which imgui 1.53 never frees
(BeginColumns' reserve).

59 bugs were planted in the converted imgui, one at a time. 45 change its output at once, and 7 more once the
harness had steps for them: a double click 4 px apart, an excluding filter, a comma between words, a power
slider's negative side, a narrow plot, undo of typed text and a hex color. 2 were too narrow to show (the list
clipper's first step for one count of items, the glyph range builder's) and gave way to 2 that show. 5 change
nothing:
- stb_textedit's word left with `idx > 0` for `idx >= 0`: index 0 is a boundary either way;
- a menu bar menu's popup y, which its placement below the bar overwrites (its x shows);
- the tooltip window's name formatted with %01d, a name for each count either way;
- ImLinearSweep, which 1.53 never calls;
- one written to change nothing.

The swap is on wube/kpp-factorio's branch, and build.kpp converts imgui with the game. libraries/imgui holds the
7 files in place of the C++ sources and headers, stb_textedit.h and imgui's stb_rect_pack.h among them, and is
one of the game's roots, as open-vcdiff is. Its cLibrary and its link go. src/Debug/ImGui.kpp and kpp-native's
imgui_c.cpp go too, since DebugTools and ImguiSDL call imgui's own code. ImguiSDL's `sizeof(ImDrawIdx)`, a macro
of imconfig.h's, is `sizeof(u32)`, as the converter writes the macro. The game's factorio and factorio-test
check with 0 errors in Linux debug, release and final and in Windows (windows-gnu) debug and release.
scripts/ci/kpp-ci.sh builds factorio-test in debug and runs its 9,586 tests, which pass but for the two that open
IPv6 sockets, which the container has none of. No test draws imgui: the harness is what checks it.

Still to run on Windows:
- harness.cmd imgui, in a checkout from before the swap: its C++ build links the imgui.lib that build.kpp
  built;
- convert.cmd with imgui converted with the game, beside fontstash, which the last two converter changes make
  safe. It is given as harness.cmd's cxx path gives it: imgui's directory, with stb_rect_pack converted on its
  own first. programs\factorio then loses overrides\added\src\Debug\ImGui.kpp, native\generate_imgui.py and
  imgui_c.cpp, native\build.cmd's and link-settings.cmd's imgui, and the imgui smoke test's C interface;
- the unit tests and the 45 menu maps in debug and release with the swap, and the game's Debug Tools window.

**re2 converts, checked on Linux** (2026-11-30; its Windows gates are still to run). It is re2, Google's
regular-expression library in C++, as the game's libraries\re2 has it (with its own StringPiece and util\, from before
re2 took Abseil's). The game matches with it in RegexUtil and 15 more files: technology names and their levels,
addresses, usernames, game and mod versions, mod dependencies, package names, mouse buttons, exchange strings, the
URLs it logs without their tokens, the debug adapter's headers, checksum lines, and the path macros of its
configuration and its updates (MacroReplacer, through RegexUtil::replace). build.kpp compiled it as a C++ library, and
the game called it through C functions of kpp-native's (re2_c.cpp's kppRe2*), on which the hand-written part of
overrides/src/Util/RegexUtil.kpp declared the game's RE2 and re2::StringPiece. It is the third C++ library converted
as the game's code is, after open-vcdiff and imgui; its directory is `cxx-libraries\re2`, whose sources.txt names the
17 .cc files the game links (re2's bitstate, compile, dfa, nfa, onepass, parse, perl_groups, prog, re2, regexp,
simplify, stringpiece, tostring, unicode_casefold and unicode_groups, util's rune and strutil). They are given beside
the library's directory, whose headers the conversion reads (its --ext has no .cc), so RE2::Set, FilteredRE2 and its
prefilters and mimics_pcre.cc, which neither executable links (build.kpp leaves them out on Windows), are not
converted. Neither are the 8 headers that none of the 17 includes (set.h, filtered_re2.h, prefilter.h and
prefilter_tree.h, and util's benchmark.h, flags.h, malloc_counter.h and pcre.h).

The conversion takes the game's overrides, among them 18 source edits of 11 of re2's files:
- LOG(DFATAL), re2's check of its own state, which no pattern reaches, is LOG(ERROR) in every configuration, as in
  the library the game linked (build.kpp's fromSource defines NDEBUG): logged, and the search goes on. With
  LOG_FATAL's text in debug, each of its uses would differ between the configurations, which the merge cannot write
  as one;
- FALLTHROUGH_INTENDED, a compiler's own spelling of C++17's fallthrough attribute (an empty statement for MSVC), is
  C++17's for every compiler, so its uses are kpp's `fallthrough;` on every platform, as they were on Linux;
- snprintf and vsnprintf are C's on Windows too, where they were MSVC's _snprintf and _vsnprintf. re2 calls them
  only where nothing is cut short, or tries again until nothing is (StringAppendV), so the text is the same;
- re2's Mutex, a reader-writer lock (SRWLOCK on Windows, pthread_rwlock_t elsewhere), is std::shared_mutex, kpp's
  std::SharedMutex, on every platform. Each platform's own headers, which chose between them, are no conversion's;
- PODArray's memory is `new T[len]`, a std::unique_ptr<T[]> with the count a member of its own, where std::allocator
  gave it through a std::unique_ptr whose deleter held the count: kpp has no std::allocator, and its UniquePtr no
  deleter with state (docs/stdlib/uniqueptr.md). prog.h's check that Inst is trivial is the two traits that make a
  type trivial (kpp has no std::is_trivial);
- a DFA state's block, the state with room for its arrows and instructions, is `new char[mem]` and freed with
  delete[], as std::allocator<char> gave it. dfa.cc's special states, the macros DeadState and FullMatchState, are
  constants of namespace re2, where the state's type is DFA::State;
- the parser's *, + and ? share one case: C++'s case labels inside the first one's block, reached by goto, are a case
  of three values in kpp, which has no case label nested in a statement;
- StringPiece converts to std::string, kpp's one string class, without character traits;
- a hook (the callback re2 calls as it builds a DFA, a state, a program) is its atomic pointer on every platform. On
  MSVC it was a union with a plain pointer before it, which its braces initialized: protobuf's hack for an MSVC whose
  std::atomic<T*> was not constant-initialized, which asserts ATOMIC_POINTER_LOCK_FREE, a C++ macro kpp has not;
- a pointer in a message is its address as C's %p writes it, as libstdc++'s and MSVC's ostream write one that is not
  null: kpp's OutStream prints no pointer. It is tostring.cc's "Bad final char", of a state no pattern reaches.

And overrides\re2\util\logging.kpp, the hand-written part of util/logging.h: LogMessage gathers its message in an
OutStream that keeps what is written to it, where it had a std::ostringstream, which the kpp library has not, so
that each part prints as std::ostream prints it (an enumeration as its number, where a String writes its name), and
writes it to stderr as before. own-macros.txt lists logging.h's LOG, LOG_INFO, LOG_WARNING and LOG_ERROR (below).

Fourteen changes came with it. Nine to the converter, each with a cppinput case (the 92 cases pass):
- a file given after a directory that holds it is written at its path below --convert-base. harness.cmd gives a C++
  library's directory, then the files its sources.txt names, and re2's are in re2\ and util\: util/util.h had been
  written as libraries/re2/re2/util/util.kpp;
- a library header's macros that have the names of the game's macros, which the conversion writes as the game's
  (Logging::log), are the header's own where overrides/own-macros.txt says so: re2's LOG(severity), `LOG_ ##
  severity.stream()`, and its LOG_INFO, LOG_WARNING and LOG_ERROR, 81 uses in the 17 files;
- an object-like macro that is another name for one written out at its uses because it calls a function is written
  out too, with the use's line: `#define LOG_QFATAL LOG_FATAL`, LOG_FATAL being `LogMessageFatal(__FILE__,
  __LINE__)`, had become a constant, one LogMessageFatal made as the program starts;
- a macro that is C++'s fallthrough attribute as a compiler spells it is kpp's `fallthrough;` (FALLTHROUGH_INTENDED,
  9 uses);
- std::once_flag and std::call_once are kpp's std::OnceFlag and std::callOnce: RE2's reverse program and named
  groups and Prog's DFAs, made once and on demand;
- an #if that calls a function-like macro has the macro's body with the call's arguments, as C's preprocessor expands
  it. The converter took every such call for 1, a silent wrong answer: sparse_array.h's and sparse_set.h's `#define
  __has_feature(x) 0`, then `#if __has_feature(memory_sanitizer)`, kept their MemorySanitizer branches. opus's and
  opusfile's GNUC_PREREQ tests then took MSVC's branches on Windows, where clang-cl compiles the C libraries and
  defines no __GNUC__: their source edits keep GCC's there (`|| defined(__clang__)`), and they convert as before;
- an object-like macro whose body names a qualified name is a constant (dfa.cc's DeadState, `reinterpret_cast<
  DFA::State*>(1)`, and FullMatchState: 24 uses, and 7 more through SpecialStateMax);
- a function that overrides a virtual function of a class template's instance gets `override` where the template
  writes the parameters with its own parameters (re2's walkers, `class Compiler : public Regexp::Walker<Frag>` and 7
  more);
- `*t += x` of a `std::string* t` is `*t << x`, as `+=` on a named std::string is (tostring.cc's AppendCCChar).

Five to kpp, each with a spec that was pending until it (2,653 pass and 3 are pending):
- a struct with a flexible array member is default-constructed and destroyed as its other members say (DFA::State's
  `std::atomic<State*> next_[]`, and the local State that CachedState looks a state up with);
- a using-declaration of a class qualifies a name as the class does: re2.h's `using re2::RE2;`, then `RE2::Latin1`
  in the game and the harness;
- a member class of a class template defined outside it is each instance's member class
  (SparseArray<Value>::IndexValue);
- placement new of an array builds its elements in the place it is given, with no cookie: a DFA state's arrows
  (`new (s->next_) std::atomic<State*>[nnext]`) and its instructions (`new (s->next_ + nnext) int[ninst]`);
- a static member function named through an object is the function, as C++ has it ([expr.ref]): prog.cc's
  `std::sort(sorted.begin(), sorted.end(), sorted.less)`.

It was converted with its harness for Windows, Linux and FreeBSD in debug, release and final, and merged. Its 31
files (the library's 27 and the harness's, with their 3 C import files) have 7 groups whose Windows and POSIX texts
differ, none between the configurations, and no problem in the merge's report: LogMessageFatal's noreturn attribute,
bitmap256.h's and re2.cc's bit scans (_BitScanForward64 and _BitScanReverse, __builtin_ctzll and __builtin_clz),
StringPiece's constructor from a std::string_view, which MSVC's __cplusplus of 199711L leaves out, and RE2::Arg for a
type with a ParseFrom, which re2.h leaves out for MSVC (3 groups). The nullptr pass writes 192 nullptr (the Unicode
tables' groups in perl_groups and unicode_groups, and rune.cc's 2), the this pass makes 107 fixes, and the unused
pass keeps 5 parameters that re2's functions do not read; the explicit-by-default pass finds nothing. The library and
the harness check with 0 errors for Linux and windows-gnu in debug, release and final.

Its harness (`harness/re2.cpp`) is C++, and runs re2 through what the game calls and through the rest of the
library the game links:
- the game's patterns, as its code writes them, on texts it gives them;
- 161 patterns of each construct of RE2's syntax, valid ones and each kind of error, with 10 option sets (Latin-1,
  longest match, POSIX syntax with and without Perl's classes, case, never_nl, dot_nl, never_capture, literal): its
  error and the text it names, its groups, its programs' sizes and fanout, the expression it parsed, the range of what
  matches, and its matches in 36 texts unanchored, anchored at the start and at both ends, and in parts of them;
- each engine on its own (the DFA, the one-pass, the bit-state and the NFA ones) on each pattern's program, for each
  kind of match, the programs' and their reverse programs' instructions, the simplified expressions, the required
  prefixes and whole DFAs;
- Replace, GlobalReplace, Extract, QuoteMeta, Rewrite, CheckRewriteString, MaxSubmatch, Consume and FindAndConsume;
- RE2::Arg's parsers for each type they take, in base 10, 16, 8 and C's, at and past each type's limits;
- programs too large for the memory they are given, DFAs that run out of it (the states each builds, to the one)
  and RE2 matching with the other engines after them;
- random patterns on random texts, in UTF-8 and Latin-1, and threads matching with one RE2 at once;
- StringPiece's own functions, and UTF-8 as the parser reads it (util/utf.h): runes of 1 to 4 bytes, surrogates,
  runes past the last and bytes that are no UTF-8;
- LogMessage, the library's log line, on stderr.

On Linux (clang 19), the C++ build (-O2) and the converted one print the same 41,575 lines, and the same 7 lines on
stderr, in debug and in release. So does harness.cmd's own path, a Linux conversion in one configuration with the
nullptr and unused passes, compiled with --this-pointer: harness.cmd now runs convert.cmd's unused pass on a C++
library's conversion, whose 5 unused parameters kpp refuses. Its Windows conversion builds and links for windows-gnu
in debug and in release.

The C++ build (-O0) runs 85.3% of the 17 files' lines and their headers' (7,183 of 8,419): 94.5% of prog.cc's,
89.2% of parse.cc's, 88.2% of compile.cc's, 86.9% of re2.cc's, 78.7% of dfa.cc's, 77.9% of nfa.cc's, 76.3% of
regexp.cc's and 32.6% of strutil.cc's (CEscape, which none of the 17 calls, and StringAppendV's second try, for a
text past 1,024 bytes). AddressSanitizer and UndefinedBehaviorSanitizer find nothing, and the build prints the same.

64 bugs were planted in the converted re2, one at a time. 57 change its output at once: 49 its text, 4 by never
ending (the case folding's two, its table's and the bitmap's next bit) and 4 by stopping it (a capture's slot, the
one-pass engine's captures, the bit-state engine's visited bits and the sparse set's membership). 4 more once the
harness had cases for them: POSIX's stacked repetitions past re2's limit (`a{2}` ten times), a range of one character
(`[a-a]`), a star of a concatenation that only one part makes empty (`(ab*)*`) and the DFA's memory for a state,
which the states it builds under each limit show. 3 change nothing:
- the NFA's leftmost-longest match taking a thread's groups at the same end as the best's: in re2's flattened
  programs, one thread at most reaches the match instruction in a step;
- SimplifyCharClass's test of a full class changed to one of more than 0x10000 runes: only an empty or a full class
  gets there, the others being simple;
- the Latin-1 range's clamp tested at 0xFE, where it sets 0xFF: written to change nothing by mistake, and replaced by
  one that clamps to 0xFE, which shows.

The swap is on wube/kpp-factorio's branch, and build.kpp converts re2 with the game. libraries/re2 holds the 29
files (the library's 27 and its 2 C import files) in place of the C++ sources, headers and generators, and is one
of the game's roots, as open-vcdiff and imgui are. Its cLibrary and its link go, and kpp-native's include of it. The
game calls re2's own RE2 and StringPiece, so RegexUtil.kpp's hand-written part and kpp-native's re2_c.cpp go too.
The game's factorio and factorio-test check with 0 errors in Linux debug and release and in Windows (windows-gnu)
debug and release, and factorio in final on both (factorio-test has no final configuration).
scripts/ci/kpp-ci.sh builds factorio-test in debug and runs its 9,586 tests, which pass but for the two that open
IPv6 sockets, which the container has none of. A test that loads the game's data matches each technology's name
with re2 (TechnologyPrototype's level), and TestModDependencyResolution and TestExchangeString parse with it.

Still to run on Windows:
- harness.cmd re2, in a checkout from before the swap: its C++ build links the re2.lib that build.kpp built;
- convert.cmd with re2 converted with the game, given as harness.cmd's cxx path gives it: re2's directory and the
  files its sources.txt names. programs\factorio then loses overrides\src\Util\RegexUtil.kpp's hand-written part,
  native\re2_c.cpp, native\build.cmd's and link-settings.cmd's re2, and the regex smoke test's C interface;
- the unit tests and the 45 menu maps in debug and release with the swap.

**sdl-mixer converts, checked on Linux** (2026-11-30; its Windows and FreeBSD conversions and its Windows gates are
still to run). It is SDL_mixer 3.2.4, which the game plays its sounds with: SampleSDL loads a sound predecoded
(MIX_LoadAudio_IO), SoundInstanceSDL plays it on a track with the game's options, gains and speeds,
QueuedSoundInstanceSDL decodes one with a MIX_AudioDecoder into an audio stream that a track plays, and
StreamInstanceSDL streams music from the game's packages (MIX_SetTrackIOStream, through
SDLIOStreamToPackagePathAdapter). It is C, and an unscoped library, as ogg is: the game calls its C functions by their
names. It calls SDL3's, which stays C, and those of vorbis, opusfile and opus, which are scoped libraries now, so the
conversion writes their names qualified (`vorbis::ov_read_float`, `opusfile::op_read_float`). Its directory is
`c-libraries\sdl-mixer`:
- directory.txt: SDL_Mixer, its directory below libraries\;
- defines.txt: the decoders the game's build chooses, DECODER_OGGVORBIS_VORBISFILE, DECODER_OPUS and DECODER_WAV.
  undefined.txt has the other decoders, their loading and SDL3's options (184 names);
- inputs.txt and c-headers.txt: SDL3's 73 headers, ogg's, and those of vorbis, opusfile and opus, parsed and not
  written;
- uses.txt: vorbis, opus and opusfile, the scoped libraries it uses, opus before opusfile, which uses it;
- exclude.txt: SDL_mixer_loader.h, which loads a decoder's library at run time;
- source-edits.txt. decoder_vorbis.c's and decoder_opus.c's tables of the functions they would load go, as the game
  links the libraries: loading them succeeds, and a call through a table is a call of the function. SDL_assert.h's
  debug level is 2 everywhere, and SDL_assert is kpp's assert, on in debug only, as a converted library's C assert
  is: the header chose the level by _DEBUG, DEBUG and, under GCC and clang, __OPTIMIZE__, which kpp's configurations
  do not define. SDL_assert_release stays on, and SDL_assert_paranoid off;
- system-macros-linux.txt, written by system-macros.py from the Linux release build's flags. Windows' and FreeBSD's
  are to be written on PRACOVNA, so it is converted for Linux alone so far;
- for harness.cmd: links.txt (SDL3's sdl.lib, and the C vorbis, opusfile and opus, which the kpp build replaces with
  the converted ones), c-sources.txt (ogg's two C files, as for vorbis) and system-libraries.txt (the game's Windows
  system libraries, of which sdl.lib needs a part).

It needed the converter's changes in "What SDL_mixer's files needed first", "What SDL_mixer's files needed next" and
"What sdl-mixer's harness needed" above. Its Linux conversion is 10 files (its 8 .c files, SDL_mixer_internal.h and
its C imports), with no problem; the nullptr pass finds nothing, and the unused pass keeps 13 parameters (the
decoders' init_track's props and io, the callbacks' total_amount).

Its harness (`harness/sdl-mixer.c`) is C. It makes files of each format SDL_mixer reads (WAV in each encoding, Ogg
Vorbis with vorbisenc and Ogg Opus with opus, of 1 to 8 channels, chained, looped, and tagged in each way SDL_mixer
reads tags) and runs them through what the game calls and the rest of the library: loading, predecoding, playing on
mixers of 1 to 8 channels with each option of MIX_PlayTrack, gains, frequency ratios, channel maps, 3D positions,
tags, groups, callbacks, fades, loops and seeks, MIX_AudioDecoder, raw PCM and sine waves, with a hash of what each
step outputs. Then it plays every .ogg file that its list names as the game plays it (harness/sdl-mixer.inputs:
data\*.ogg). harness.cmd builds it on a new path, for an unscoped C library that uses scoped ones (uses.txt): each
used library converted on its own first, the driver and the library converted together with them, the passes, and a
C build that links the C libraries the kpp build replaces. Its checkout must be from before the vorbis, opus and
opusfile swaps, after which build.kpp builds no .lib of theirs.

On Linux (clang 19, the game's sources of 895f5a5b), the C build at -O0 and at -O2 and the converted one in debug
and in release print the same 2,947 lines, with nothing on stderr, both through harness.cmd's path and through the
game's conversion (merged, with its passes). With the game's 4,543 .ogg files they print the same 15,686 lines. They do so also with freed memory
scribbled over (MALLOC_PERTURB_), and valgrind finds no error in the C -O0 build. The C build runs 85.5% of the lines
of SDL_mixer's 8 files (4,464 of 5,219) and 265 of their 273 functions: 85.4% of SDL_mixer.c's lines, 82.5% of the
tag reader's, 86.8% of the WAV decoder's, 82.3% of the Vorbis decoder's and 82.4% of the Opus decoder's.

The harness keeps away from what SDL_mixer and SDL3 do that no conversion could print the same, since C reads memory
it never wrote or asserts there (the driver's header names each):
- the sine decoder hands on 256 samples when fewer are left;
- the A-law and mu-law reader writes past its stack buffer when it reads more than a byte at once;
- the tag readers copy text that has no end inside its field;
- the Vorbis reader, at a loop's end in a chained file, hands on samples that its seek back into another link freed;
- a stereo track on a mono mixer writes a sample past the mix buffer;
- SDL3's audio queue (SDL_ReadFromAudioQueue) converts what it read with the channel map of the track it read from,
  which reading past that track's end freed when the queue already kept 8 spare tracks. Valgrind counted 235,066
  such reads in 8 places, and the C build crashed under MALLOC_PERTURB_. A Vorbis link that changes the format to 3,
  5, 6, 7 or 8 channels gets a map, so each such link of the harness is one block of VORBIS_decode, 64 frames, which
  no read goes past;
- two SDL_asserts: OPUS_decode counts the frames of a loop back with the channels of the link before, and a track's
  output stream takes no more than 8 channels.

Two more show in what it prints, the same in both builds. MIX_SetTrack3DPosition compares the new y with the old z
(`tposition3d[2] != position->y`), so a move along y alone, to where the old z was, is not applied. And
MIX_CreateAudioDecoder_IO hands its decoder the whole stream, where a track's decoder gets the part between the
file's tags.

58 bugs were planted in the converted SDL_mixer, one at a time: 19 in SDL_mixer.c, 10 in the tag reader, 10 in the
Vorbis decoder, 7 in the WAV decoder, 5 in the spatialization, 5 in the Opus decoder, and one each in the raw and
sine decoders. 57 change its output, two of them only once the harness had cases for them: the MusicMatch tag's
check of its image's size (the bytes between the tags, read as raw audio, show each tag's length) and a loop time in
minutes and seconds (`result * 60`). The 58th cannot change any output. It shuffles the cross product's second
operand otherwise, which, with the listener's fixed orientation (at 0,0,-1, up 0,1,0), changes the right vector only
along up, and every position's projection has none of that.

Still to run on PRACOVNA:
- system-macros.py for sdl-mixer on Windows and FreeBSD, then its Windows and FreeBSD conversions and the platforms'
  merge;
- harness.cmd sdl-mixer, in a checkout from before the codec swaps;
- the swap (libraries/SDL_Mixer converted, an unscoped library of the game's build, its cLibrary and its link
  gone), convert.cmd, and the unit tests and the 45 menu maps in debug and release.

**curl converts, checked on Linux** (2026-12-01; its Windows and FreeBSD conversions and its Windows gates are still
to run). It is curl 7.71.1, the game's HTTP client: Http's CurlHandle, CurlManager and HttpSharedState make the mod
portal's requests, the server list's, the uploads and the downloads, over the easy interface and over a multi handle.
It is C, and an unscoped library: the game calls its C functions by their names. It uses zlib, a scoped library, whose
names the conversion writes qualified (`zlib::inflate`). Its TLS is Schannel on Windows (config-win32.h) and OpenSSL
off Windows (curl_config.h), whose headers stay C imports: the conversion writes out the function-like macros of
OpenSSL and glibc that curl calls, and kpp's C import compiles the inline functions they call (kovarex's choice on
2026-11-30, over a C wrapper). Its directory is `c-libraries\curl`:
- sources.txt: lib and include, not the command-line tool;
- defines.txt: build.kpp's curl.define, its static library's own build (CURL_STATICLIB, BUILDING_LIBCURL,
  BUILDING_WARNLESS_C), and Linux's and FreeBSD's HAVE_CONFIG_H. undefined.txt has 217 names: 191 that nothing
  defines, and 26 that only the libraries' own fallbacks define (20 curl's, 6 of zlib's zconf.h);
- includes.txt, and includer-headers.txt: the 61 headers that rely on curl_setup.h's macros without including it,
  as every file of curl includes it first;
- inputs.txt and c-headers.txt: zlib's interface, parsed and not written; uses.txt: zlib;
- exclude.txt: the configurations of other systems, which curl_setup.h includes for them alone;
- source-edits.txt: curl_config.h's strerror_r is GNU's on Linux, where kpp's C import reads glibc with
  _GNU_SOURCE, as the game's C++ does, and curl's C build, without it, POSIX's. import-differences-linux.txt names
  the functions the import declares otherwise than the C build, and what the converted code does about each:
  strerror_r, and glibc 2.38's C23 sscanf, strtol and strtoul, which read a 0b prefix;
- added\libraries\curl\curl_import_defines.kpp: CURL_STRICTER for the program's import of curl.h, so that its
  handle types are curl's structs (`typedef struct Curl_easy CURL;`), as the library's own build has them, and not
  void, which declared each of curl's functions a second time with other types;
- system-macros-linux.txt, written by system-macros.py from the Linux release build's flags, here from the cloud's
  glibc 2.39 and OpenSSL 3; the committed one is to come from the game's Debian 11 sysroot (glibc 2.31, OpenSSL
  1.1.1w), and Windows' and FreeBSD's are to be written on PRACOVNA, so it is converted for Linux alone so far;
- for harness.cmd: links.txt (the C zlib, which the kpp build replaces with the converted one) and
  system-libraries.txt (Winsock, wldap32 for curl's LDAP, and the crypt32 and advapi32 of Schannel).

It needed the converter's changes of 15aef9b87 to 9c1febe47: C's parse (a function whose return type its declaration
defines, `0 tDAYZONE` of a macro whose body is a signed integer, a declarator's `*` in a macro), GCC's packed layouts
and their alignment, the imports of OpenSSL's headers and of POSIX's socket headers, C's scopes of an enumerator in a
struct and of a tag a variable names too, statics a header names, a stringized argument in a macro's expansion,
empty `if` statements, and "A header converted once, where an includer gives it other macros first", "A system
header's function-like macros" and "The declarations of the system functions a C library calls" above. Its Linux
conversion is 177 files with no error; the nullptr pass writes 5 literal 0s nullptr, and the unused pass keeps 2
locals with [[maybe_unused]]: dotdot.c's clen, which it assigns and never reads, and openssl.c's imported_native_ca,
which only code for other configurations reads.

Its harness (`harness/curl.c`) is C. It serves itself on 127.0.0.1, from threads of its own: an HTTP server, a proxy
that asks for a password and tunnels CONNECT, and, where curl's TLS is OpenSSL's, two HTTPS servers with certificates
of the harness's own CA, one asking for a client certificate. It runs curl's API that needs no server (escaping,
curl's printf in each conversion, flag, width and precision, curl_getdate, the URL API, every error's text, and the
cookie engine fed, dumped, written to a jar and read back), then requests as the game makes them, over the easy
interface and over a multi handle as CurlManager drives it: bodies by length, chunked and compressed, redirects,
POST, PUT and chunked uploads, MIME and formadd posts, basic and digest passwords, cookies across hosts, ranges,
custom methods and headers, the proxy, a share handle, the resolver thread, file:// URLs, curl_easy_send and
curl_easy_recv, curl's log, and the failures a server can give; then HTTPS: certificates checked by name, wildcard and
address, failing and not checked, CURLOPT_CERTINFO, TLS 1.2 and 1.3, cipher lists, session resumption, a pinned key,
client certificates from files and from memory, and the proxy's tunnel; and, at the end, curl_global_init_mem's
memory functions. Each transfer prints its result, the error buffer, the response's headers and body and what
curl_easy_getinfo says of it; the server answers what it received.

On Linux (clang 19, the game's flags for curl, its curl as wube/kpp-factorio has it since 4f283a930e), the C build at
-O0 and at -O2 and the converted one in debug and in release print the same 5,068 lines, with nothing on stderr,
through harness.cmd's path for an unscoped library that uses scoped ones (emulated on Linux), and so do 32 runs of
the four, four at once. Valgrind finds no error in the C -O0 build nor in the kpp debug one, and nothing lost. The C
build runs 41.6% of the lines of curl's 93 .c files (15,654 of 37,602) and 637 of their 1,185 functions. The 28 files
it never enters, 11,927 lines, are the protocols the game does not use (FTP, SMTP, IMAP, POP3, SMB, TFTP, telnet,
DICT, gopher, RTSP), DoH, SOCKS, netrc, the authentications the harness's servers do not offer (NTLM, SASL's) and
their helpers; of the other 65 it runs 61.0% (15,654 of 25,675): 66.7% of http.c, 69.0% of transfer.c, 60.9% of
url.c, 56.7% of multi.c, 76.2% of cookie.c and 49.4% of openssl.c.

Checking curl found two silent miscompiles, which its harness showed, and a slip of the converter's layout:
- bf7daabc2: a printf or fprintf that is a macro of the library (curl_printf.h's `#define fprintf curl_mfprintf`)
  was rewritten as kpp's print pieces, which curl's function then took as its arguments, the first piece its format:
  each cookie of the jar was written as a format, without its line end;
- 91e7521ef: the standard library's struct tm was the UCRT's 36 bytes on every target, and off Windows the C library
  wrote 20 bytes past it (curl's Curl_gmtime, which gmtime_r fills: a time condition's header and a file:// URL's
  Last-Modified);
- a957f14c9: the conversion's marks counted in the alignment of continuation lines, which moved curl's progress meter
  lines 65 columns right (zlib's, zstd's, re2's and open-vcdiff's too).

The harness keeps away from what curl 7.71.1 does that no two builds could print the same:
- a full connection cache closes the connection used longest ago, by milliseconds, and of two used in the same one
  the first by its hash of their hosts and ports, which the system's ports choose: the logged transfers have a
  handle of their own, whose cache holds their 5 connections. An address curl logs (`Found bundle for host
  127.0.0.1: %p`) is written ADDRESS;
- a chunked upload with trailers leaves its trailers state to the handle's next chunked upload, whose first chunk
  size is written before its buffer: it has a handle of its own;
- the Proxy-Authorization header curl makes for a CONNECT is freed once a tunnel is made, not where the proxy refuses
  it, and the handle's next request may send it, to whichever server: the refused tunnel has a handle of its own.
And it prints two more as they are, the same in both builds: CURLINFO_OS_ERRNO and CURLINFO_RETRY_AFTER survive
curl_easy_reset, and the game's Linux curl never uses a connection a second time. Its curl_config.h has neither
HAVE_GETPEERNAME nor HAVE_GETSOCKNAME (Windows' config-win32.h has both), so curl never learns a connection's address
(CURLINFO_PRIMARY_IP is empty) and takes each connection it keeps for one still resolving its name (`Connection #3
is still name resolving, can't reuse`): on Linux each request makes a new connection, a TLS handshake included.

40 bugs were planted in the converted curl, one at a time, each an operator changed on a line the C build runs
(`<` and `<=`, `>` and `>=`, `==` and `!=`, `&&` and `||`, `+ 1` to `+ 2`, `- 1` to `- 2`, `++` to `--`, chosen at
random among 1,230 such lines), and the harness built in debug. 24 changed its output, and 7 more once the harness
had cases for them: a null string printed with a precision of 4, cookies of several domains (curl lists them in its
hash's order), a cookie file still to read at a FLUSH with no jar, a chunked response and a POST that the server asks
a password for in curl's log, a certificate and key from memory used twice (curl finds their session by the bytes),
and curl_global_init_mem after the last cleanup. The other 9 cannot change any output:
- multi.c's close of a connection after a transfer error, which multi_done closes anyway after a premature end (the
  reason is printed only by a debug build of curl);
- Curl_infof's test of a message cut short (`len >= sizeof(print_buffer)`), false either way: curl_mvsnprintf
  returns at most the buffer's size less one;
- cookie.c's `else if(co->expires < 0)` made `<=`, reached only where expires is not 0;
- content_encoding.c's test for zlib's own gzip reading: the other path hands zlib the same bytes, and the state it
  passes on is read only before a deflate stream's first output;
- curl_threads.c's test of a failed malloc and openssl.c's of a negative ex_data index, neither of which happens;
- transfer.c's read loop with `||` for `&&`: one more read, which would block, or more reads in one call, which only
  the pieces given to the write function show, and those depend on timing;
- openssl.c's `len > (size_t)INT_MAX ? INT_MAX : (int)len` made `>=`, the same value;
- strerror.c's removal of a `\r` at index 1 or more made 2 or more: no glibc message has one.

Still to run on PRACOVNA:
- system-macros.py for curl on Linux from the Debian 11 sysroot, and on Windows and FreeBSD, then its Windows and
  FreeBSD conversions and the platforms' merge;
- harness.cmd curl (on Windows, without the HTTPS cases: Schannel);
- the swap (libraries/curl converted, an unscoped library of the game's build, its cLibrary and its link gone),
  convert.cmd, and the unit tests and the 45 menu maps in debug and release.

**SDL3 converts, checked on Linux** (2026-12-02; its Windows and FreeBSD conversions and its Windows gates are still
to run). It is SDL 3.4.18, the game's window and OpenGL context, its keyboard, text, mouse and gamepad input, its
sound output, clipboard and message boxes (SDLWindow, SDLInputUtil, GameControllerUtil, SoundInterfaceSDL,
MessageDialog, imgui's SDL backend), and what sdl-mixer is built on. It is C, an unscoped library: the game calls its
functions by their names. Its Linux build reaches the system's X11, xcb, EGL, OpenGL, D-Bus, ALSA, PulseAudio, udev,
evdev, xkbcommon, DRM and GBM headers, which stay C imports. Its directory is `c-libraries\SDL3`:
- sources.txt: the 296 .c files of the game's Linux build (build.kpp's sdl) and the 314 headers they include;
  directory.txt: SDL3;
- defines.txt: build.kpp's sdl.define (SDL_MAIN_HANDLED, SDL_USE_BUILTIN_OPENGL_DEFINITIONS, SDL_SENSOR_DISABLED, and
  Linux's and FreeBSD's _THREAD_SAFE and USING_GENERATED_CONFIG_H), and one the C build has not:
  SDL_DISABLE_DLOPEN_NOTES, SDL's own switch for the ELF notes that name the libraries it loads, for distributions'
  packaging tools, which nothing of the game reads. undefined.txt has 407 names;
- includes.txt and inputs.txt: kpp-native's sdl-linux configuration first (Factorio's build_config_linux without
  Wayland, PipeWire and XInput2's gestures), as build.kpp's Linux include directories have it; includes.txt's lines
  have no platforms, so the conversion is Linux's;
- c-headers.txt: SDL's 86 public headers and the 15 Khronos Vulkan headers it carries, imported, not written
  (`include\SDL3\SDL_dialog.h` by its path, beside the dialog drivers' src/dialog/SDL_dialog.h, which is converted);
- includer-headers.txt: `* SDL_internal.h`, which every file of SDL3's includes first (its configuration, its
  dynamic API's renames, stdlib.h and float.h, then SDL.h), SDL_opengl.h for SDL_opengl_glext.h, and
  SDL_vulkan_internal.h for vulkan.h and vulkan_core.h;
- in-place-includes.txt: the 15 headers that a file includes with macros of its own each time, written in place at
  each #include: yuv2rgb's two template headers, SDL_rect_impl.h (SDL_Rect's functions, then SDL_FRect's), the lists
  of the functions SDL loads of the X11 and KMSDRM drivers, the Vulkan GPU driver, the OpenGL renderers and Steam's
  storage, SDL_stb.c's stb_image.h and miniz.h, and hidapi's Linux backend;
- private-names.txt: the Steam controller's HID keyboard keys (KEY_A ...), which Linux's input-event-codes.h has as
  macros, named after their file;
- source-edits.txt: SDL_assert is kpp's assert, at SDL's debug level in every build, as a converted library's C
  assert is; SDL_progressbar.c includes SDL_internal.h first, as every other file does; the dynamic API is off
  (below); the X11 and KMSDRM drivers read SDL's own copy of Khronos's EGL headers, as SDL_egl.c does;
  SDL_vulkan_internal.h defines Vulkan's beta extensions, as SDL_gpu_vulkan.c includes vulkan.h; SDL_qsort.c's
  assert is a function-like macro, as each of its uses is a call;
- added\libraries\SDL3\SDL3_import_defines.kpp and SDL3_import_defines_x11.kpp: the program's import of SDL's headers
  reads them as SDL's own build does (SDL_MAIN_HANDLED, SDL's own OpenGL and EGL definitions, no dlopen notes, Vulkan
  without prototypes, with its beta extensions and, on Linux and FreeBSD, its Xlib and XCB platforms), and with
  SDL_INTERNAL, so that SDL_Surface and SDL_Texture are the converted SDL_surface_c.h's and SDL_sysrender.h's, which
  begin with the public fields;
- system-macros-linux.txt, here from the cloud's headers (glibc 2.39), written by a copy of system-macros.py that
  writes it despite 17 differences between those headers and kpp's C import of them that the game's Debian 11
  sysroot has not (X11's extension and GL headers, which the import does not read alone, and glibc 2.39's __isoc23_
  functions); the committed one is to come from that sysroot, and Windows' and FreeBSD's from PRACOVNA;
- for harness.cmd: clib.txt (build.kpp's sdl) and system-libraries.txt (the game's Windows libraries, as sdl-mixer's).

SDL3 builds with its dynamic API on, by SDL's default (SDL_dynapi.h): each of its public functions calls through a
table that the SDL3_DYNAMIC_API environment variable can fill from another SDL library. The conversion turns it off,
as SDL_dynapi.h says a build may, so SDL's calls go direct and that variable swaps in nothing; keeping it on needs the
converter to learn a file's own view of the headers it includes first (SDL_dynapi.c sees SDL as a program does, not
as SDL's own files do). It is an open question in design.md.

It needed the converter's changes of f810dc0da and 1adf9a583 to 19898929b: the entries from "What SDL3's files
needed first" to "A C header's code given its includers' object macros where C reads them" above, and, before them,
a `//` or `/*` inside a directive's string literal, names in capitals side by side as pieces of one string, macros
of nothing through other macros, a macro of statements used without a `;`, macros of attributes that lay nothing
out, a macro's use at file scope that defines functions, a type as a macro's argument, C's compound literals and
array designators, the else after a macro that is an if statement, roots named by as many of their directories'
names as tell them apart (52 of SDL3's files were written into another directory of the same name), headers written
in place at each #include, a header's provider reached through the headers it includes, and the groups C skips at a
header's second #include. Its Linux conversion is 475 files with no error; the unused pass keeps 1,164 parameters
with [[maybe_unused]], callbacks' and drivers' that SDL does not read, and the nullptr pass writes 2 literal 0s
nullptr, the first members of two Vulkan structs (`= { 0 }`).

Converting it found six silent wrong answers, each fixed with its case:
- 3fce83414 and 9a11cebfb: the converter replaced a macro that names itself in its replacement again in each pass of
  its rescan, to the 16th, where C replaces it once: `#define grow(n) grow((n) + 1)` made grow(1) add sixteen 1s
  more, and inside another macro's expansion too;
- 798668dbe: kpp took `struct Missing*` in a function's body for an empty class, whose size was 1 with no error;
- d9e0601fd: the converter wrote the argument that a macro stringizes or pastes without its system macros expanded
  (SDL_assert_release's message read "viewport != NULL", where C writes NULL's expansion), and a function-defining
  macro's argument as written (`STRING_OF(LIMIT)` returned "LIMIT", where C returns "12");
- 19898929b: the converter converted a header once, with the macros its first includer defines last, not those in
  force at each #include: SDL_rect.c includes SDL_rect_impl.h for SDL_Rect and again for SDL_FRect, and the
  conversion had SDL_FRect's functions alone (a link error there), and a header that one file includes with FACTOR 2
  and another with 3 multiplied by 2 in both.

Its harness (`harness/SDL3.c`) is C, and runs SDL headless, as a test does with no screen, sound card or gamepad: the
dummy video and audio drivers, the software renderer and virtual joysticks, beside SDL's own code that needs none of
them. It runs SDL_snprintf and SDL_sscanf of each conversion, the integer and float parsers and printers, the string,
UTF-8 and wide string functions, iconv, qsort and bsearch, the random numbers, checksums, math functions and
environments; hints with their priorities and callbacks, properties of each type, I/O streams of each kind and their
endian readers and writers; rectangles of ints and of floats; every pixel format's masks and names, colors mapped
both ways, surfaces converted between the formats, filled, blitted in each blend mode with color and alpha mods,
color keys and RLE, scaled, tiled, stretched, flipped, rotated, premultiplied, written to BMP and PNG and read back,
and YUV converted both ways; samples converted between formats, channels and rates, audio streams with gains, ratios
and channel maps, SDL_MixAudio, WAV files of each encoding, and the dummy driver's devices; each event type's
description, the event queue with its filters, watches and registered types, the keyboard's names and keymap, and
virtual joysticks as joysticks and as gamepads (axes, buttons, hats, balls, touchpads, sensors, rumble, LED,
mappings); displays and their modes, windows (sizes, positions, flags, the events they send, popups, modal windows,
the window surface), keyboard, text and mouse input as a video driver sends it, cursors, the clipboard and the
primary selection, and the software renderer into a window and into a surface (points, lines, rectangles, geometry,
textures of each blend and scale mode, nine-grid and tiled, debug text, viewports, clips, scales, logical
presentations, targets), each read back; threads, mutexes, conditions, semaphores, read-write and spin locks,
thread-local storage and atomics, of which it prints only what no interleaving changes; the log; dates and times;
and files and storage below its current directory. Each of its 38 tests prints what it gets back, hashed where it is
large; `DRV_ONLY=testName` runs one.

On Linux (clang 19, the game's flags for SDL), the C build at -O0 and at -O2 and the converted one in debug and in
release print the same 2,376 lines, with nothing on stderr, through harness.cmd's path for an unscoped library
(emulated on Linux, with the unused and nullptr passes), and so do 32 runs of the four, four at once. Valgrind finds
no error in the C -O0 build nor in the kpp debug one, each test run alone, and nothing lost. The C build runs 27.2%
of the lines of the 220 .c files of SDL3's Linux build that hold code (35,046 of 128,683) and 1,990 of their 5,313
functions. The 85 files it never enters, 42,994 lines, need a display, a sound server or a device: the X11 and KMSDRM
video drivers, EGL, the Vulkan GPU driver and the GPU API, the Vulkan, OpenGL, OpenGL ES 2 and GPU renderers, evdev,
the ALSA, PulseAudio and disk audio drivers, haptics, sensors, cameras, processes, Steam's storage and the offscreen
driver; of the other 134 it runs 40.9% (35,046 of 85,689): 65.6% of SDL_surface.c, 78.3% of SDL_pixels.c, 87.7% of
SDL_blit_slow.c, 81.5% of SDL_blit_N.c, 75.5% of SDL_audiocvt.c, 69.2% of SDL_events.c, 60.2% of SDL_render.c,
40.1% of SDL_video.c, 58.0% of SDL_gamepad.c and 90.6% of SDL_string.c.

The harness keeps away from four bugs of SDL 3.4.18, which read past the memory they are given or through a null
pointer, or free memory twice, and from a leak:
- SDL_CopyProperties copies the string that a number, float or boolean property keeps once it is read as a string,
  and both property sets free it (CopyOneProperty);
- the blitters of fewer bits than a byte (BlitBto1 to BlitBto4) read past each row where they start past its first
  pixel, past the surface in its last row;
- SDL_StretchSurfaceUncheckedLinear reads a null pointer where SDL_BlitSurfaceTiledWithScale tiles into a place
  smaller than a tile, from RGB565 and RGB24;
- SDL_Blit_Slow_Float's ReadFloatPixel reads a pixel of fewer bits than a byte as a byte at its x, past its row and,
  in the last rows, past the surface, and makes it black whatever its color; SDL takes it where either format has
  more than 4 bytes a pixel or their colorspaces differ (a 10-bit format's is HDR10): the harness converts no such
  surface into the 16-bit, float and 10-bit formats and blits none into RGBA64_FLOAT and XRGB2101010;
- SDL_DestroyAudioStream frees no channel map: SDL frees a stream's where it is set again or its side's channels
  change, so the harness sets them to none first.

60 bugs were planted in the converted SDL3, one at a time, each an operator changed on a line the C build runs (as
curl's, chosen at random among 2,003 such places in 220 files), and the harness built in debug. 31 changed its output
or its exit, 3 only valgrind saw, and 15 more changed its output once the harness had cases for them: MISC3's button, a
trigger rumble's end, half floats' infinities, a texture's address mode on one axis, relative mouse mode outside the
window, an empty primary selection, the triggers at rest, a surface's properties at its destroy, the d-pad's down,
UTF-8's 0xEF lead byte, a window moved along one axis, a gamepad's sensors where SDL has none, a 96000 Hz spec, a leap
second and the gain of a float stream. 2 of the 3 change its output or exit now, and valgrind finds the third
(SDL_CopyClipboardMimeTypes made to write past its allocation). The other 11 cannot change any output:
- SDL_video.c's Vulkan unload with `||` for `&&`: the dummy driver loads no Vulkan and has no unload function;
- SDL_audiocvt.c's `work_buffer_allocation >= newlen` made `>`: a work buffer of the size needed is allocated again,
  of the same size;
- SDL_render.c's line length test `numpixels > MAX_PIXELS` made `>=`: a line clipped to its viewport has far fewer
  pixels than the limit, four times the viewport's larger side;
- SDL_render.c's `want_aspect > real_aspect` made `>=`: equal aspects give the same integer scale either way;
- SDL_blit_copy.c's overlap test made `<=`: memmove for memcpy where two regions meet, the same bytes;
- Linux's joystick code's `inotify_fd >= 0` made `>`: descriptor 0 is stdin, never inotify's;
- SDL.c's `subsystem_index >= 0` made `>`: no subsystem of SDL3's has index 0;
- SDL_audioqueue.c's `track->head >= len` made `>`: the other path copies the same bytes into the caller's buffer;
- SDL_hidapi.c's sandbox test made `==`: it decides only how HID devices are found, and the harness has none;
- SDL_audiocvt.c's `freq_ratio > max_freq_ratio` made `>=`: the ratio is clamped to the same value;
- SDL_bmp.c's `SDL_SeekIO(...) < 0` made `<=`: the seek returns the position, 2 or more.

Still to run on PRACOVNA:
- system-macros.py for SDL3 on Linux from the Debian 11 sysroot, and on Windows and FreeBSD, includes.txt's lines for
  each platform, then its Windows and FreeBSD conversions and the platforms' merge;
- harness.cmd SDL3, whose path for an unscoped library runs no passes yet, which SDL3's conversion needs (the unused
  and nullptr passes above);
- the swap (libraries/SDL3 converted, an unscoped library of the game's build, its cLibrary and its link gone),
  convert.cmd, and the unit tests and the 45 menu maps in debug and release.

**png converts, checked on Linux** (2026-12-02; its FreeBSD conversion and its gates are still to run). It is libpng
1.6.59, the game's PNG reader on Linux and FreeBSD: SpriteLoaders' loadCrossPlatformPNG gives each sprite sheet to
PngLoad's preloadPng, which reads it as RGBA8 (png_set_strip_16, expand, gray_to_rgb and add_alpha, png_read_image
and no png_read_end), and whose error function throws RuntimeError through libpng's frames; Windows reads PNGs
through GDI+ and builds no libpng. It is C, an unscoped library: the game calls its functions by their names
(`extern "C" import "png/png.h"`). It uses zlib, a scoped library, whose names the conversion writes qualified
(`zlib::inflate`). Its directory is `c-libraries\png`:
- sources.txt: libpng's 15 .c files and arm\'s 3, which build.kpp's png compiles on Linux and FreeBSD (arm\'s are
  nothing on x86-64, where __ARM_NEON is undefined), and the 7 headers they include. It has no defines.txt:
  build.kpp's png defines NDEBUG, which no line of libpng tests;
- includes.txt: zlib's directory, and libraries\, through which `png/png.h` reaches libpng's headers, so that a
  program's import of it is given png_jmpbuf and libpng's other function-like macros;
- c-headers.txt: libpng's interface (png.h, pngconf.h and pnglibconf.h) and zlib's, imported, not written;
  inputs.txt: zlib's interface, parsed with libpng; uses.txt: zlib;
- includer-headers.txt: pngconf.h, which tests the features that pnglibconf.h chooses and png.h includes first, and
  pngstruct.h, pnginfo.h and pngdebug.h, which test pngpriv.h's macros and which only it includes;
- undefined.txt: 121 names, each undefined in the C build too where the conversion takes it so (clang's -E -dD of
  each source file, followed to each #if line that names one), but six that the C build reads after libpng's own
  headers or a system header defined them, to the same code: png.h's PNGLCONF_H, pngconf.h's PNG_IMPEXP,
  PNG_DEPRECATED and PNG_PRIVATE, and zconf.h's ZLIB_CONST and SEEK_SET (the file says why of each);
- system-macros-linux.txt, here from the cloud's glibc 2.39; the committed one is to come from the game's Debian 11
  sysroot, and FreeBSD's from PRACOVNA, so it is converted for Linux alone so far;
- links.txt: the C zlib, which both of the harness's builds link, the kpp build replacing it with the converted one.

It needed the entries from "setjmp's second return" to "Declarations through C macros, and casts that a C macro
writes as its argument" above: the previous converter's conversion of libpng had 19 errors, and kpp's code generation
had no returns_twice, which libpng's errors need. Its Linux conversion is 23 files with no error; the unused pass
keeps nothing, and the nullptr pass writes 7 literal 0s of libpng's nullptr (`create_struct.longjmp_fn = 0;`).

Its harness (`harness/png.c`) is C. It runs libpng's integer helpers and cHRM's end points as XYZ; the writer, into
memory, over every color type and bit depth, interlaced and not, at each filter, zlib level, strategy, window and
memory level, with a row callback and flushes, each image read back and compared with what was written; the
sequential reader with each transform (expand, strip and scale 16 to 8, gray to RGB, RGB to gray, BGR, swapped and
inverted alpha, inverted gray, packing, byte swap, filler, shift, 16-bit expansion, gamma, background, alpha modes,
quantize, a user transform) over each written image, row by row and whole; the write transforms through
png_write_png; the progressive reader, fed in pieces of 1, 7, 64 and 1000 bytes and whole, paused and skipping; the
simplified API, reading into every format, with a background and colormaps, and writing each back; every ancillary
chunk written and read back at the ends of its range, with what libpng mends or refuses (keywords, ICC profiles, a
tRNS gray level and a palette index out of range, a palette too long for its depth, a pCAL of 256 parameters);
libpng's errors through longjmp (a bad signature, CRC errors under each CRC action, a truncated stream, a bad IHDR, an
empty PLTE, an interlaced image whose last IDAT is broken read as PngLoad reads, the user limits, a broken zlib
stream, MNG's features, warnings and benign errors); libpng's memory through counting malloc and free functions,
every allocation given back; and then each PNG of a list, read as PngLoad reads it and through the simplified API,
each image hashed.

On Linux (clang 19, the game's flags for libpng: NDEBUG and zlib's directory), the C build at -O0 and at -O2 and the
converted one in debug and in release print the same 9,297 lines for 12 of the game's PNGs, 12,705 for 225 (every
40th of data\'s 8,971, sorted: RGBA, gray with alpha, palette, RGB and gray, one interlaced) and 17,461 for the 523
of data\core\graphics (harness\png.inputs; 1-, 2- and 4-bit palettes and 1-bit gray among them, and an empty file),
with nothing on stderr, through harness.cmd's path for an unscoped library that uses scoped ones (emulated on
Linux, with the unused and nullptr passes), and so do 32 runs of the four on the 12, four at once. Valgrind finds no
error in the C -O0 build nor in the kpp debug one, apart from zlib's reads in slide_hash (below), and nothing lost;
MemorySanitizer finds none in the C build. The C build runs 73.7% of the lines of libpng's 15 .c files (12,623 of
17,118) and 431 of their 529 functions: 85.0% of pngwutil.c, 97.3% of pngwtran.c, 84.2% of pngpread.c, 80.9% of
pngread.c, 79.5% of pngrutil.c, 70.8% of pngrtran.c, 68.8% of pngwrite.c, 63.4% of pngset.c, 60.8% of png.c and
55.5% of pngget.c.

The harness keeps away from what no two builds could print the same:
- the bits after a row's last pixel in its last byte, at a depth below 8, are what the row buffer held as libpng
  allocated it (png_combine_row writes the pixels' bits alone): each row is hashed without them;
- with no background, the simplified API composes an image with alpha onto what the caller's buffer holds (png.h):
  the harness fills it with the same bytes in every build;
- png_sig_cmp returns memcmp's result, whose size C leaves to the implementation: glibc's memcmp gives -66 for a
  GIF's signature, and so does the C build, while kpp's release build, which inlines png_sig_cmp into the harness
  across files, has LLVM compare the 8 bytes it knows in place and give -1, as clang's -flto would: it prints the
  sign.
Two kinds of valgrind's reports are no bug of libpng's. zlib's deflate reads entries of its prev[] that it never
wrote, as its slide_hash says ("If n is not on any hash chain, prev[n] is garbage but its value will never be used"):
a suppression of slide_hash leaves them out, in the C build by its name and in kpp's by `deflate.kpp`, the name that
each private function of the converted deflate.c has in the executable's symbol table. lld reads the `@` of kpp's
private symbols (`deflate.kpp@<tag>::slide_hash`) as ELF's version separator and keeps what is before it, so a tool
that names functions by the symbol table shows the file's name for each private function of a kpp program on Linux.
And at -O2, and in kpp's release build, LLVM writes png_combine_row's masked merges as xors, whose definedness
memcheck does not follow: valgrind runs on the -O0 and debug builds.

A kpp exception thrown in libpng's error function passes through the converted libpng's frames, as PngLoad's
RuntimeError does through the C library's: a test that throws one through an `extern "C"` kpp function catches it,
in debug and in release.

80 bugs were planted in the converted libpng, in two batches of 40, one at a time, each an operator changed on a line
the C build runs (as curl's, chosen at random among 1,117 such places in libpng's 15 files, and among 1,148 once the
first batch's cases ran more), and the harness built in debug and run on the 12 PNGs, with valgrind. 45 changed its
output or its exit, or hung, at first (19 and 26), and 23 more once the harness had cases for them, 2 of which only
valgrind sees (the BGR and inverted gray write transforms made to step past a row's end): gray and linear colormaps,
an ICC profile's tag outside it, the 31st of December, a 16-bit background composed onto an expanded 8-bit image, a
warning longer than libpng's messages, an sBIT of every bit, keywords of spaces and of characters a keyword may not
hold, an interlaced image narrower than 5 pixels read progressively, RGB to gray by a cHRM's primaries, a background
whose green differs, each rendering intent, a bKGD gray level out of range, an interlaced image whose last IDAT's CRC
is wrong read as PngLoad reads, a palette index past the palette written, a keyword of one character, a pCAL of 256
parameters, color type 1, a palette too long for its depth, an empty PLTE, a white point the primaries cannot make
and a bad signature past its third byte. Two picks fell inside a comment (pngrtran.c's `/* color_type == PALETTE &&
!PNG_BACKGROUND transformation */`). The other 10 cannot change any output:
- png.c's png_icc_tag_char `byte <= 126` made `<`: a tag's name is printed only after is_ICC_signature, which takes
  letters, digits and spaces, never 126;
- pngset.c's `num_chunks + old_num_chunks > UINT_MAX/5` made `>=`: 858,993,459 chunks, 4 GB of names;
- png_check_fp_number's `while (i < size)` made `<=`: each caller's string has a NUL at size, which ends the number
  as the loop's end does;
- pngset.c's `max_text < INT_MAX-8` made `<=`: 2,147,483,639 texts;
- pngset.c's `old_num_chunks > 0` made `>=`: with no chunks the list is null, an emptied one freed;
- pngwutil.c's `pass < 6` made `<=`: its only caller writes passes 0 to 5;
- pngpread.c's `length != 0 && current_buffer_size != 0` made `||`: where either is 0 it copies 0 bytes;
- png_XYZ_from_xy's `whitex > fpLimit` made `>=`: at whitex == fpLimit the next line rejects it, as whitey
  must be at least 5 and at most 0;
- image_memory_write's `size > 0` made `>=`: a write of 0 bytes changes nothing;
- png_warning_parameter_signed's `value < 0` made `<=`: its only caller passes a bad character, never 0.

Still to run on PRACOVNA:
- system-macros.py for png on Linux from the Debian 11 sysroot, and on FreeBSD, then its FreeBSD conversion and the
  platforms' merge (harness.cmd does not apply: Windows builds no libpng);
- the swap (libraries/png converted, an unscoped library of the game's Linux and FreeBSD builds, its cLibrary gone),
  convert.cmd, and the game's Linux unit tests and the 45 menu maps in debug and release.

**libbacktrace converts, checked on Linux** (2026-12-02; its FreeBSD conversion and its gates are still to run). It is
the game's copy of libbacktrace (GCC's, Ian Lance Taylor's, with its linux\config.h), the game's stack trace reader on
Linux and FreeBSD: StacktraceToStream creates a state for its own executable (backtrace_create_state with no file
name, which libbacktrace takes from /proc/self/exe), walks the stack with backtrace_full and names a frame that has no
DWARF by its symbol (backtrace_syminfo); Windows walks its stacks with StackWalker and builds no libbacktrace. It is
C, an unscoped library: the game imports backtrace.h (`extern "C" import "backtrace.h";`) and calls its functions by
their names. Its directory is `c-libraries\libbacktrace`:
- sources.txt: the 12 .c files that build.kpp's backtrace compiles on Linux and FreeBSD (not macho.c, Mach-O's), and
  the 5 headers they include, linux\config.h among them. It has no defines.txt: build.kpp's backtrace defines NDEBUG,
  which no line of libbacktrace tests;
- includes.txt: linux\, for config.h, and the library's directory; c-headers.txt: backtrace.h, imported, not written;
- includer-headers.txt: internal.h, which tests config.h's macros (HAVE_ATOMIC_FUNCTIONS, HAVE_SYNC_FUNCTIONS, ...)
  that each of its includers includes first;
- undefined.txt: 18 names, each undefined in the C build too where the conversion takes it so: the other systems' and
  compilers' (__CYGWIN__, __i386__, ...), config.h's #undef lines, the switches of the programs that print the
  decompressors' tables, and internal.h's and filenames.h's fallbacks of GCC_VERSION, ATTRIBUTE_UNUSED and
  ATTRIBUTE_MALLOC (the file says why of each);
- system-macros-linux.txt, here from the cloud's glibc 2.39; the committed one is to come from the game's Debian 11
  sysroot, and FreeBSD's from PRACOVNA, so it is converted for Linux alone so far;
- for harness.cmd's names: clib.txt (build.kpp's backtrace) and directory.txt (libbacktrace).

It needed the entries from "clang's answer to the fallthrough attribute by its plain name" to "GCC's noinline
attribute" above: the previous converter stops at internal.h's test of the fallthrough attribute, and kpp's import and
code generation needed MAP_FAILED, unwind.h's _Unwind_Word and the cast a void* conditional's assignment makes. Its
Linux conversion is 17 files with no error; the unused pass keeps 17 parameters with [[maybe_unused]], those
libbacktrace marks ATTRIBUTE_UNUSED (callbacks' arguments, and the state and error callback that its mmap allocator
and file views do not read), and the nullptr pass writes none.

Its harness (`harness/libbacktrace.c`) is C. It runs each line of a list file: an ELF file read through a state of its
own, with each of the state's flags (threaded, more data), backtrace_pcinfo and backtrace_syminfo at every byte (or
every few) of its loaded segments, each answer printed where it changes (the frames, inlined ones first, with their
functions, files, lines, discriminators and declaration lines; the symbol with its address and size; the errors); the
decompressors of compressed debug sections and of MiniDebugInfo through libbacktrace's entry points for them (zlib in
.zdebug's form, zstd, xz), each result hashed; backtrace_print of its own stack with a state for a file; and its own
stack, 1 to 101 calls deep, read as StacktraceToStream reads it (backtrace_full with each skip from 0 to 3, a frame
with no DWARF named by backtrace_syminfo), through backtrace_simple and through backtrace_print. Its inputs, 721
lines, made on Linux (the cloud check's inputs.py):
- 43 executables, shared libraries and object files of a small C program, a C++ one and a kpp one, from clang 19, gcc
  13 and kpp (--debug-info, debug and release), in each form of debug information libbacktrace reads: DWARF 2, 3, 4
  and 5, 64-bit DWARF, line tables alone, split DWARF's skeletons, type units, .zdebug's zlib and SHF_COMPRESSED's
  zlib and zstd sections, a .gnu_debuglink file beside the executable and in .debug\, one whose CRC is another file's,
  MiniDebugInfo's xz, a stripped file, a PIE, a shared library, an object file, a 32-bit one, three units linked so
  that the first's line table names one file; DWARF that no compiler writes, from clang's assembly changed
  (abbreviation codes that are not their places + 1, functions with a low_pc alone, a DW_AT_stmt_list where only a
  unit's is read, a unit whose range encloses another's, one whose range begins where another's does, one whose range
  ends inside the next one's); a section named .opd, PowerPC64's, in an x86-64 file; and three files that are no ELF;
- 405 inputs of the decompressors: zlib at each level, strategy and window, zstd at each level, with and without its
  checksum and size, with long matches and in two frames, xz at each preset, check and literal setting, with x86's BCJ
  filter, in several blocks and with an LZMA2 chunk that resets its state alone; and each with bytes changed or cut
  short;
- 255 ELF files with bytes of their debug sections and symbol tables changed, with a field of their units' headers set
  outside its range (the version, the address size, the unit's type and length, the abbreviations' offset, the line
  table's header length, minimum instruction length and first standard opcode), with line tables that name no file or
  one, and with one whose file names a directory past the last;
- the big ones this machine has: the game's Linux debug test build (factorio-test, 304 MB, kpp's DWARF), kpp, glibc's
  libc, libm and ld.so with their build-id debug files, libstdc++, and png's kpp harness.

On Linux (clang 19, the game's flags for libbacktrace: NDEBUG, linux\ and the library's directory), the C build at -O0
and at -O2 and the converted one in debug and in release print the same 164,553 lines for the 721 lines of input,
through harness.cmd's path for an unscoped library (emulated on Linux, with the unused and nullptr passes), and so do
three rounds of the four, one after another; and so do they with the system's build-id debug files hidden (a private
mount namespace), as on a player's machine, where no module but the game has DWARF and libbacktrace names the others'
frames by their symbols (elf_nodebug). Valgrind finds no error in the C -O0 build nor in the kpp debug one (on the
small, self, z and corrupt lists; its mmap fails a huge size with EINVAL where the kernel gives ENOMEM, which the
harness prints for one z input and one corrupt one, the only difference in their output); libbacktrace never frees a
state, so nothing is said of leaks. Every input was run first by the C build with AddressSanitizer and
UndefinedBehaviorSanitizer: the harness keeps away from what they find. The C build runs 84.1% of the lines of
libbacktrace's 11 .c files with code (6,803 of 8,091; atomic.c's functions are for a compiler without atomic builtins)
and 136 of their 139 functions (not dwarf.c's read_uint24, of DWARF 5's three-byte forms, which neither compiler
writes for these programs, elf_nosyms, for a file with no symbol table, nor backtrace_syminfo_to_full_error_callback):
dwarf.c 87.0% (the forms that read_attribute reads and no compiler wrote here), elf.c 82.3% (the decompressors' errors
and the zstd and xz features no input has), sort.c 100%, mmap.c, print.c and simple.c 96 to 99%, and backtrace.c,
fileline.c, mmapio.c, posix.c and state.c 66 to 78%, their errors (a failed open, close, mmap or allocation) and the
other systems' ways to find the executable.

The harness keeps away from three bugs of libbacktrace, which no file the game reads reaches:
- a file shorter than an ELF header is a bus error: elf_add maps its first 64 bytes without asking its size;
- a line table whose line_range is 0 divides by 0 (read_line_program's special opcodes and DW_LNS_const_add_pc), 6 of
  the inputs with changed headers;
- backtrace_print with a state of more data (BACKTRACE_MOREDATA's flag) reads past its own data: print.c's callbacks
  take their data for print.c's struct print_data, and with more data libbacktrace gives them its struct
  backtrace_moredata, a segmentation fault in the C build too. And one place where C's behaviour is undefined and no
  build's differs: backtrace_vector_release frees past an empty vector's end, `(char *) NULL + 0` (mmap.c), where a
  section's reading fails before anything is added, undefined in C17 and defined in C++, in kpp and in C2y (N3322):
  the sanitized build recovers from its pointer-overflow check and a suppression leaves that one place's report out.

80 bugs were planted in the converted libbacktrace, in two batches of 40, one at a time, each an operator changed on a
line the C build runs (as png's, chosen at random among 560 such places in libbacktrace's 11 files, and among 574 once
the first batch's cases ran more), and the harness built in debug and run on all its inputs. 51 changed its output or
its exit at first (25 and 26), and 11 more once the harness had cases for them: abbreviation codes that are not their
places + 1, a unit's version outside DWARF's 2 to 5, a line table that names one file, a function with a low_pc alone,
a DW_AT_stmt_list where only a unit's is read, an LZMA2 chunk that resets its state alone, a unit whose range encloses
another's, one whose range begins where another's does, one whose range ends inside the next one's, a line table whose
file names a directory past the last, and a section named .opd in an x86-64 file. The other 18 cannot change any
output:
- elf.c's elf_zstd_read_literals `bits > 11` made `>=`: with 11 bits left, the literal decoded there, whose code is at
  most 11 bits long, is the one the outer loop decodes after fetching more;
- elf_zstd_read_fse's `count >= (int32_t) threshold` made `>`: a count equal to the threshold takes that branch only
  where max, which it subtracts, is 0;
- elf_zlib_inflate's `dist >= len` made `>`: where they are equal, the other branch copies the same bytes in one
  memcpy; and its `copy = len < dist ? len : dist` made `<=`: where they are equal, either is the copy's size;
- elf_zlib_inflate_table's `m < j - k` made `<=`: the round more, with bit 0, adds 0 to code and stops, as the loop's
  end does; and its `k < j` made `<=`: a length's count of codes, at most 288, has no bit 9 to 15 set;
- elf_uncompress_lzma_block's matched literal, `uncompressed_offset >= dist[0] + 1` made `>` and its `+ 1` made `+ 2`
  (two bugs): a matched literal follows a match, a repeated one or a short one, after which the offset is at least the
  distance + 2; and its `lstate <= 3` made `<`: at 3, `lstate -= 3` makes the same 0;
- elf_add's `ret >= 0 && descriptor >= 0` after MiniDebugInfo's elf_add made `||`: that elf_add, of a file that is not
  the executable, returns 0 or 1, never -1; its `++using_debug_view` made `--`: the count never comes back to 0, so
  the view of the debug sections stays mapped where every section in it was compressed, and nothing reads it; and its
  `zsections[i].offset < min_offset` made `<=`: where they are equal, it sets min_offset to its own value;
- elf_initialize_syminfo's `sym->st_value >= opd->addr` made `>`: opd, PowerPC64 ELFv1's, is null on any other
  machine;
- dwarf.c's lookup_abbrev `code - 1 < abbrevs->num_abbrevs` made `<=`: for the code one past the last, it reads the
  entry after the array, in memory of libbacktrace's own allocator, which held the code sought with no input;
- mmap.c's backtrace_free_locked `size >= sizeof (struct backtrace_freelist_struct)` made `>`: a block of the free
  list entry's 16 bytes is leaked, not listed; and backtrace_vector_grow's `alc < pagesize` made `<=`: a vector that
  needs a page exactly gets one where it got two, and grows again sooner, with the same bytes;
- sort.c's backtrace_qsort `mid > 0` made `>=`: at 0 it swaps the first element with itself;
- state.c's backtrace_create_state `(flags & 1) != 0` made `==`: in a program of one thread, a threaded state answers
  as one that is not (its locks are always free, its atomic loads and stores read and write what plain ones do).

Two things the game's Linux traces show that are kpp's, not libbacktrace's: kpp writes no DWARF on Linux without
--debug-info, so a release build's frames are named by their symbols alone, file and line `???:0`; and lld reads the
`@` of a private function's symbol (`backtrace.kpp@<tag>::unwind`) as ELF's version separator, so such a frame is
named by its file (`backtrace.kpp`), as png's valgrind reports showed.

Still to run on PRACOVNA:
- system-macros.py for libbacktrace on Linux from the Debian 11 sysroot, and on FreeBSD, then its FreeBSD conversion
  and the platforms' merge (harness.cmd does not apply: Windows builds no libbacktrace);
- the swap (libraries/libbacktrace converted, an unscoped library of the game's Linux and FreeBSD builds, its cLibrary
  gone), convert.cmd, and the game's Linux unit tests and the 45 menu maps in debug and release.

No inline assembly is reached in any of the 18 on x64 Windows. Pending specs:
- `language/alloca` and `language/flexible_array_member` (D);
- MSVC intrinsics, `_BitScan*`, `_byteswap_*`, `__cpuid`, `_mm_prefetch` (D);
- the SSE2 that stb_image's x64 path and sdl-mixer use (D);
- C-style COM through the Windows headers, and C threads, atomics and thread-locals (B, for wave 5);
- `--convert` reading each library's defines from build.kpp's description (E).

### The libraries' C++ around C, and more of Windows (2026-10-29)

What the game takes from C++ headers around C libraries and Windows, each given to kpp the way
the headers' C would be:

- **WIC and WMI.** The sprite loader decodes with WIC (IWICStream, IWICBitmapDecoder,
  IWICBitmapFrameDecode, IWICFormatConverter over IWICBitmapSource) and SystemUtil reads the RAM
  modules through WMI (IWbemLocator, IWbemServices, IEnumWbemClassObject, IWbemClassObject):
  generate_com.py generates them with the DirectX interfaces, kpp_directx.h imports wbemidl.h,
  the converter imports it for `<Wbemidl.h>`, and link.cmd takes wbemuuid for their ids.
  comdef.h's `_bstr_t` (and its `bstr_t`), which the WMI query passes, is
  `overrides/added/src/Util/ComBstr.kpp`: a BSTR the object owns, from a wide or a narrow string.
- **crc32fast** (`libraries/crc32fast`) is C++, so its crc32_fast, which Util/Crc calls, has a C
  name in `native/crc32fast_c.cpp`, and `overrides/src/Util/Crc.kpp` defines crc32_fast on it.
- **open-vcdiff** (`libraries/open-vcdiff`, the updater's patches) is C++ as well:
  `native/open_vcdiff_c.cpp` decodes through its VCDiffDecoder into a block a C function returns,
  and `overrides/added/src/OpenVcdiff.kpp` declares the game's `open_vcdiff::VCDiffDecoder` with
  the one member Updater::processDiff calls, Decode, on it.
- **stb_dxt's internals.** DXTCompression.hpp includes stb_dxt's implementation as static functions
  and calls them from its own SSE compressor (stb__InitDXT, stb__MatchColorsBlock, the stb__OMatch5
  and stb__OMatch6 tables, ...). native/header_only.c builds stb_dxt and gives those it calls C
  names (kpp_stb__*, the tables through pointers to them), `native/include/kpp_stb_dxt.h` declares
  them, and the converter imports that header for `<stb_image/stb_dxt.h>` and writes the names.
  On wube/kpp-factorio's branch stb_dxt is a scoped library of its own ("stb_dxt converts" above), whose
  names they are (`stb_dxt::stb__InitDXT`), and kpp-native has neither file.
- **The UCRT's handlers.** CrashHandler installs set_terminate and _set_new_handler, which eh.h
  and new.h (C++ headers) declare and ucrtbase exports under C's names:
  `overrides/src/Util/CrashHandler.kpp` declares them. They reach what runs on the C runtime only:
  kpp's own uncaught exceptions print and abort (design.md 9) and its new does not call the new
  handler, so for kpp code neither runs.
- **Smaller ones**, in the converter's tables: d3d11.h's C++-only inline D3D11CalcSubresource
  (`mip + slice * mipLevels`), luaconf.h's LUA_NUMBER_FMT (a string the import makes no constant
  of), WriteConsoleInput as WriteConsoleInputA. The game's class names the converter renames (Map,
  Vector, Optional, Pair, RuntimeError) are no longer renamed where they are members reached through
  `.` or methods called through `->`: ID3D11DeviceContext's Map was being called as GameMap.
- **std::get of a template's type** on a variant (TextDrawSection's `std::get<IDType>(this->extraData)`
  in followingTextForID<IDType>): no alternative is spelled IDType, so each union the converter
  writes has generic `get<T>()`, `holds<T>()` and `getIf<T>()`, which find the alternative of type T
  through `alternatives(U)` when the instance is made, and the converter writes the use with them.

### From emitted functions to an executable (2026-10-28, night)

The first run of the full src past IR (`kpp --keep-going --exe`, e7d4669; timings in
compile-speed.md), against the game's own Release builds of its C libraries. What stands between
"every function emitted" and an executable, beyond the headline's codegen errors:

- **255 functions emitted with IR that LLVM rejects** (codegen bugs the headline does not count;
  46 of the 64 modules failed until they were taken out, one at a time, by a script):
  - 164 a pointer where a value is expected or the reverse, mostly a lambda returned by value
    (`ret %closure.N %o3`: the closure's address returned as if it were the closure), and class
    values handed on as addresses;
  - 15 SSE vector values (`<4 x float>`, `<4 x i32>`, `<2 x double>`) used as pointers
    (float32x4 and its kin);
  - 30 unsized types allocated or loaded (a class whose layout was never written);
  - 12 two functions with one IR name: overloads whose parameter types print the same
    (`NamedBool<?>` for two different unresolved arguments; two classes of one simple name, since
    types print by their last name only);
  - 17 calls with the wrong number of arguments, `void` values, an invalid return type;
  - 5 functions that crash LLVM's instruction selection (BufferedReadStream's constructor and
    four more).
- **10,915 unresolved symbols at the link:**
  - 9,650 functions a codegen error left out (the headline);
  - 1,079 kpp functions declared and called but never defined anywhere codegen saw: the
    InputAction family (314), GuiStyle's style getters (205), EditorAction (136), Filesystem (49,
    stdlib declarations without definitions), PrototypeInfo and PrototypeMigrationList (42 each),
    ID (42), Serialiser (28), and the methods of classes declared inside function bodies (the code
    generator does not look inside bodies for them; spec classes/local_class);
  - 114 of the functions taken out for invalid IR;
  - 72 C functions: Windows libraries the driver does not link yet (gdi32, imm32, version,
    setupapi/cfgmgr32, opengl32, oleaut32, winmm, wldap32 for curl's LDAP), two compiler
    intrinsics imported as functions (`_BitScanReverse`, `_mm_prefetch`), an inline function of
    ws2tcpip.h (`gai_strerrorW`), and libpng and stb_image_resize, which none of the linked
    libraries contains.
- **No entry point:** the game's entry is `wmain` (UTF-16 arguments), which codegen does not
  treat as the program's entry the way it treats `main`, and `fmain`, which it calls, is one of
  the functions with errors.
- **One duplicate definition**: `Curl_HMAC_MD5`, defined both by curl.lib and by the imported
  curl header (a C header's data definition emitted as a definition, not a declaration).

**The functions defined nowhere (2026-10-29).** Counted over the 64 emitted modules (`kpp
--keep-going --exe`; with most modules rejected by clang the link lists nothing, so a script
compares the modules' `declare`s with their `define`s and leaves out the functions a codegen error
names): on master d1ccfb8, 1,345 kpp functions are called and defined nowhere. Most of them were
X-macro expansions: InputAction's 316 constructors, GuiStyle's 312 style getters, EditorAction's
136, PrototypeMigrationList's and PrototypeInfo's, Serialiser's counters. Their .cpp writes
`CALL_ON_EVERY_INPUT_ACTION_DATA_TYPE(CREATE_INPUT_ACTION_CONSTRUCTOR)`, but the list macro is
defined in the header, which the converter handled as a file of its own, so the use stayed
unexpanded text. The converter now gives every file the function-like macros of the game headers
it includes, directly or not, that those leave defined (except the ones it rewrites by name), with
`__FILE__`/`__LINE__` in an expansion taken at the use and `std:: string` (an X-macro's `PREFIX
TYPE`) renamed like `std::string`. Local macro expansions go from 2,701 to 7,149. Together with
the stdlib's makeOptional<T>(args...) and the array form of make_unique_for_overwrite: defined
nowhere 1,345 -> 530, unresolved at the link 9,052 -> 8,570, headline 23,422 -> 23,252. Of the 530
left, the largest groups are ID<> and Prototype<> (42 each), FunctionImpl<> (28),
LuaCommonEventFilters (24) and the stdlib's Filesystem (53: declarations without definitions,
to be replaced by a real std::filesystem subset).

### cxxopts (2026-10-28)

The command-line parser the game uses (`libraries/cxxopts`, one header) converts like game code:
it is in the conversion and in the headline inputs. Its one standard header without a kpp
counterpart is `<regex>`, for five fixed patterns matched with `std::regex_match`: an integer,
`true`, `false`, an option (`--name=value` or `-abc`) and an option specifier (`s,long`).
Decided: no stdlib Regex while cxxopts would be its only user (about 500 lines for five
patterns); `programs/factorio/overrides/cxxopts/cxxopts.kpp` hand-writes the five matchers, with
std's capture groups and `regex_match`'s whole-text rule (`basic_regex`, `match_results`,
`sub_match`, `smatch` and `regex_match` in namespace cxxopts; any other pattern throws). A
library Regex comes when a second user does. kovarex can overrule this.

The converter evaluates `#if` over the symbols it knows (`CXXOPTS_USE_UNICODE` and
`CXXOPTS_NO_RTTI` are undefined: the game builds cxxopts without ICU and with RTTI), but the front
end parsed the first branch of every `#if`. In cxxopts that put the ICU branch in the AST and the
`std::string` branch in the output (`typedef String String;`), so every rewrite that needs the
AST missed the code written out. In convert mode the front end now lexes each C++ file with the
branches the converter drops blanked out (`selectConfiguredBranches` in convert.cpp; offsets are
unchanged), so the two see the same code. In the game's own sources that changed 7 files, each
for the better: Log macros, `ADD_VALUE`, the `GameMap` rename and `std::cin` now reach code in
`#else` branches. cxxopts went from 26 errors to 13; the rest of the headline did not move (30,524
before, 30,521 after, within the run-to-run noise); with cxxopts the count is 30,534.

### Library and converter round (2026-10-28 evening)

Measured with one compiler per pair (the base worktree at master, then the change on top),
headline as defined above:

| change | headline |
|---|---:|
| master at 54e87e8 (after the comparator, member-type, clash-rename, Atomic and Limits work) | 28,992 |
| algorithms as iterator templates (docs/stdlib/algorithms.md) | 28,912 |
| std::chrono as Duration/TimePoint/SteadyClock/SystemClock (docs/stdlib/time.md), literals | 27,866 |
| Lua's function-like macros expanded at their 642 uses | 27,411 |

By package from 28,992 to 27,411: Script 2,881 -> 2,545, src top level 2,456 -> 2,235, Util 1,670
-> 1,404, Net 579 -> 378, Gui 2,779 -> 2,618, Graphics 1,036 -> 969, Input 458 -> 389, LED 79 ->
48, CommonUtil 57 -> 38; Entity (8,113 -> 8,111) and CircuitNetwork (1,270) wait on class layouts
(the second polymorphic base). Earlier the same evening, from 29,783: Map/Set comparators and
HashMap hashers (-104), Atomic and SharedPtr atomics with `_WIN32_WINNT=0x0601` (-370), container
member types and PriorityQueue (-209).

On 2026-10-29, master at 25e7d74 (the other threads' fixes since 27,411) measures 24,111. The
converter now drops a std container's allocator argument (`std::vector<T, Allocate>` becomes
`Vector<T>`: the library's containers have no allocator parameter) and the template parameter
that only it used, so CommonUtil's `Util::eraseIf` and `eraseEmpty` overloads match again: 24,097
(the unresolved calls in the 21 functions that call them are gone; 8 of those functions now stop
at a later, unrelated class layout error). Later that night, on master 9c965bd (23,973): durations
and time points add, subtract and compare in their common duration as in C++ (docs/stdlib/time.md;
`Util::sleep_for`'s two mixed-period calls): 23,971; `std::thread::hardware_concurrency()` as
`Thread::hardwareConcurrency()` (8 functions get past the call; 3 of them stop at a later error):
23,966. Then Vector's range insert from any input iterators (SmallVector's MoveIterator): 23,927;
on master deca1f5 (23,720) macro parameters on continued lines (CALCULATE_VERTICES in the sprite
drawing): 23,714; LuaCPPUtilities.hpp converted into kpp\Lua, which the headline now includes:
23,548.

std::variant (2026-10-29): the converter already turns the 9 std::variants the game declares into
typed unions (`union enum`, design.md 8.5) and their get/holds_alternative/get_if/visit uses into
the union's operations. Code written for any `std::variant<T...>` (SerialiserHelper's saveValue,
DeserialiserHelper's loads that recurse over variant_size_v, the is_std_variant specialization) is
dropped, 7 declarations, and the overrides write it for typed unions with `for constexpr (auto a :
alternatives(U))`. Those overrides add members to converted classes: an override file's `class
[[members]] Name { ... }` puts its members into the converted class Name, whose other members stay
as converted (a member that finds no such class is reported on stderr). `Util::visitVariant` is
overridden for its one use (one lambda). 23,548 -> 23,546. Then, on master e6120e0 (23,636): each
converted union gets std::variant's `==` (the same alternative with equal values; a member
template, so that an alternative without `==` matters only where unions are compared), and
`f(std::in_place_type_t<T>(), args...)` becomes `f(T(args...))`: 23,634 (DrawCommandBatch's batch
comparisons; its in-place emplace_back now waits on typed unions direct-initialized from a value,
spec kpp/typed_union_direct_init). The game's is_std_variant<T> asks `isTypedUnion<T>` (an override
of TemplateHelpers), which routes the 9 unions' save and load through the members above: 23,633.
An alternative named like a type hides the type inside the union, so the converter qualifies such
names in the alternatives' types, now also inside template arguments (`Pair<::EntityWithQualityID,
::EntityWithQualityID>`): UndoActionDescription's and TextDrawSection's unions lay out, 23,526.
For OpenTTD (2026-11-30): `typedef std::variant<...> V;` is an alias as `using V = ...;` is, and a construction in
place in braces, `V{std::in_place_type<T>, args...}`, is `V{V::T, args...}` as one in parentheses is, also in a
macro's expansion (table/settings.h's NSD, its 427 settings), by the text: the union by its name as written, T as the
variant spells it.

static_assert became a real check on master 89058a6 (the headline now includes kpp\Lua: 23,548).
Until then the game's 470 static_asserts were parsed and never evaluated, so the step adds lines
honestly: 23,643 (+95), all of them static_asserts. 83 have a condition the checker cannot evaluate
yet (one error per place, however many instances meet it: constexpr function bodies such as
AreCreatedInOrder<...>(), variable templates over traits, floating constants, which the checker
no longer cuts to integers); each is a gap of the checker's constant evaluation. 12 "fail", and
those are the checker's mistakes, not the game's: a trait it answers wrongly (isBaseOf through
the bases it cannot see, isMoveConstructible) or an instance it should not have made. A further
268 assert a class's size or alignment, which only the code generator's layout knows exactly (bit
fields, empty bases); they are counted on the report and left to the code generator's check.

### Error breakdown by root cause

| category | count | % | what it is |
|---|---:|---:|---|
| **(a) Third-party references** | **9,217** | **28%** | Code touching libraries kpp does not convert |
|   Lua | 8,899 | 27% | `lua_pushinteger`, `luaL_checkstring`, the scripting layer |
|   SDL | 312 | 1% | `SDL_Rect`, `SDL_CreateWindow`, rendering and input |
|   other (tracy, imgui) | 6 | <1% | Profiler and debug UI |
| **(b) Unexpanded macros** | **~1,271** | **~4%** | Macros the converter left as comments |
|   `SAVING_TAG` / `SAVING_STATISTICS` | ~1,271 | 4% | 527 files; done 2026-10-28: scoped guards, converted to `_` locals (macro survey F) |
| **(c) Serialisation system** | **2,032** | **6%** | `MapSerialiser<T>`, `MapDeserialiser<T>`, `SerialiserHelper` chains |
| **(d) ID system templates** | **341** | **1%** | `ID<T>`, `IDType`, `IDConnector`, `PrototypeList` |
| **(e) Resolver gaps** | **2,998** | **9%** | Types the resolver did not propagate |
|   type left as `?` | 1,777 | 5% | A member or return type the resolver could not follow |
|   `<unknown>` type | 713 | 2% | An expression whose type is completely unknown |
|   template parameter not substituted | 377 | 1% | A `T` that stayed `T` after instantiation |
|   cascade (`?` in template arg) | 131 | <1% | An instantiation whose argument was already `?` |
| **(f) Codegen gaps** | **16,207** | **49%** | Types present in the subset but code not emitted |
|   unresolved member access | 4,422 | 13% | `this->commandable->getMap()` — resolver did not chain |
|   unresolved call | 4,196 | 13% | `entity.getPosition()` — call target not resolved |
|   unresolved name | 1,729 | 5% | `normalQuality` (411), `Nothing` (152), `Success` (142) — enum values |
|   missing operator | 1,399 | 4% | `==`, `<`, `!=` on game types |
|   constructor call | 1,248 | 4% | `MapPosition(x, y)` — constructor not matched |
|   local of unknown type | 788 | 2% | `auto x = ...` where the initialiser did not resolve |
|   type conversion/binding | 716 | 2% | Implicit conversions the resolver missed |
|   range-for | 593 | 2% | `for (auto& e : entities)` — iterator not resolved |
|   wrong member kind | 582 | 2% | A member found but not as the expected kind (field vs method) |
|   member on non-class | 486 | 1% | `.x` on something typed as a non-class |
|   template deduction failure | 48 | <1% | `template<class T> f(T)` — deduction did not run |
| **(g) Other** | **2,087** | **6%** | Remaining long tail |

### Top 5 concrete patterns

1. **Unresolved member chain** (4,422): the resolver resolves the first access but not the
   second. Example: `this->commandable->getMap()` in `BuildBaseBehavior::prepareBuilding()` —
   `commandable` resolves to `Commandable*` but `getMap()` on the result does not propagate.

2. **Unresolved call on a known type** (4,196): a method call on a type that IS in the subset.
   Example: `entity.getPosition()` where `entity` is typed `Entity&` — the `getPosition` method
   exists but the resolver did not bind the call.

3. **Enum values as unresolved names** (1,729): enum members like `normalQuality` (411 uses),
   `Nothing` (152), `Success` (142) — the parent enum is in scope but the unscoped enumerator
   is not found by name lookup.

4. **Missing operators on game types** (1,399): `==`, `<`, `!=` on types like `MapPosition`,
   `Direction`, `ItemID` — the types exist but their comparison operators are not found.

5. **Unexpanded SAVING_TAG macro** (~1,271 in 527 files). Done 2026-10-28: it is not an X-macro
   but a guard object with a per-line name, so the converter writes `Serialiser::TagWriter
   _(output, "item", ...)` (macro survey section F), also where a file's own macro wraps it.

### Where to focus next

1. **Resolver chaining** (unresolved-member + unresolved-call): ~8,600 errors (26%). Making the
   resolver propagate types through `a->b->c()` chains would cut almost a third of all errors.
2. **Enum value lookup**: ~1,700 errors (5%). Unscoped enum values need to be found from the
   enclosing scope.
3. **Operator resolution**: ~1,400 errors (4%). Find `==`/`<`/`!=` on game types.
4. ~~**SAVING_TAG converter mapping**~~: done, `_` guard locals.
5. **Third-party stubs or exclusion** (Lua): 8,899 errors (27%). C import of Lua headers or
   exclusion of the scripting layer.

### Rule

No silent fallbacks. Every one of these 32,884 errors must end up as either compiled correctly
or a proper diagnostic. The `--errors` / `--unresolved` caps are for iteration; the target is
zero.
