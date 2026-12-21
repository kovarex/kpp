# kpp - C++, but better

kpp aims to be very close to C++, while fixing its biggest shortcomings. Existing C++ programmers
should feel at home, and existing C++ code should convert to kpp mostly automatically: two whole games
already have (see [Status](#status)).

**[Getting started](docs/getting-started.md)**: install kpp, build a first program, build a project.

## What kpp fixes

- **Compile times.** One persistent, multithreaded compiler sees the whole program at once: every
  file is parsed once, every template instantiated once, and an edit rebuilds only what it touched, so
  an edit of one function builds in a second or two. [Compile times](#compile-times) has two whole games
  measured against their own C++ builds.
- **Run speed.** Optimized builds go through LLVM, with ThinLTO or the whole program optimized as one: a
  game converted from C++ runs a little faster than the C++ build its players get ([Run speed](#run-speed)).
- **Disk use.** A whole game's debug build takes about a tenth of the disk its C++ build does
  ([Disk use](#disk-use)), and less as the compiler keeps more in memory instead of on disk.
- **Memory.** No translation unit re-parses the same headers, so the compiler holds each declaration
  once instead of once per file. (Measured comparison to come.)
- **No includes, no forward declarations.** Every top-level name is visible in every file, in any
  order; there are no headers, no `.hpp`/`.cpp` pairs, and code can move between files freely.
  `private` keeps a name inside its file, and libraries keep their names behind their own
  qualifier (`zlib::compress`) unless they choose otherwise.
- **The editor knows what the compiler knows.** The compiler itself is the language server
  (`kpp --lsp`), so completion, errors and navigation in VS Code, Visual Studio and other editors come
  from the same compilation, in the configuration you build.
- **One compiler everywhere.** The same compiler and standard library on every platform, no
  per-compiler quirks. kpp runs on Windows, Linux and macOS and builds for Windows, Linux, FreeBSD and macOS.
  A release is self-contained: it compiles and links without Visual Studio or a Windows SDK, and on a Mac with
  nothing but Apple's Command Line Tools.
- **No silent surprises.** An unsupported construct is a compile error, never a guess: a `struct` is a
  checked public value type, a `class` checks access, two declarations of one name are an error.
- **A build described in kpp.** `build.kpp` is ordinary kpp code, run by the compiler: targets,
  configurations, library options and a hook for the special cases, with no second build language.

## Status

kpp is young, under heavy development, and changes every day; releases are numbered `0.MINOR.PATCH`. The
compiler (lexer, parser, resolver, type checker, templates, compile-time evaluation, code generation through
LLVM) and its own standard library work on real programs. Every construct the compiler supports has a test in
`compiler/tests/spec/`; the decided rules are in [docs/design.md](docs/design.md).

Two whole games are converted to kpp, and they are what kpp is measured on:

- **Factorio.** The game's code is all kpp, and so are 20 of the C and C++ libraries it links (zlib, zstd, ogg,
  vorbis, opus, imgui, re2 and others). It builds and runs on Windows and Linux: Factorio's CI builds it on both
  for every change and runs its unit tests, their results checked step by step against the C++ build's (CRCs),
  and runs them under AddressSanitizer, ThreadSanitizer and UBSan too. Its 45 menu maps replay identically, in
  debug and release.
- **OpenTTD.** The branch kpp of [kovarex/OpenTTD](https://github.com/kovarex/OpenTTD) is the game as kpp code
  with a build.kpp, one tree for Windows, Linux and macOS. Its CI builds it on all three for every push, runs
  OpenTTD's unit and regression tests, compares a new game's first view with OpenTTD's C++ build's, byte for
  byte, clicks through the 28 menus of its main toolbar (on Windows and Linux) and publishes the game for the
  three systems as a [release](https://github.com/kovarex/OpenTTD/releases).

### Compile times

Each game against its own C++ build, in debug unless a row says otherwise. Factorio on Windows (32 threads):

| | C++ (MSVC, FASTBuild) | kpp 0.2.1340 | kpp faster by |
|---|---:|---:|---:|
| Edit of one function | 25 s | 1.7 s | 15x |
| Edit of an inline function used across the game | 55 s | 2.1 s | 26x |
| Clean build of the game, libraries already built | 42 s | 11.4 s | 3.7x |
| Whole build of factorio.exe, every library included | 46 s | 14.2 s | 3.2x |
| Whole build of factorio-test.exe (the unit tests), every library included | 60 s | 15.9 s | 3.8x |

The kpp column is the installed kpp 0.2.1340 (bdf11989, 2026-11-10), run as a user runs it: kovarex's `kpp measure`
in a factorio-in-kpp checkout (8dc0c25e2; the average of 3 rounds, the compile server warm for the edits, the machine
0-1% busy before each round) on his machine (Ryzen 9 9950X, 32 threads, 128 GB). The C++ edit times were measured on
the development machine, the same processor (the average of 2 rounds). The C++ clean and whole
builds are kovarex's own measurement; the clean build is of a precompiled-header change, practically only Factorio
recompiling. The last two rows are whole builds including all the C and C++ libraries the game links. Both sides
build full debug information. What makes kpp's builds fast: [docs/compile-speed.md](docs/compile-speed.md).

The same game on Linux, on a machine of the same processor (clang 23 and lld for the C libraries), kpp alone: the
game's C++ build is measured on Windows only.

| | kpp 0.2.2745 |
|---|---:|
| Edit of one function | 0.8 s |
| Edit of an inline function used across the game | 0.9 s |
| Clean build of the game, libraries already built | 3.6 s |
| Whole build of factorio, every library included | 7.2 s |
| Whole build of factorio-test (the unit tests), every library included | 8.0 s |

kpp 0.2.2745 (0ab6b8cc, 2026-12-20)'s Linux release on wube/kpp-factorio c8e2ff565a6, the average of 3 rounds (they
differ by at most 0.04 s): the first three rows by `kpp measure`, the whole builds from an empty `build/` and `bin/`
with `--no-server`, the C libraries (OpenSSL, SDL3, curl and others) compiled beside the game.

OpenTTD on Linux (Ryzen 9 9950X, 32 threads; clang 23 and lld on both sides):

| | C++ (clang, CMake, Ninja) | kpp 0.2.2745 | kpp faster by |
|---|---:|---:|---:|
| Edit of one function | 2.5 to 2.6 s | 0.3 to 0.4 s | 7x |
| Edit of a template that 424 of the C++ files compile (`Clamp`) | 30.3 to 30.4 s | 0.3 to 0.4 s | 90x |
| A data member added to a class that 98 of the C++ files compile (`Vehicle`) | 9.6 to 9.8 s | 0.7 to 0.8 s | 13x |
| Clean build of the game | 30.7 to 31.1 s | 6.4 to 6.5 s | 4.8x |
| Clean release build (C++ `-O2`; kpp `-O2` with ThinLTO) | 42.0 to 42.7 s | 19.4 to 19.7 s | 2.2x |
| Clean release build, C++ with ThinLTO too | 47.7 to 48.0 s | 19.4 to 19.7 s | 2.4x |

The C++ column is OpenTTD 5bf68af440 as its CMake builds it (`ninja openttd`: 508 compiles and the link; CMake and
the code generators before it not counted), the kpp column the fork's tree at 6e089a817e built by kpp 0.2.2745's Linux
release (`kpp openttd debug`, `kpp openttd release`), on 2026-12-20: one build at a time on an otherwise idle machine,
the clean builds' rounds interleaved (3 in debug, 2 in release), kpp faster by the ratio of the averages; the edit
ratios are rounded, as the times are measured to 0.1 s. kpp's edit times are each edit's first build. The fork's `kpp/build-bench.sh` measured both columns. To measure kpp's side of the
first two rows and of the clean build on your own machine, run `kpp measure` in a checkout of the fork
([docs/getting-started.md](docs/getting-started.md#measuring-the-readmes-compile-times-yourself)).

### Run speed

Factorio's kpp final build runs the game's 45 menu-screen maps in about 0.85x the time of the C++ FinalRelease build
players get (0.84x to 0.87x across runs), and two real saves in 0.96x and 0.97x: the same configuration and Factorio
commit on both sides, identical checksums, and no map slower than C++ (kpp f8787782, Factorio 4c178a5b915,
2026-11-07).

### Disk use

Factorio's C++ build directory holds more than 16 GB of object files. The kpp debug build of the same game is about
1.5 GB in all, executable and debug information included.

## The language

kpp is C++ with a few rules changed and a few things added. Everything in this section works today;
what is decided but not built yet is under [Planned](#planned). Every rule that differs from C++ is in
[docs/differences-from-cpp.md](docs/differences-from-cpp.md), and [docs/primer.md](docs/primer.md) is the one page of
it a C++ programmer, or an AI assistant's context, needs to write kpp.

### Safer by default

- **Exhaustive `switch` on an enum.** A `switch` without `default` must name every value, or it does
  not compile; a value outside them (a corrupted byte, a bad cast) aborts at run time instead of
  falling out of the switch.
- **No format strings.** `std::println("x = ", x)` prints its arguments in sequence; a type becomes text
  through its `appendTo`, C text (a `const char*`) as its text, and any other pointer only through
  `std::address(p)`. A function takes the same pieces as a trailing `std::Text` parameter
  (`log("x = ", x)`), and so do `assert(cond, "x = ", x)` and `release_assert`, their message made only
  when `cond` fails.
- **Strings join with `+`.** `"names." + kind.str()` is a String when both sides are C text (string
  literals, char arrays, `const char*`) or one side is a String or StringView, so it never matters
  whether a part came from `c_str()`. C++ adds no two pointers; a string literal plus an integer, C++'s
  pointer arithmetic, is an error.
- **Safe navigation `?->` and the Elvis `?:`.** `a?->b?->foo()` calls `foo` only when `a` and
  `a->b` are set. When one is not, a pointer result is null and a bool false, and any other result is an
  `std::Optional`, which `?:` unwraps: `i32 power = train?->engine->power ?: -1;`. `a ?: b` is `a ? a : b`
  with `a` evaluated once.
- **Explicit by default.** A constructor or conversion operator converts implicitly only when marked
  `implicit` (`implicit Celsius(double degrees)`), and the keyword `explicit` is gone. A function
  argument's braces name their type: `draw(Color{1, 0, 0})`, not `draw({1, 0, 0})`, unless they are a
  container's list: `fill({1, 2, 3})`.
- **Arguments matched by type.** A call no overload takes by position goes by the arguments' types:
  `Build(position, BuildMode::Forced)` for `Build(MapPosition position, Direction direction = North,
  BuildMode mode = Normal)` skips `direction`, in any order, with no template instance per combination.
  An argument two parameters fit is an error, never a guess.
- **No implicit fallthrough.** Every `case` ends with an implicit `break`; falling through is written
  `fallthrough;`, and a body several values share is one label, `case North, South:`.
- **A class with a virtual function has a virtual destructor**, written or not, so `delete` through a
  base runs the whole object's destructor. A COM interface, whose vtable is not kpp's to change, says
  `[[foreign_vtable]]` and cannot be deleted.
- **Required `this.`**: a member is written `this.x` and a static one `This::count`, so that adding a
  local or a global never changes what an existing line means; a bare name is never a member.
  `This` names the class the code is in (`Vector<T>` inside Vector). Outside a scoped enum its values
  are `Direction::North`, in case labels too.
- **Required `override`** on every function that overrides a virtual one (or says `final`).
- **`this` is a reference** everywhere: `this.x`, `return this;`, `&this` for the pointer. (Inside an
  enum's methods `this` is the value.)
- **Unused names and likely slips are errors**, not warnings: a local, parameter, lambda capture or
  private field nothing uses; `if (x = f())` without parentheses of its own; `if (x);`; an integer
  division stored in a `f64`; a function whose end can be reached without returning its value. A
  local without an initializer is zero, and reading it before anything is assigned is an error.
- **Explicit types.** `using ItemStackIndex = explicit u16;` is a type of its own with a u16's
  representation: it mixes with no other type without a cast, so an inventory index is never passed
  for a stack index, and `using PlaySound = explicit bool;` is a bool with a name at every call.
- **Number types say their size**: `i8` to `i64`, `u8` to `u64`, `f32`, `f64`. `nullptr` is the only
  null pointer: a literal `0` is not one.

### Less boilerplate

- **Structs build and compare themselves.** A struct's members take values in order
  (`Position(1, 2)`), also beside the constructors it declares, and a struct has `==` without writing
  it (unless a member is a pointer or a reference). A class keeps its default constructor beside its
  other constructors, and `!=` is never written: it is `!(a == b)`.
- **Flags.** `flags Usage : u8 { Damaged, Marked, Frozen };` is a set of named bits with `|`, `&`,
  `has`, `hasAny`, `set` and `clear`, which prints and shows in the debugger as its names
  (`Damaged | Frozen`): no enum of `1 << n` masks, and no integer converts to it by accident.
- **`super`** is a class's first base, with no `using super = Base;` in each class, and a declaration
  that exists in one configuration is `when (config::debug) Timer timer("update");`.
- **Enums with methods.** The values go in an inner block; the enum also has `count`,
  `values` (for iteration), `str()` and `fromStr()`, generated, or written by hand to replace them.

  ```cpp
  enum class Direction : u8
  {
    { North, East, South, West }
    bool isVertical() const { return this == North || this == South; }
    Direction opposite() const
    {
      switch (this) // no default
      {
        case North: return South;
        case East: return West;
        case South: return North;
        case West: return East;
      }
    }
  };

  int main()
  {
    for (Direction d : Direction::values)  // North true South, East false West, ...
      std::println(d, " ", d.isVertical(), " ", d.opposite());
    std::println(Direction::count, " ", Direction::fromStr("West").has_value());  // 4 true
    return 0;
  }
  ```
- **Typed unions.** `union enum` is an enum whose every value carries a value of its own
  type, without std::variant's templates: constructed from a value of one of its types, read with
  `p[Name]` (checked against the tag), switched on exhaustively, compared and copied as
  std::variant is.

  ```cpp
  union enum Property : u8
  {
    { {Integer, int}, {Double, double}, {Text, std::String} }
  };

  std::String describe(const Property& p)
  {
    switch (p)
    {
      case Property::Integer: return std::format("int {}", p[Property::Integer]);
      case Property::Double: return std::format("double {}", p[Property::Double]);
      case Property::Text: return std::format("text {}", p[Property::Text]);
    }
  }

  int main()
  {
    Property p = 5;                       // the alternative of an int: Integer
    std::println(describe(p));                 // int 5
    p[Property::Text] = std::String("hello");  // destroys the int, holds a String
    std::println(describe(p));                 // text hello
    return 0;
  }
  ```

  A `union enum class` (its tags in `U::Tag`) also makes a creator per alternative, `U::Name(...)`,
  which builds it from its value or its constructor's arguments; an alternative of type `void` carries
  no value. A member you write with a creator's signature replaces that one creator, and any other is an
  overload beside it: unlike C++, where one constructor of your own drops the implicit default
  constructor, nothing is dropped and nothing needs `= default` to come back. Any class keeps its
  implicit default constructor beside its other constructors the same way; `T() = delete;` removes it.

  ```cpp
  union enum class Action : u8
  {
    { {Stop, void}, {Move, int} }

    static Action Move(int left, int right) { return Action::Move(left - right); }  // an overload
  };

  Action stop = Action::Stop();         // the creators kpp makes
  Action move = Action::Move(3);
  Action turn = Action::Move(10, 4);    // yours, beside them
  ```
- **Reflection.** `for constexpr` over `members(T)` (or a typed union's
  `alternatives(U)`) writes code once for every member, which replaces the macros and the
  hand-written lists that save, load or show a class:

  ```cpp
  struct Settings
  {
    int width = 640;
    bool fullscreen = false;
  };

  template<typename T>
  std::String describe(const T& object)
  {
    std::String result;
    for constexpr (auto m : members(T))
      result << std::format("{}={} ", std::StringView(m.name), object.[m]);
    return result;
  }

  int main()
  {
    std::println(describe(Settings()));  // width=640 fullscreen=false
    return 0;
  }
  ```
  The same `for constexpr` iterates a list of types (`types<A, B, C>`) or of constants. There is no
  preprocessor: `config` constants with `if constexpr`, `assert`, and these loops replace macros.
- **No `typename` or `template` disambiguators**: the compiler knows what a dependent name
  is.

  ```cpp
  template<typename Container>
  Container::value_type first(const Container& container) { return container[0]; }

  int main()
  {
    std::Vector<int> numbers;
    numbers.push_back(7);
    std::println(first(numbers));  // 7
    return 0;
  }
  ```

### Tests

- **Tests in the language.** A `test` sits next to the code it tests, inside a class too
  (where it sees private members); `check` reports the expression, where it is and its operands'
  values, and goes on; `require` ends the test. Without `--test` tests cost nothing.

  ```cpp
  int square(int x) { return x * x; }

  test square
  {
    check(square(3) == 9);
    check(square(-2) == 4);
  }

  int main()
  {
    std::println(square(4));
    return 0;
  }
  ```
  `kpp --test` builds and runs them (`--filter TEXT`, `--list`, `--report FILE`).
- **Code coverage, built in.** `kpp --coverage` (every project's `coverage` configuration) records which
  statements ran, each condition's true and false and a `switch`'s missing default, and which tests ran each
  place; VS Code and Visual Studio show it in the source, and `kpp --coverage-export lcov` writes it for other
  tools ([docs/design.md](docs/design.md) 28).

The examples on this page, in [docs/differences-from-cpp.md](docs/differences-from-cpp.md) and in
[docs/primer.md](docs/primer.md) are built and run by the specification suite (`compiler/tests/spec/docs/`), so
they are what the compiler takes today.

### Existing code

- **C libraries.** `extern "C" import "header.h";` anywhere in the program imports a C
  header, its constants included. C++ libraries are used through a thin C wrapper or converted:
  kpp calls only C.

  ```cpp
  extern "C" import "math.h";

  int main()
  {
    std::println(sqrt(2.0));
    return 0;
  }
  ```
- **Converting C++.** The compiler's `--convert DIR` rewrites C++ sources as kpp: the includes go,
  macros are replaced by kpp's constructs or expanded, and the rest stays as it was; C sources
  convert with `--c-sources`, and a program's conversions for each platform merge into one tree whose
  differences `config::platform` chooses (`--convert-merge-platform`). The two games in [Status](#status)
  were converted so.

## Planned

### Decided, not built yet

- **One definition for const and non-const**: `both_const` writes a getter once for both
  constnesses (`both_const B* getB() both_const`), `class_const` a class once for both (an iterator
  and its const iterator). The details are not decided yet.
- **Named arguments**, passing only the defaults you change, by name; the syntax is not chosen yet.
- **A name's audience beyond its package and library**: `private(namespace)`, `private(Inserter::update, Belt)`
  where C++ code uses `friend` today, and audiences on class labels
  ([design 15](docs/design.md#15-visibility-who-sees-a-name)); `private(file)`, `private(package)`,
  `private(library)` and `private(class):` are built.
- **The library registry on kpp.net** ([docs/library-registry.md](docs/library-registry.md)): libraries
  released by their maintainers, and a project keeping a copy of each library it uses and changing it freely:
  `kpp diff` shows its changes, and `kpp update` carries them over to a newer release. kpp reads releases from a
  store in a directory today, the first ones ports of zlib and minizip
  ([kovarex/kpp-zlib](https://github.com/kovarex/kpp-zlib), [kovarex/kpp-minizip](https://github.com/kovarex/kpp-minizip));
  kpp.net's service ([kovarex/kpp-net](https://github.com/kovarex/kpp-net)) and `kpp add` are next.
- **A localisation library**, with its own tools, for text whose word order changes per language.
- **An official library for LED and RGB devices** that works on Linux too (for example through
  OpenRGB's SDK), so that a game lights keyboards and mice off Windows.

### Under consideration, not decided

- **kpp's own IDE** on top of the language server ([docs/editors.md](docs/editors.md)).

## License

kpp, its standard library and its official libraries are Apache-2.0 WITH LLVM-exception
([LICENSE](LICENSE)): use them freely, also commercially; programs you build with kpp carry no
obligation from it. Contributions come in under the same license ([CONTRIBUTING.md](CONTRIBUTING.md)).
