# kpp design

kpp is a C++-like language with a new compiler built around one idea: **no includes at the
deepest level of how the compiler works**, so that builds are orders of magnitude faster.
The original proposal's compilation model is [compilation/index.md](../compilation/index.md); its
language changes are in [readme.md](../readme.md), "The language", each with its state.

This file records decisions that have been made. When a decision changes, update it here. The rules
that differ from C++, for a reader who knows it, are in
[differences-from-cpp.md](differences-from-cpp.md).

## Decided

### 1. A native compiler, not a layer over Clang
- Our own front end (lexer, parser, name/type resolution, template instantiation, constexpr
  interpreter). LLVM is used only as the code generation backend.
- Rejected: Clang fork, or a build driver that generates C++20 modules / includes behind
  the scenes. Clang's declare-before-use, one-file-one-thread model cannot deliver the goal.

### 2. Compilation model
- **No `#include`, no forward declarations.** Every project symbol is visible everywhere.
  The project is a set of files (a "scope expansion path"), not an include graph.
  A class that is declared but never defined in the program (a C interface's handle type, a
  converted forward declaration) is an opaque class: a pointer to it is passed, stored, compared
  and cast like any pointer (a cast between it and another class pointer reinterprets, never
  adjusts), and only a use that needs its definition (an object of it, its size, arithmetic on such
  a pointer, a member of it) is an error (2026-10-31; spec classes/pointer_to_declared_only_class_is_opaque;
  a member, which was taken without one until 2026-11-29: spec
  classes/member_of_declared_only_class_is_an_error).
  An elaborated type specifier (`class Cache*`) names the class its lookup finds; where it finds
  none, it declares the class in the namespace around the declaration, as C++ does
  ([basic.scope.pdecl] 7), a declaration of the program like any other: `class Cache* getCache();`
  in one file and `Cache* getCache() { ... }` in another are one function, and Cache is opaque
  unless a file defines it. Its lookup sees the whole program, so a class declared after it or in
  another file is the one it names; in a function body it is the walk's, as before (2026-11-29;
  spec classes/elaborated_type_specifier_declares_the_class), and the class it declares where it
  finds none is opaque too, as C++'s is incomplete: `sizeof(struct Missing)` is an error (until
  2026-12-01 that class was an empty one, of size 1; spec
  classes/elaborated_type_specifier_naming_nothing_is_incomplete).
- **Order-independent.** Declaration order does not matter (except runtime static
  initialization order within a file). Circular dependencies that cannot be resolved
  (e.g. type A contains B by value and B contains A) are reported as errors.
  Globals built at startup are built in definition order within a file (a global's
  initializer may read, directly or through functions, the globals defined before it in its
  file); files go in the driver's order, the library first, and a program must not depend on
  that order across files (as C++ across translation units). A global the interpreter can evaluate
  is constant initialization, as in C++ ([basic.start.static] 2): whatever reads it, in any order, has
  its value (constant data; a reference to an object of static storage is that address; an object
  with vtable pointers, which no constant of the shared text can name, is built before every other
  startup function, its constructor being one the interpreter ran, spec
  language/constant_initialization_of_polymorphic_global). Every one is built, whether
  anything reads it or not (an initializer that registers something, as C++ runs it): globals
  of namespaces and static data members of classes that are no templates; a static member of
  a class template is built when an instance of it is used, and every one of an instance an
  explicit instantiation names (`template class LuaStruct<MapSettings>;`, as C++ instantiates
  all its members), built where the explicit instantiation is written, in the order of the
  members' definitions. A `thread_local` (a global, a
  static member or a local) is one object per thread, built by each thread at its first use
  (a local at its first pass), not at startup, and destroyed when the thread ends, the last built
  first, with the temporaries its initializer extended after it (2026-11-06: kpp_thread_atexit, on
  Windows a fiber-local slot's callback, elsewhere the C library's __cxa_thread_atexit; one built
  from constant data is built at first use too, so that its destruction is registered; spec
  language/thread_local_destroyed_at_thread_exit). The main thread's are destroyed as it ends,
  before the statics (on MSVC targets through the Visual C++ runtime's __tlregdtor, on ELF the C
  library's; windows-gnu keeps the fiber-local slot, whose callback runs after them).
  Objects of static storage are destroyed at the program's end as in C++ (kovarex, 2026-11-06;
  [basic.start.term]): when main returns or exit() is called, in the reverse order of the completion
  of their construction, atexit's functions in that one order. Each is registered where its
  construction completes (kpp_atexit, in the same function as the initialization: __cxa_atexit on
  ELF, atexit and a list on Windows), a function-local static when its declaration is first passed,
  an object of constant data that needs destroying at its place in the startup order, and it is
  never in read-only memory; the temporaries a static's initializer extended go after it. A
  destructor that lets an exception out ends the program through terminate. quick_exit, _Exit and
  abort destroy nothing. Specs language/globals_destroyed_at_exit,
  globals_destroyed_by_a_call_of_exit, destructor_of_a_global_that_throws_terminates.
- **One multithreaded compiler process** sharing one symbol table, instead of independent
  per-file processes:
  1. Index: parse all files in parallel, build the global symbol tree, record unresolved
     references, keep function bodies.
  2. Resolve: once everything is indexed, resolve references and types.
  3. Codegen: with sizes and the full tree known, generate code. No separate link step.
- **Each template instantiation is generated exactly once** (reuse / wait for the thread
  producing it / produce it).
- **Persistent compiler.** It stays running with the program model in memory, recompiles
  precisely what changed, and serves IDE queries.
- No macros and no preprocessor: build configuration is a set of typed `config` constants,
  and every use of macros is covered by the features in section 7.
  The parser guesses at no macro in kpp source either (2026-11-19): a name in capitals is a name, so a call
  statement ends with `;` whatever follows it (C++ source keeps the guesses: macro statements, specifiers).

- **Inlining across chunks** (decided 2026-10-28, to be done later): kpp hands clang the program
  in chunks (IR modules) compiled in parallel, and a non-template function's body is in one chunk
  only, so calls from other chunks cannot be inlined (up to 35% on small String methods,
  docs/stdlib-performance.md). The options were (1) ThinLTO at link time, (2) available_externally
  copies of small functions in every chunk that calls them, (3) grouping callers with callees into
  chunks, (4) kpp inlining trivial functions itself when it emits IR. kovarex: (1) or (4); (2)
  rejected, since the copies grow with the number of chunks. One chunk (`--modules 1`) remains the
  manual extreme for a release build.
- **Floating point is strict IEEE** (the game builds with /fp:strict for its determinism): kpp
  emits no fast-math flags and no `contract`, and the back end (clang, or LLVM's in kpp) compiles
  the modules with `-ffp-contract=off` for the baseline x86-64 target (no FMA), so no multiply-add is fused and
  every operation rounds as written.
- **The modules stay IR text, and kpp reads it itself** (decided 2026-12-02): the back end in kpp's process (a
  Windows debug build, [build.md](build.md)) has each module's text read by kpp's own reader of its IR
  (compiler/src/irreader.cpp), not by LLVM's parser: the parser's module, every value's list of uses in the same
  order, in under half the parser's time (the game's 32 debug modules: 9.2 s against 19.7 s, one thread). The reader
  makes the parser's calls of LLVM's API in the parser's order. What kpp does not write is an error that names it,
  and `KPP_IR_READER=llvm` reads that module with LLVM's parser; `KPP_IR_READER=check` reads each module both ways
  and fails where the two differ (CI's spec configuration debug-info runs so). Building the modules through LLVM's
  API instead of text was set aside: the text is what a module's object is kept by (its hash), what the compile
  server keeps per function, and what `KPP_BACKEND=clang` and `--via-cpp` take. kovarex: "I guess we can just make
  the change, as we are sure the changes will be positive, and wait for nightly measures". An LLVM upgrade checks
  the reader against the new parser before it lands. [compile-speed.md](compile-speed.md), "kpp's reader of its IR".

Expected limit: once headers and duplicate instantiations are gone, LLVM optimization
dominates release builds. The big wins are debug builds and incremental rebuilds; release
builds win less unless machine code is cached per function.

### 3. Simple templates
- Templates are for generic types and functions (`Vector<T>`, `max<T>`), not a
  metaprogramming language.
- Kept: type and value parameters, variadic parameters, full specialization,
  `if constexpr`, constraints written as plain conditions (`requires`-like).
- SFINAE stays, for C++ compatibility (kovarex, 2026-11-07, F's question: imported C++ libraries rely on
  it): a candidate whose substitution fails is removed, as C++ removes it. kpp's own code writes
  `requires`; `EnableIf` and `VoidT` stay in the library for imported or unconverted code.
- Dropped: template metaprogramming as computation, `typename` / `template` disambiguators.
- Compile-time computation is done with ordinary constexpr code run by an interpreter.
- Factorio survey: almost no SFINAE (2 `enable_if`, 1 `void_t`), but 593 full
  specializations, plus `if constexpr`, `requires` and variadics, so those stay.
- Constraints (2026-10-29): a requires clause is evaluated for a call's deduced arguments, its
  `!`, `&&`, `||` and parentheses over parts that are traits (`isIntegral<T>`), concepts, boolean
  variable templates (`hasBegin<C>`), requires-expressions (each requirement must type-check for
  the arguments) and any other constant expression (`N1 * D2 <= N2 * D1` over deduced constants).
  A part whose arguments do not form for the known arguments (`decltype(declval<T>().str())` for a
  T without str()) is false, as C++'s substitution failure is. A clause naming something not
  declared is a compile error, and so is a clause that cannot be evaluated once every argument is
  known: never a silent pass. While an argument is still dependent the clause waits.
  A constrained template parameter (`template<SmallInt T>`, `template<SameSize<int> T>`, a pack
  `template<Small... Ts>`) is its concept checked as a requires clause would be, `C<T, X...>`, each
  element of a pack (2026-11-05: it was parsed and never checked, so `template<SmallInt T> g(T)`
  took g(2.5)). Of two functions alike but for their constraints (the same parameters, template
  parameters taken by position) the more constrained is chosen, by C++'s subsumption
  ([temp.constr.order]): the constraints normalized through the concepts they name, an atom being an
  expression with the arguments it is evaluated for, so that the atoms a concept defines are the
  same wherever it is named while `requires integral<T>` written in two templates are two atoms;
  constraints neither of which subsumes the other leave the call ambiguous, an error (specs
  templates/more_constrained_overload_is_chosen, templates/constraints_that_neither_subsume_are_ambiguous;
  the first declared was taken until then). A class template's constrained parameter is checked
  where the specialization is named, one its argument does not satisfy a compile error
  (templates/class_template_constraint_is_checked; the game's InfiniteRectangle<ConvertibleToBool T>
  is given pointers, which satisfy it).
  A partial specialization's constrained template parameters are checked for the arguments it
  deduces: one whose constraints do not hold does not match, and of two with the same patterns the
  one whose constraints subsume the other's is taken (2026-11-06: they were never checked, and the
  first declared took every argument; templates/constrained_partial_specialization). A
  requires-expression's compound requirement checks its result's type-constraint (`{ t.size() } ->
  Integral` is Integral<decltype((t.size()))>) and a nested requirement (`requires sizeof(T) <= 2;`)
  must evaluate to true (2026-11-06: the first was skipped, the second only type-checked;
  templates/requires_compound_and_nested_requirements). A constrained placeholder parameter
  (`Integral auto x`) is its invented template parameter's type-constraint; a constant template
  parameter's (`template<Small auto V>`, a pack's too) is checked against the type of its argument,
  `Small<decltype(V)>` ([temp.param] 4), as a type parameter's against its own (2026-11-29, Unreal's
  UnifiedError; templates/constrained_auto_template_parameter); one anywhere else (a variable's, a
  result's) is an error until it is checked (templates/constrained_auto_parameter,
  templates/constrained_auto_variable_is_not_supported_yet). A type-constraint names a concept
  ([temp.param] 2, [expr.prim.req.compound] 1.3): one naming a variable template, a function or, in a
  compound requirement, a type is an error, as C++'s "expected concept name" (2026-12-01: such a
  parameter took every argument and such a requirement was false, silently, the library's
  ConvertibleTo being a variable template; templates/type_constraint_naming_no_concept_is_error); a
  template parameter's type name is a constant parameter of that type (`template<Mode M>`). The
  library's ConvertibleTo and EqualityComparable are concepts
  (library/convertible_to_and_equality_comparable_are_concepts), and so are its SameAs, DerivedFrom,
  Integral, SignedIntegral, UnsignedIntegral and FloatingPoint, defined as C++'s <concepts> defines them
  so that they subsume one another as there (2026-12-01, OpenTTD's `const std::integral auto&`;
  library/same_as_integral_and_the_other_core_concepts).
- Deduction from several arguments (2026-11-05): a template parameter that two arguments deduce
  gets the same type from each, else the template is no candidate ([temp.deduct.type] 2): `f(1,
  2.5)` of `template<class T> f(T, T)` takes another overload or has none. The first deduction stood
  until then and the other arguments converted to it (`larger(1, 2.5)` gave 2; spec
  templates/parameter_deduced_twice_must_agree).
- A call no candidate takes, a function template among them, is an error naming each candidate's
  reason (2026-11-10), as C++'s "no matching function": a template whose constraints the arguments
  it deduces do not satisfy, one whose signature does not form with them (SFINAE, above), a plain
  function an argument does not convert for: "no make takes (int32): with T = int32, its result
  type does not form (line 1)". It was codegen's "a call that did not resolve", or an error about
  what took the call's result ("a call to std::println with 2 arguments, which takes 1"). Only where
  every candidate's reason is sure (no pack, Text, C ellipsis, explicit template argument or
  argument of a type not known); a deduction conflict has its own error, above. Specs
  templates/call_whose_candidates_are_left_out_is_error and
  templates/call_whose_candidates_are_left_out_in_an_instance_is_error.
- A copy-initialization of a class from a value that nothing converts is an error (2026-11-10, as C++'s
  [dcl.init] 17.6.3): no constructor of the class takes it (as an lvalue or an rvalue), no conversion
  operator of its class gives one, it does not derive from the class. A variable's `Foo f = 7;`, an
  argument, a return value, `f = 8;` through the implicit operator=: "an int32 does not convert to
  Foo: no constructor of Foo takes one, and an aggregate takes its values in braces (Foo{...})", "a Bar
  does not convert to const Foo&: ...". An aggregate took a scalar as its first member's value until
  then (Foo{7}), and another class was codegen's error about something else ("a conversion from Bar
  to int32", "binding an unrelated class to a reference"). The literal 0 still converts to a
  constructor's pointer, and braces and parentheses still initialize an aggregate. A single plain
  candidate's call stays codegen's to convert, and its type is the function's result whatever its
  arguments, so a call around it picks by that: `std::println(take(t))` in an instance was codegen's
  "passing int32 where a pointer is expected" beside the argument's error. Specs
  classes/copy_initialization_nothing_converts_is_error, classes/unrelated_class_argument_is_error and
  templates/single_function_call_keeps_its_result_type.
- A class template or an alias template named with too few template arguments is an error, as too
  many was (2026-11-10, [temp.arg] 4): "Pair takes 2 template arguments, 1 given", "Def takes 1 to 2
  template arguments, 0 given", "Variadic takes at least 1 template argument, 0 given". A default
  written on another declaration of the template counts; a nested class template's count is its own
  parameters', not its enclosing template's. `Pair<int>` was codegen's "the layout of Pair<int32>:
  the member b has an unknown type". Spec templates/class_template_named_with_too_few_arguments_is_error.
  Template arguments for a class or an alias that is no template are an error too (2026-12-02): "Plain
  is not a template: it takes no template arguments, 1 given". No error said so: the name was a type
  of its own with the class's members, and a call of its member function named a function nothing
  defines, which clang refused in the IR (OpenTTD's `std::basic_string_view<char,
  CaseInsensitiveCharTraits>`, which the converter writes as `std::StringView<char, ...>`: StringView
  has no character traits). An alias's own name in its type is what is around the alias, as
  convertType has it (`using Option = Option<T>;`). Spec
  templates/template_arguments_for_a_class_that_is_no_template_is_error.
- A class template's default template arguments add up over its declarations in its scope, as in C++
  ([temp.param] 12; 2026-11-10): one written only on a declaration before the definition is taken
  where the class is named and where a partial specialization is matched, in terms of that
  declaration's parameters, whose names may be others (`class C = Less<K>` beside a definition naming
  them Key and Compare; Impl::templateDefaultHolder). It was not taken: `Def<char>` was codegen's "the
  member b has an unknown type". Spec templates/default_template_argument_on_a_forward_declaration.
- A type name nothing declares anywhere in a template is an error in the template's own walk, used
  or not, as in C++'s first phase (2026-11-10; a value's name already was). A name its parameters
  decide stays its instances': `typename T::Inner`, a member of a class a decltype names, a name in
  a class with a base its parameters decide. Until then only an instance said, and of its
  signature nothing: the call's type was unknown and codegen's error was about what took it. First
  for a function template's signature, then for the rest once the converter dropped cxxopts'
  stringstream_parser, whose std::StringStream (kpp's stdlib had none then) was the converted game's one
  such name, in a template nothing instantiated (C, 6457ebe19). Specs
  templates/undeclared_type_in_a_template_signature_is_error and
  templates/undeclared_type_in_a_template_body_is_error.
- Partial specializations (2026-11-05): an array type is a template argument (`Kind<int[3]>`,
  `Kind<T[N]>`, `Kind<T[]>`, `Kind<T[N][M]>`; `Take<table[2]>` stays an index for a constant
  parameter, as `Frac<gcd(N, M)>` stays a call), so a partial specialization on arrays matches
  them, the more specialized of `T[N]` and `T[N][M]` taken (templates/array_types_as_template_arguments;
  the parser read `T[N]` there as an index and `Kind<int[3]>` silently took the primary). Two
  partial specializations that both match and neither more specialized than the other are
  ambiguous, a compile error where the type is named (templates/ambiguous_partial_specializations_are_error;
  the first declared was taken).
- A template argument that reads both as a function type and as a call (`Holder<std::size(values)>`;
  the parser keeps both, as it cannot tell a function from a type) is the call where a name of the
  type reading is no type (a function, a variable, an enumerator, a constant parameter), as in C++
  ([temp.arg] 2 prefers the type only where both readings are valid): the walk checks it as the
  expression it is, its names resolved and typed (2026-12-02). Until then no walk took it, and
  `std::size` of a function's local array, which its reference parameter refers to and reads
  nothing of, made no constant (OpenTTD's `std::array<Height, std::size(curve_maps)>`). Spec
  templates/template_argument_call_given_a_local_array_is_a_constant.
- An argument the compiler cannot evaluate (2026-11-30): a class template with specializations named
  with a value argument that is no constant the compiler could evaluate (a C function's result;
  Unreal's `__is_pod` until kpp had std::isPod) names none of its classes, since which one the argument
  picks is not known. That is an error naming the argument where the name is written (a type, a
  qualifier, an alias of the member a class's instance gives) and the code generator's where it needs
  such a type (templates/argument_no_constant_picks_no_specialization_is_error). Until then the
  primary template was taken, silently: Unreal's TCallTraits passed a small class that is no POD by
  value.
- Class-type template parameters (2026-11-06, C++20 [temp.param] 6): `template<Fixed F>` takes a
  constant of the class, a named constexpr object or a brace list (`scaled<Fixed{3, 14}>()`, which
  the parser reads as an expression there). The argument is the object's value, its parts (bases,
  then data members) each an integer, bool, char or enumeration value or an object of such parts
  (TypeTable::objectValue, printed `Fixed{3, 14}`): arguments of equal parts are one instance. In
  the template the parameter is a constant lvalue of that value, one object per value (codegen's
  linkonce_odr `template.object.Fixed{3, 14}`, so `&F` is the same in every instance given it); the
  evaluator reads it as the object. A part of a floating, pointer or reference type gives no
  argument yet (an error at the use). Spec templates/class_type_template_argument, clang's output.
- Variable templates (2026-11-02): a use is the instance's value, the initializer evaluated for
  the use's arguments. Its object (`&hasBegin<C>`, a reference or a Text piece bound to it) is a
  constant global per argument list holding that value; a builtin trait (`isSame<A, B>`) has none,
  and a reference binds a temporary. One that is not a const value has its own object per argument
  list (2026-11-06; one global named by the template alone read `hasBegin<Vector<int>>` as false);
  one whose initializer is no constant, built at startup, is a compile error so far.
- Instantiation depth (implementation limit, 2026-10-28, open to change by kovarex): a function
  instantiation requested through a chain of more than 64 instantiations, each asked for by the
  previous one's body, is an error naming the last two. Without a limit, a template that
  instantiates itself with ever larger arguments never stops, and every step costs more because
  the names grow (the first case, from a wrong deduction, ran for over ten minutes). C++ allows
  1024 nested instantiations, but counts fewer of them (a function body's calls are instantiated
  later, not nested); kpp counts every link of the chain, and the whole Factorio source needs 12.
  Templates as computation are dropped (above), so deep recursion is not expected. The checker's
  instantiations nest as deep (Walker::maxInstantiationDepth; 16 until 2026-12-01, which left element
  15 and on of a Tuple without a type, `std::get<I>` being a chain of I + 2 instances).

### 4. Our own standard library
- No C++ std. A smaller, saner library written in kpp: one UTF-8 `String` with small-string
  optimization (no traits/char-type/allocator template parameters; allocators passed at
  runtime), Vector, SmallVector, HashMap, Optional, Span, UniquePtr, Function, formatting,
  sorting, file/OS wrappers. No iostreams.
- Factorio's in-house containers (FlatMap, SmallVector, TinyVector, IntrusiveList...) are
  the starting point.
- `strong_ordering` is what `a <=> b` yields (std::strong_ordering, weak_ordering and
  partial_ordering all convert to it), compared with 0 as in C++. The comparison rewrites of
  C++20 hold: a class with `operator<=>` has `<`, `>`, `<=` and `>=`; a defaulted one orders by
  its bases and members in turn and gives `==`; `a != b` is `!(a == b)` for every class.
  (Done 2026-10-25.)
- The library's literal suffixes are C++'s, with no using-directive: `"text"sv` is a std::StringView and `"text"s` a
  std::String (`L"text"sv` a std::WStringView, `L"text"s` a std::WString), the parser's call of `std::operator""sv`
  or `std::operator""s` with the literal and its length, its zeros counted (core/StringView.kpp, String.kpp,
  WStringView.kpp, WString.kpp). C++ finds them only after
  `using namespace std::literals;`; kpp has no using-directive for a library (section 16), and converted code keeps
  C++'s `"text"sv` (OpenTTD's 175). Any other suffix not starting with `_` is an error, as in C++, where no literal
  operator has it, and so is a program's literal operator of one ([over.literal] 8: C++ reserves them for the
  library); a program's own keep `_` (`operator""_km`). Until 2026-12-01 the lexer kept such a suffix in the
  literal's token and everything after it read the literal without it, so `"text"sv` was the chars' array,
  silently: `f("abc"sv)` called f(const char*) over f(std::StringView), `chars == "abc"s` compared addresses,
  `"a\0b"sv` was one char long, and `"text"xyz` compiled. Specs language/string_literal_sv_suffix_is_a_string_view,
  language/string_literal_s_suffix_is_a_string, language/string_literal_unknown_suffix_is_error,
  language/literal_operator_suffix_without_underscore_is_error.
- `a != b` is only ever `!(a == b)`: declaring an `operator!=` that returns bool is an error, a member or
  a free function, written, defaulted or a template (kovarex, 2026-11-09: it stops people and machines
  from writing bloat by habit; a written one can only repeat `==` or disagree with it). The converter
  drops the game's, the stdlib and libraries lose theirs, then the checker refuses them (built: Walker::
  checkNotEqualOperator, once per function as written, at a member's declaration in its class or a free
  one's and a friend's definition, "operator!= returning bool is not declared in kpp: write only ==;
  a != b is !(a == b)"; spec kpp/operator_not_equal_returning_bool_is_error, a class template's member
  too). An `operator!=` returning another type stays allowed
  (kovarex, 2026-11-09): a SIMD mask or an expression object, where C++'s rewrite does not apply; the
  converted game has six, in src/Util/SSE.hpp (float32x4, float64x2 and int32x4 give their mask).
  The converter's step (C, 2026-11-09; ProgramPasses.inl's withNotEqualsDropped, on each output file after the
  out-of-line bodies join their declarations): a bool `operator!=` goes where it is provably the negation of its
  scope's `==` of the same parameters: `= default`; `!(*this == p)`, `!(p1 == p2)`, `!operator==(...)`; a body
  `x != y || ...` (or `|` between parenthesized terms) whose `==` is `x == y && ...` over the same pairs; or each
  data member's term beside a defaulted `==` in a class without bases and arrays. With no `==` of its parameters it
  becomes that `==`, its body negated (`x != y || ...` as `x == y && ...`, `!x` as `x`, anything else `!(...)`).
  Kept, each a TODO line in CONVERSION.md: virtual ones (ModSetting and its five settings, whose chain spans
  files), a body of more than one return (asserts, early returns), one with no body in its output file, an `==`
  written through `!=`. A declaration whose definition is in another output file (Unreal's headers and sources, in
  Public/ and Private/: ConfigCacheIni's FConfigSection and FConfigFile) goes with that definition where it returns
  `!(C::operator==(p))`, `!operator==(p)`, `!this->operator==(p)` or `!(*this == p)` and the class declares that
  `==`, the program having one of each (NotEqualsAcross, 2026-11-29); any other such pair is kept, never made the
  `==` in one file alone. In the game (from C:\Factorio 4c178a5b915): 170 dropped (21 defaulted, 54 negations, 95
  by their terms), 42 made the `==`, 18 kept for review besides SSE's six. Its IR before and after: every function
  only before is an `operator!=` (and one `==` instance now inlined everywhere), every one only after an
  `operator==`, and no call reaches another function than the `==` of a dropped `!=` (24 differ by that `==`
  inlined). tests\convert_notequal checks each form against C++'s output, and that kpp refuses the ones kept. The 18 are hand edits of the C++ it
  reads (programs/factorio/overrides/source-edits.txt, C, 2026-11-09): ModSetting's `==`, written
  `!(*this != other)`, is virtual and the chain's five overrides are `==` (`super::operator==(other) && ...`);
  ModSettingsTemplate's and LogisticSections' `==`, written through their `!=`, take its body with each result
  negated; GapFiller's iterator equals its end (its three results negated, integers); TechnologyReference's,
  EditorTool's, CompactDeque's iterator's, IDWithCount's and ImmutableString's `!=` were their `==` negated
  (the same asserts) and go; InputAction's and EditorAction's two empty-action checks become `==`. Seven more that
  the converter neither dropped nor listed (D, 2026-11-09): SHA1Digest's free `!=`, written `!operator == (lhs, rhs)`,
  and the hand-written ports' (glm's vec2, vec3, vec4 and mat4, CComPtr's) were their `==` negated and go, and the
  tests' CreatableEntityTypeIterator's iterator, with no `==`, takes one. The game then has no `operator!=` returning bool.
- Structured bindings are tuple-like through the library's `TupleSize` and `get` (std::tuple_size,
  std::get), as in C++: when `TupleSize<E>` has a member named `value` (a full or partial
  specialization for E; the primary `TupleSize` is empty), `auto [a, b] = e` names exactly
  `value` names, and binding i names a hidden `auto&& a = get<i>(e)`. That is `e.get<i>()` when E
  has a member function template `get` whose first template parameter is a constant, else a `get`
  of the global scope or of E's namespace (argument-dependent lookup), never a member or local
  named `get` where the binding is written. Any other object (an array, a class without
  `TupleSize<E>::value`) binds its elements or data members in order, as before. Two
  simplifications against C++: e is passed to get as an lvalue (C++ passes an xvalue when the
  hidden object is no reference, to pick a `get(E&&)`; the library's get takes `E&` and
  `const E&`, which name the same element), and a binding's type is what get gives without its
  reference, which is also what decltype(a) gives (C++ takes it from std::tuple_element<i,
  E>::type, which the library need not declare; the two agree whenever get returns the element
  by reference). A get that returns a value gives the binding that value, which lives as long as
  the binding. A count other than `value`, or a `value` that is no constant, is an error.
  (2026-10-29: specs language/structured_binding_tuple_protocol, _tuple_forms and
  _tuple_size_mismatch.) The hidden object of `auto [a, b, c] = arr;` (no ref-qualifier) given an
  array is an array of its type, cv from the declaration, each element copied from arr's (by its
  copy constructor; moved from an xvalue), as C++ has it ([dcl.struct.bind] 1), where an `auto`
  variable's type decays to a pointer; a range-for's `auto [u, w]` over arrays copies each element
  alike (2026-11-05, from B: it was a decayed pointer, which codegen refused; spec
  language/structured_binding_copies_array).
- Each library type that a std type converts to keeps the guarantees the C++ standard gives that
  type (iterator, pointer and reference invalidation, complexity, the meaning of return values),
  since converted code relies on them. A faster type that breaks one is a separate, explicitly
  named type (FastMap next to Map). The rules are written out, self-contained, in docs/stdlib/
  (the specification); docs/stdlib-conformance.md lists where the code does not meet it yet.
  (kovarex 2026-10-28.)
- FastMap's and FastSet's entries move without throwing: an entry whose move constructor may throw
  is a compile error (a static_assert in BTree), since a move that threw while entries shift would
  leave the tree with a hole and its keys out of order, past repair (K, 2026-11-09, from the
  coordinator's go-ahead; spec library/fastmap_entry_that_may_throw_when_moved_is_error,
  docs/stdlib/fastmap.md). Map and Set take any entry.
- Containers move elements as the C++ ones do: when Vector grows or shifts, HashMap rehashes or
  stableSort merges, each element is move-constructed at its new place and the old one destroyed
  (`relocate` in Utility.kpp), so a type that keeps its own address can fix it in its move
  constructor. For types whose moves are plain copies clang turns this back into memcpy.
  (kovarex 2026-10-28; Vector used to copy bytes without calling constructors, which cost
  10-17% on growing a Vector<String>, docs/stdlib-performance.md.)
- The game's 2D `Vector` class is `Vector2D` in the conversion, since `Vector` is the library's
  std::vector (decided 2026-10-25; the converter renames the identifier).
- Sizes are unsigned (kovarex 2026-11-01: "all the sizes should be unsigned not signed"): every
  size, count, capacity, length, index and position is a `ContainerSize` (stdlib/core/Sizes.kpp).
  Differences, offsets and comparison results stay signed. npos is the largest size; past the
  limit a container throws LengthError (docs/stdlib-conformance.md, "Sizes are unsigned").
- **Container sizes are u64** (decided 2026-11-01; section 13, "The size width", has the
  measurement): `ContainerSize` is `u64`, with no switch, so there is one String, one Vector and so
  on. kovarex's rule: "If it doesn't make a difference, it would be more practical to just have one
  String/Vector etc". H measured u64 against u32 on the game: release 0.983x on the 45 menu maps
  and 0.994x on the unit tests, debug 1.001x and 1.005x, the exe +1.3%, peak commit +6 MB, CRCs
  9,501/9,501 with 0 mismatches against C++ Release. The u32 width and its
  `kpp --config sizeBits` switch were removed (the option is now an error). String is 32 bytes,
  Vector 24.
- `<regex>` is the library's Regex (2026-12-02; docs/stdlib/regex.md): ECMAScript's grammar alone, over bytes in the C
  locale, matched as ECMAScript's backtracking is, on a stack of its own in the heap. It was left out until a second
  program needed it (cxxopts' five fixed patterns stay hand-written matchers in the game's conversion), and OpenTTD is
  that program (its intro game's sign commands, a text file's Markdown links). The other grammars (basic, extended,
  awk, grep, egrep) are not declared, so a program that names one does not compile; groups and lookaheads nest at most
  250 deep (error_space), which keeps the parser's recursion within a 1 MB stack. Specs library/regex_*.

### 5. Interop: C only
- Import C headers / C ABI (OS APIs, SDL, Lua, zlib, openssl, curl...).
- C++ libraries (glm, imgui, tracy, re2, Steam SDK...) get a thin C wrapper or a port.
- Mechanism (decided 2026-10-23): `extern "C" import "header.h";` anywhere in the program. The
  compiler collects all imports, runs clang's preprocessor over them once (cached by content hash
  under `%TEMP%\kpp-imports`), parses the result in C mode as one more file of the program and
  turns object-like macros that look like constants (`EOF`, `MAX_PATH`, `HEAP_ZERO_MEMORY`) into
  `const auto` declarations. Function-like macros are not imported. Inline functions in headers are
  declared, not compiled: the library provides them (the link line adds
  `legacy_stdio_definitions` for the UCRT's inline printf/scanf family). `--cinclude DIR` adds
  include directories for the imports.
- **Macros for the import (kovarex, 2026-11-21, option A for Unreal Engine).** `extern "C" define NAME;` and
  `extern "C" define NAME = value;`, anywhere in the program, are macros the imported headers are preprocessed
  with, before every header, as a C compiler's `-D` (Unreal Engine builds with UNICODE, which makes windows.h's
  TCHAR wchar_t, UE's own). They are the whole program's, as its imports are: one name given two values is an
  error naming both. A value's macro becomes the import's constant like any header's (specs interop/c_import_define,
  c_import_define_two_values_is_error).
  The converter writes a C++ source's Windows version, its `#define` of NTDDI_VERSION, _WIN32_WINNT, WINVER,
  _WIN32_WINDOWS or _WIN32_IE (OpenTTD's stdafx.h defines the first two before it includes windows.h), as such a macro,
  `extern "C" define _WIN32_WINNT = 0x0601;`: the headers then declare what that version has, as for the C++ build.
  Until 2026-12-05 it was a constant of the program, "'_WIN32_WINNT' is declared here and in the imported C headers",
  and the import had the headers' default version (cppinput windows_version_macros_configure_the_import).
- **A program's name that a C header has too.** Still one name of the program, an error, unless the two are one
  entity: two names of one type (`typedef wchar_t TCHAR;` beside windows.h's TCHAR under UNICODE), or a constant
  written alike, where a header's macro constant of an int's value, which the import writes `const int TRUE = 1;`,
  is spelled as the program's `const auto TRUE = 1;` (UE's AllowWindowsPlatformTypes.h, converted); of another
  value it stays an error (specs interop/c_import_constant_written_alike, c_import_define_unicode_typedef_alike,
  c_import_constant_of_another_value_is_error).
- **A header's macro of a name the headers declare (2026-11-30).** A header that declares a type or a
  function and then makes its name a macro of another one of the same kind (the Windows SDK's tlhelp32.h
  under UNICODE: the ANSI PROCESSENTRY32 and Process32First, then `#define PROCESSENTRY32 PROCESSENTRY32W`
  and `#define Process32First Process32FirstW`; MinGW-w64's intrin.h: `_rotl64` declared, then `#define
  _rotl64 __rolq`) means in the program what C code after the header reads: PROCESSENTRY32 is
  PROCESSENTRY32W, Process32First is Process32FirstW. The headers' own uses of the name, all before the
  macro, keep what they were written with: the import renames them `NAME__before_its_macro`, a function's
  declaration keeping its C symbol through an asm label (macOS's with its `_`), and gives NAME the macro's
  meaning, a typedef of the type or a constant of the function, as other macros of a function are
  (`const auto _rotl64 = __rolq;`). Such a constant is no C symbol: it is named `kpp.macro.NAME`, beside
  the header's function of NAME that a C library defines. A macro of an enumerator's name stays a
  constant of its value. Until then the import kept the header's declaration of NAME and dropped the
  macro: a program's PROCESSENTRY32 was the ANSI struct and its Process32First the ANSI function, which it
  called without an error, a silent wrong answer (Unreal Engine's Core, whose Windows::PROCESSENTRY32 is
  PROCESSENTRY32W: FProcEnumInfo's constructor matched no declaration). Spec
  interop/c_macro_renaming_a_name_the_header_declares.
- **A macro constant's body and its type (2026-11-30).** A body that compares (`==`, `!=`, `<`, `>`, `<=`, `>=`),
  chooses (`?:`) or takes a remainder (`%`) is a constant too, as one of other arithmetic is (winbase.h's `#define
  PROC_THREAD_ATTRIBUTE_HANDLE_LIST ProcThreadAttributeValue (ProcThreadAttributeHandleList, FALSE, TRUE, FALSE)`, which
  chooses by `(Thread != FALSE) ? PROC_THREAD_ATTRIBUTE_THREAD : 0`, was none: Unreal's "'PROC_THREAD_ATTRIBUTE_HANDLE_LIST'
  is not declared"); one with an assignment's `=` never is. Its type is C's: the value of a comparison or a logical
  operator (`(A <= B)`, `(A && B)`, `!A`, as all of the body) is an int, where kpp's operators make a bool; a body that is
  one string literal (`"text"`, `L"text"`, in parentheses or not) is a string, and one with a string literal inside a
  sizeof a number of sizeof's type: ktmtypes.h's `(sizeof (L"\\Enlistment\\") + (38 * sizeof (WCHAR)))` was a
  `const wchar_t*` of the number's value, with no error, and printing one crashed (a silent wrong answer); wininet.h's
  `(INTERNET_MAX_SCHEME_LENGTH + sizeof("://") + INTERNET_MAX_PATH_LENGTH)` was none. String literals beside each other in
  a body, and the names of macros whose body is such literals (glibc's `#define PRId64 __PRI64_PREFIX "d"` with `#define
  __PRI64_PREFIX "l"`, wincrypt.h's `CERT_GROUP_POLICY_SYSTEM_STORE_REGPATH L"\\EFS"`), are the one literal C reads: such
  a body was a `const char*` without its value, so PRId64 printed as an empty string (a silent wrong answer), and literals
  alone beside each other made no constant. A literal beside anything else (a number's macro, a literal of the other
  width) makes no constant, so a use of the name is an error. A choice's or a comma expression's type is that of the
  operands that give its value (`c ? a : b`'s second and third, a comma's last one): kpp's type of it, whatever the
  condition's, or C's int where they compare. A list, values with commas between them outside parentheses (d3d9types.h's
  `#define D3DSINCOSCONST1 -1.5500992e-006f, ...`, which C code writes in braces), is no expression and no constant (its
  declaration was a parse error, ignored). A body with a function-like macro, which clang expands in the import's own
  file, is no constant where its value is the place of its use (`__LINE__`, `__FILE__`, `__COUNTER__`: OpenCL's
  CL_PROGRAM_STRING_DEBUG_INFO, a `STRINGIFY(__LINE__)`), as kpp has no use of a macro to expand it at: the import
  expands each such body twice, on other lines of another file, and keeps the ones that come out the same. Such a body
  was a constant of that file's line or count, a silent wrong answer. Specs interop/c_macro_constant_with_a_comparison,
  c_macro_constant_with_a_string_in_sizeof, c_macro_string_concatenation,
  c_macro_constant_of_a_choice_or_a_comma_expression, c_macro_of_a_list_is_error, c_macro_of_the_place_of_its_use_is_error.
- **A character literal in a macro constant's body (2026-12-02)** is a number, C's int: winsock2.h's `#define FIONREAD
  _IOR('f',127,u_long)`, which clang expands to `(0x40000000|(((long)sizeof(u_long)&0x7f)<<16)|(('f')<<8)|(127))`. Its
  letter was read as a name no header declares, so FIONREAD and FIONBIO were no constants (Unreal's Sockets: "'FIONREAD' is
  not declared"). One of two to four characters is the int C compilers make of it, as in kpp (wingdi.h's `#define
  LCS_SIGNATURE 'PSOC'`, 0x50534F43). Spec interop/c_macro_with_a_character_literal.
- **setjmp (2026-12-02).** A call of an imported setjmp, _setjmp, __sigsetjmp (glibc's sigsetjmp), _setjmpex,
  _setjmp3, savectx, qsetjmp, vfork or getcontext returns twice, and its declaration says so to LLVM (`returns_twice`,
  as clang marks those names): after a longjmp the caller resumes at the call, so LLVM gives no stack slot of a value
  live across it to another value and makes no tail call after it. Until then the calls were plain ones (nothing in
  kpp's programs called one; OpenTTD's libpng errors do). glibc's setjmp is a macro of _setjmp, which saves no signal
  mask; kpp's `setjmp` is glibc's function of that name, which saves it as sigsetjmp(env, 1) does, and longjmp then
  restores it: write `_setjmp` for C's. GCC's returns_twice attribute makes a C function one whatever its name, as
  clang reads it (MinGW-w64's `int __attribute__ ((__nothrow__,__returns_twice__)) _setjmp(jmp_buf, void *)`, which
  the UCRT's setjmp.h names __intrinsic_setjmpex; glibc's __sigsetjmp_cancel, an asm label of __sigsetjmp, for GCC 11
  and later). Until 2026-12-05 the C import dropped the attribute with the others it does not read, and a release
  build of a call of glibc's _setjmp under another name kept other values than C's after the longjmp (spec
  interop/c_gcc_returns_twice_attribute: "kept 11438" for 2028). On Windows a setjmp takes its caller's frame, which
  longjmp unwinds to, as a hidden second argument: a call of a C function of one parameter that returns twice (MSVC's
  `int _setjmp(jmp_buf)`, which setjmp.h's `#define setjmp _setjmp` names) passes it, x64's frame address, as clang
  does (EmitMSVCRTSetJmp); one of two parameters takes it as the program gives it (MinGW-w64's `_setjmp(jmp_buf, void
  *)`); any other is an error, and so is the address of one of one parameter, through which a call would pass no
  frame. The import declares MinGW-w64's setjmp, a macro of that call (`#define setjmp(BUF) _setjmp((BUF),
  __builtin_frame_address (0))`, its _setjmp the UCRT's __intrinsic_setjmpex; setjmpex.h's setjmp and setjmpex alike),
  as the function it calls, of one parameter: `int setjmp(jmp_buf) __asm__("__intrinsic_setjmpex")`, whose call passes
  the frame as the macro does. Any other form of the macro (a NULL frame, without SEH) leaves setjmp undeclared. A
  macro of such a function (`#define setjmp _setjmp`, the constant `const auto setjmp = _setjmp;`) is a call of the
  function itself, as C's preprocessor makes it, never one through the constant's pointer, which would be a plain
  call. Until 2026-12-05 a call of one on Windows was an error and MinGW-w64's setjmp was not declared (OpenTTD's
  Windows crash log and its libpng errors). Specs interop/setjmp_returns_twice, c_setjmp_returns_twice,
  c_gcc_returns_twice_attribute, setjmp_on_windows_passes_the_frame.
- **Converted code imports once per library (kovarex, 2026-11-02).** An import is the whole program's
  wherever it is written, so the converter writes no import into a converted file: each library's
  (each converted root's) C headers are imported once, in its `c-imports.kpp` (src/c-imports.kpp for
  the game), in the include order of its files, not sorted (a Windows header may need another
  before it: dbghelp.h and psapi.h need windows.h). stdlib.h, string.h and stdio.h, which C++'s
  standard headers bring in, are imported only where a file uses a name of theirs without including
  them, the names in a comment. The tree imported string.h 827 times, stdlib.h 800, stdio.h 778 and
  stdint.h 400, 3,378 imports in all; it now has 225 in 17 files. Hand-written files keep their own
  (a binding's import is part of it).
- C constructs accepted for this: unions (one block of storage, every member at offset 0),
  anonymous struct/union members, `typedef struct { ... } Name;`, `(void)` parameter lists,
  MSVC's `__intN`, calling conventions and `__declspec`. Imported declarations never appear in
  parse statistics or diagnostics unless `--errors` is given.
- A C header's name that is a C++ keyword, or kpp's `when` (Xlib's Visual and XVisualInfo `int class;`, its
  XColormapEvent's `int new;`, libdrm's drm_buf_map's `void *virtual;`), is imported as the name with a `_` after
  it, the converter's spelling of a C file's names (trio's `class_`, curl's `new_`), so that converted and written
  code read `vinfo->class_`. Until 2026-12-01 the keyword ended the member's declaration, and the import could not
  read the struct (spec interop/c_names_that_are_cpp_keywords; SDL3's X11 driver). A function or a variable of such
  a name would link by the new name too: no import has one.
- A header's macro of a reserved name (`__` first), an implementation's internal, is no constant of the import, but
  one of a plain number (`__LONG_LONG_MAX__`, `__FLT_MAX__`) and one that names another macro, which is a constant
  where that one is (glibc's bits/endian.h `#define __BYTE_ORDER __LITTLE_ENDIAN`, whose value endian.h's BYTE_ORDER
  and SDL_endian.h's SDL_BYTEORDER name). Until 2026-12-01 such a name was none, nor were the macros that name it
  ("'__BYTE_ORDER' is not declared" in SDL3's X11 code; spec interop/c_internal_macro_naming_another_is_a_constant).
  A system header's macro that is a call (glibc's `#define SIGRTMIN (__libc_current_sigrtmin ())`, whose value C
  takes at each use) or a member's path (linux/input.h's `#define input_event_sec time.tv_sec`) is no constant: a
  converted C library has it written out where its code names it.
- A header's macro that casts an integer to void* (glibc's sys/mman.h `#define MAP_FAILED ((void *) -1)`, which mmap
  returns on an error, and dlfcn.h's RTLD_DEFAULT and RTLD_NEXT) is a void* constant of the value C's cast makes (all
  ones for -1); stddef.h's NULL, `((void *)0)`, is none (kpp writes nullptr). Until 2026-12-02 such a macro was a
  constant only in an import that took `void` for a function's name, as libpng's `extern void ( png_set_sig_bytes)
  (...)` made the game's, NULL among them, and libbacktrace's mmap.c was "'MAP_FAILED' is not declared" (spec
  interop/c_macro_casts_to_void_pointers).
- So is a header's macro that casts an integer to a function pointer type it writes out (macOS's sys/signal.h `#define
  SIG_IGN (void (*)(int))1`, SIG_DFL and SIG_ERR, where glibc's cast through its typedef __sighandler_t): a constant of
  that type and the value C's cast makes. Until 2026-12-05 none was a constant, the type's `void (` read as a call and
  `void` as no type: "'SIG_IGN' is not declared" in OpenTTD's macOS osx_main.cpp (spec
  interop/c_macro_casts_to_function_pointers).
- A header's macro of NULL (winhttp.h's `#define WINHTTP_NO_REFERER NULL`, which its functions take for a pointer
  parameter not given) is a null pointer constant, `const auto NAME = nullptr;`, as the converter writes NULL itself: it
  converts to every pointer type, and a macro of it is one too. Until 2026-12-05 none was a constant, "'WINHTTP_NO_REFERER'
  is not declared", 8 of them in OpenTTD's Windows HTTP code (spec interop/c_macro_of_null_is_a_null_pointer).
- MS C's anonymous member of a named struct type (`MONITORINFO;` inside winuser.h's
  MONITORINFOEXW, whose C++ version derives from it): as a struct's first data member it becomes a
  base at offset 0, as C++ has it, so the layout is C's and its members are the struct's; anywhere
  else it is a member with a name of its own (the layout stays right; its members by their names
  are an error). (2026-10-29, spec interop/c_anonymous_member_of_named_type.)
- `#pragma pack` in an imported header lays its structs and unions out as the C compiler does, every
  form of MSVC's and clang's (`pack(n)`, `pack()`, `push`, `pop`, labels, `show`, `_Pragma`): the import
  gives each definition under a packing `__kpp_pack(n)` after `struct` (applyPragmaPack, in the cached
  import), and a member's alignment is at most n. A required alignment (`__declspec(align)`, an SSE
  vector, or a class holding one) stays on MSVC's layout and gives way to n on Itanium's (clang's two
  layout builders: CONTEXT stays 16-aligned under the SDK's pack(8)). A form not understood, and a
  pragma that lays structs out another way (`ms_struct`, `align`, `options`), is an error; so are bit
  fields under a packing that matters off Windows (not done). Until 2026-11-06 the pragma lines were
  skipped without a word: MINIDUMP_EXCEPTION_INFORMATION was 24 bytes where C has 16 (thread F's PDB
  comparison; specs interop/c_pragma_*).
- GCC's `packed` and `aligned` attributes (`__attribute__((packed))`, `__attribute__((__aligned__(16)))`, a bare
  `aligned`: 16, clang's on x86-64 and arm64), in an imported header and in kpp code alike (the converter writes C's),
  belong where GCC and clang put them (2026-11-30, checked against clang 19 case by case):
  - after `struct` or `union`, or after the closing brace: the class's. A packed class's data members have
    alignment 1, an aligned struct or an SSE vector too, but for an alignment written on the member itself, which it
    keeps; the class's own alignment rounds its size up (`struct { char c; int i; } __attribute__((packed,
    aligned(2)))` is 6 bytes). An attribute after a class's name is an error, as in C and C++. In Windows' MSVC
    dialect a member the attribute packs keeps its type's required alignment as well (an aligned struct's or
    union's, an SSE vector's, an array of them), as clang lays it out there (MicrosoftRecordLayoutBuilder), and as
    `#pragma pack` does there; windows-gnu's layout is GCC's. A `[[packed]]` class's members have 1 on every target.
    Until 2026-12-03 the MSVC dialect packed such a member to 1 too: `struct { char kind; struct { char c; }
    __attribute__((aligned(16))) inner; } __attribute__((packed))` was 17 bytes where clang's is 32 (Windows' CI);
  - after a declarator's name or its array's bounds, that declarator's alone (`int a __attribute__((aligned(16))), b;`
    aligns a, stb_image's `short data[64] __attribute__((aligned(16)));` data). Until 2026-12-01 only an imported
    header took one after the bounds: SDL3's SDL_stb.c on Linux was "expected ';' after declaration", in the C the
    converter reads and in kpp code (spec classes/gcc_aligned_attribute_after_array_bounds);
  - before the keyword or the type, each declarator's of the declaration: packed there packs a data member (alignment
    1, the others keep theirs; in the MSVC dialect its type's required alignment, as above), and does nothing to a
    variable, as GCC has it.
  A union is as large as its largest member and has their largest alignment, a packed member's being 1; a packed
  union keeps the alignments written on its members (and, in the MSVC dialect, its members' required alignments);
  the union's own alignment (`union alignas(16) U`, an aligned attribute) is its storage's too, so an array of them
  has sizeof as its stride, as a `[[packed]]` class with an alignas has. What kpp has no layout for is an error, never
  the attribute skipped:
  - a packed or aligned enum (GCC gives a packed one its smallest integer type): an imported one is left out with its
    enumerators, so a struct holding one cannot be laid out (linux/usb/ch11.h);
  - the bit fields of a struct packed by GCC's attribute off Windows (GCC's rules put each at the next free bit,
    across their type's boundaries: linux/idxd.h), and a packed bit field. Windows' targets lay them out as MSVC does,
    a `[[packed]]` class's units, which a `[[packed]]` class keeps on every target;
  - a typedef with an alignment of its own (linux/types.h's `typedef __signed__ __int128 __s128
    __attribute__((aligned(16)));`) or with GCC's `mode` (another size: glibc's `typedef int register_t __attribute__
    ((__mode__ (__word__)));` is 8 bytes on x86-64): an imported one is left out, so a use is an error; and a data
    member with `mode`. One whose aligned attribute gives its type's own alignment (OpenCL's `typedef int32_t cl_int
    __attribute__((aligned(4)));` in its headers for GCC, linux/types.h's `__aligned_u64`) is left out too: the parser
    does not know types' sizes, and telling the two apart takes the target's (open: asking clang for each such
    typedef's alignment, as the import asks it to expand macro calls). In C, a typedef with an alignment of its own of
    the struct its declaration defines, a plain name of it (MinGW-w64's setjmp.h, under its pack(8): `typedef
    __attribute__((aligned(16))) struct _SETJMP_FLOAT128 { unsigned long long Part[2]; } SETJMP_FLOAT128;`, an array of
    which is jmp_buf), is a class of the typedef's name derived from the struct, with that alignment: the struct's
    members are its own, its pointer converts to the struct's, and the struct keeps its own alignment (8 there). C's
    typedef keeps its struct's size and may lower its alignment, which no class can: one whose class is not C's
    typedef (`aligned(32)` of a 24-byte struct, `aligned(4)` of an 8-aligned one; glibc's `} __pthread_unwind_buf_t
    __attribute__ ((__aligned__));`, 104 bytes aligned to 16) is an error where its layout is needed. Until 2026-12-05
    it was left out ("the type 'SETJMP_FLOAT128' is not declared", OpenTTD's Windows crash log; specs
    interop/c_gcc_aligned_typedef_of_its_struct, c_gcc_aligned_typedef_beyond_its_struct_size_is_error). A mode is
    told apart where it and its type are 8 bytes on every target kpp builds for (2026-12-02): word, unwind_word,
    pointer and DI on long long, int64_t, uint64_t, intptr_t or uintptr_t keep the typedef, as its type's (clang's
    unwind.h `typedef uintptr_t _Unwind_Word __attribute__((__mode__(__unwind_word__)));`, what _Unwind_GetIPInfo
    returns, which libbacktrace's unwind callbacks call: until then left out, and they did not compile; spec
    interop/c_typedef_with_mode_of_its_own_size_is_imported);
  - `vector_size` in kpp code (kpp's SIMD types are the compiler's own); a class aligned both before its keyword and
    after its closing brace, and a variable both by its declaration and by an attribute after its name.
  Until then kpp skipped packed (glibc's `struct epoll_event` was 16 bytes and 8-aligned where C has 12 and 1, and
  ALSA's, xcb's and PulseAudio's packed structs were unpacked; the game's zstd read unaligned data through its
  `unalign16/32/64` structs, which kpp aligned), mode (`register_t` was 4 bytes) and an aligned attribute that was
  not the first in its list, and gave a `[[packed]]` class's alignas and a union's own alignment to its size alone
  (an array's stride other than sizeof). Found converting curl 7.71.1, whose smb.h packs its messages: specs
  interop/c_gcc_packed_and_aligned_attributes (21 structs, each size, alignment and offset C's, the MSVC dialect's too),
  classes/gcc_packed_and_aligned_attributes, classes/gcc_attributes_kpp_cannot_take_are_errors,
  classes/gcc_packed_bit_fields_are_an_error_off_windows, interop/c_packed_enum_and_bit_fields_are_errors,
  interop/c_typedef_with_aligned_or_mode_attribute_is_not_imported, interop/c_member_with_mode_attribute_is_an_error.
- A data member that a packed layout puts below its type's alignment (`<{ ... }>`: a `[[packed]]` class's, one under
  `#pragma pack`, one GCC's packed attribute packs), any member of an object so placed, and an element of an array
  there, is read and written at the alignment its place has (`load i32, ptr %p, align 1`), as clang does (2026-11-30;
  Emitter::underAligned, noted where gep computes a field's address). Until then those loads and stores said no
  alignment, so LLVM took the type's: an SSE vector at an odd offset was read and written with aligned instructions,
  which fault (spec classes/packed_member_is_read_and_written_at_its_own_alignment), and an integer's alignment was
  assumed where it did not hold. A pointer or a reference to such a member is as in C and C++: where it is used, its
  type's alignment is assumed (GCC refuses a non-const reference to one, clang warns at its address).
- The converter writes a C macro of attributes that lay something out (GCC's packed, aligned, mode and vector_size,
  MSVC's align) at its uses, as it writes C's attributes (2026-11-30). It dropped one, as it drops a macro of
  attributes that say nothing of a layout: curl 7.71.1's smb.h packs its messages with `} PACK;`, PACK being
  `__attribute__((packed))` for GCC and nothing for MSVC, whose `#pragma pack(1)` packs them instead, and on Linux
  smb_header had C's padding, 40 bytes where curl's messages have 36. A class that GCC's packed attribute packs
  through a macro, after its keyword or its closing brace, is written `[[packed]]`, as `#pragma pack(1)` writes it, and
  the macro's use as nothing, so that the platforms' texts are one: the two lay a class out alike where its members
  are data members, none a bit field (GCC puts each at the next free bit, `[[packed]]` keeps MSVC's units) or aligned;
  any other keeps the attribute (cppinput c_packed_attribute_macro, c_aligned_attribute_macro).
- The converter writes a C macro of GCC's or MSVC's noreturn attribute (libpng's PNG_NORETURN, SDL's SDL_NORETURN) as
  kpp's `[[noreturn]]`, at its uses and before a declaration whose macro takes it among its attributes (libpng's
  PNG_FUNCTION), one text on every platform (2026-12-03). It dropped one with the attributes that say nothing of a
  layout: png_error, `[[noreturn]]` in png.h's import, then reached its end through png_default_error, written without
  it, an error once a definition beside private names takes its declaration's `[[noreturn]]`. A macro defined more than
  once says noreturn where one definition does and the others are nothing: pngconf.h's fallback of nothing, which an
  #ifndef skips in the C build (cppinput c_noreturn_attribute_macro, c_libpng_declaration_macros).
- A C function a header declares or defines and kpp declares `extern "C"` with its parameters is one
  function, its `static` included: a later extern declaration takes a visible static one's linkage
  (C11 6.2.2p4). A call reaches the header's definition when it has one. MSVC 14.44's time.h defines
  time, localtime, gmtime and mktime `static __inline` (14.51's plain `__inline`) and the stdlib's
  CTime.kpp declares them; before, every call of them was ambiguous. (2026-11-02, thread A, spec
  interop/c_static_inline_function_declared_extern_c.)
- For the C libraries' conversion (2026-10-31, thread D):
  - **Flexible array members.** `T items[];` as a struct's last data member, with another data
    member before it, has C's meaning: `sizeof` ends where the array starts (rounded up to the
    alignment), offsetof gives its start, and the elements are past the struct, indexed through a
    pointer or a reference. The member before it may be a base's (2026-12-02, OpenTTD's `struct
    LanguagePack : LanguagePackHeader { char data[]; }`, a file's header and its strings, which clang
    and GCC take in C++): the elements start after the base's whole size, as a derived class's members
    do (section 9), so where clang has them for a base with no tail padding (spec
    language/flexible_array_member_after_a_bases_data). Errors (C's and clang's): one before another
    data member, alone (no data before it, the struct's or a base's: an empty base is none), in a
    base, or held by value in another class; `sizeof` of the member, a range-for over it and a value
    for it in an aggregate's braces (it has no length). The struct is default-constructed, and
    destroyed, as its other members say: the array has no elements of its own, so nothing of it is constructed
    or destroyed, of a class type too (`std::Atomic<Bucket*> buckets[];`), as clang has it in C++: they are made
    by whoever puts them there; isDefaultConstructible, isTriviallyDefaultConstructible and
    isTriviallyDestructible answer as clang does (2026-11-29, Unreal's ParkingLot.cpp, and 2026-11-30, re2's
    DFA::State, `std::atomic<State*> next_[];`; until then "has no default constructor"). Specs
    language/flexible_array_member, flexible_array_member_placement_is_error,
    flexible_array_member_without_length_is_error, flexible_array_member_of_a_class_type_default_constructed
    and flexible_array_member_default_construction.
    In a union, an array without a length, `T data[0]` (the zero-length array clang, g++ and MSVC take in a
    union) or `T data[]` (clang's), stands beside the union's other members: it adds no size of its own, its
    alignment counts, and its elements are the union's storage from its start and what follows the union
    (Unreal's FNameEntry reads and writes its names through `uint8 NameData[0]`); sizeof of a `[0]` one is 0
    and a range-for over it takes no element, as C++'s zero-length array. Alone in a union it is an error (C++
    makes that union one of no size, where every kpp object has one), and so is a member length that is no
    constant the compiler could evaluate, never taken for 0 (kovarex, 2026-12-04, asked 2026-12-01; until then
    every such array in a union was an error, where an imported C header's was laid out). Spec
    language/zero_length_array_in_a_union.
  - **alloca.** `alloca` (imported with malloc.h) and `_alloca` allocate stack memory, aligned to 16,
    that lasts until the calling function returns, in a loop or an ended block too. A compile-time
    evaluation that reaches either is no constant. Spec language/alloca.
  - **MSVC's intrinsics that are instructions.** `_BitScanForward/Reverse(64)`, `__cpuid(ex)`,
    `_byteswap_*`, the rotations (`_rotl` ... `_rotr64`, `_rotl8/16`), `__popcnt(16/64)` and the
    SSE operations are emitted as their instructions, never as CRT calls; clang's implicit ones
    (`__popcnt`, `_rotl8`) are declared by the import of intrin.h. Specs interop/msvc_intrinsics,
    interop/sse_scalar_conversions.
    An operation whose instruction is in an extension beyond the target's baseline (x86-64's SSE2):
    SSSE3's `_mm_shuffle_epi8`, SSE4.1's rounding, `_mm_packus_epi32` and ptest (`_mm_testz_si128`,
    `_mm_testc_si128`, `_mm_testnzc_si128` and the macros clang writes with them, `_mm_test_all_zeros`,
    `_mm_test_mix_ones_zeros`, `_mm_test_all_ones`: 2026-12-04, OpenTTD's viewport sprite sorter; until then the
    imported header's body, a call of a builtin kpp has not, did not resolve; interop/sse41_tests_of_bits_under_a_mask),
    AES-NI's, SHA's and WAITPKG's `_tpause`, compiles the function that uses it for that extension (its definition's target features),
    as MSVC compiles an intrinsic in any function and clang one under `__attribute__((target(...)))`;
    such a function is then not always inlined, since LLVM would inline it into a caller compiled for the
    baseline, which has no such instruction. Calling it on a processor without the extension is the
    program's to prevent, as in C++ (a cpuid test). Operations LLVM writes with the baseline's
    instructions (SSE3's lane moves, SSE4.1's widening, blends and inserts, SSSE3's abs) need none.
    The C++ back end writes the same features as a `target` attribute. (2026-11-30, for Unreal Engine's
    Core; specs interop/sse_lane_moves_unordered_compares_and_streams,
    interop/sse4_lane_conversions_rounding_blends_and_inserts, interop/aes_sha_and_tpause_instructions.)

### 6. Language changes from the proposal (not yet scheduled)
Real enum class with methods/str()/iteration, `this` as a reference, required `this.`,
required `override`, explicit by default (`implicit` keyword), no implicit switch
fallthrough, exhaustive enum switches (abort on invalid value), typed union, `?->`, `?:`,
`both_const` / `class_const`, named parameters, test tools in the compiler.

`[*this]`, a lambda's capture of the object by copy (C++17), is an error until a program needs
it (2026-11-05, A and B): the parser read it as `[this]`, so a later change to the object showed
through the lambda (`7` where g++ prints `3`). No code of the game, the standard library or the
libraries uses it. Spec language/lambda_capture_of_this_by_copy_is_error. It stays an error once `this`
is a reference (kovarex, 2026-11-07, 23d): a copy is `[copy = this]`, the object by reference `[&this]`.

### 7. No preprocessor; what replaces macros (decided 2026-10-23)
Factorio's 611 macros and 22,647 expansions fall
into eleven cases and none of them needs textual substitution, so kpp has no preprocessor. A `#` or
`%:` line in kpp source is a compile error, each one reported (until 2026-11-06 it was skipped, so that
`#ifdef NOPE` compiled its body); the C and C++ a conversion or an import reads keep theirs. So is a name in
capitals used as C++ uses a macro where a declaration stands, `NAME;`, `NAME(...)`, `NAME` before a `}` or a call among
an enum's values (2026-11-30): the parser passes over such a use in the C++ it converts, which it cannot expand, and
until then it did the same in kpp source, so a struct of Unreal's whose field macro the expansion had left declared
none of its fields, with no error (spec language/macro_use_as_declaration_is_error). The
replacements, in the order of how much code they remove:
1. Tests and `check` in the compiler: `test name { ... }` declarations the compiler collects
   and the standard runner selects; `check(expr)` reports the text, the location and the operand
   values and records the failure instead of aborting.
2. `assert`/`release_assert` as statements of the language (text, location, operand values;
   `assert` compiles to nothing when `config::debug` is false); an implicit caller location
   parameter (`CallerLocation here = caller`, filled at the call site; since 2026-11-23 also `caller.line()`,
   `caller.file_name()` ... inside a default argument, kovarex's answer for Unreal's `__builtin_LINE()` defaults, which
   convert to them: the call site's, the outermost call's through the defaults of calls in a default argument as in
   C++, also at compile time; a consteval call in a default argument is checked where the default is used);
   `conditional(config::x)`
   functions whose calls compile to nothing, arguments unevaluated, when the condition is false.
   Done 2026-10-24: `assert(expr);` and `release_assert(expr);` are statements; a failure prints
   `file:line:column: assertion failed: <expression text>` through `kpp_assert_failed`, which a
   program may define itself as `extern "C"` (debugger break, test exception); `CallerLocation`
   lives in `stdlib/core/Location.kpp`; `conditional(expr)` is written where `static` would be.
   Operand values in the message: later. A message (kovarex, 2026-11-17): `assert(cond, pieces...)` and
   `release_assert(cond, pieces...)` take Text pieces after the condition, as a test's `check` does; the
   parser writes `cond || std::__kppAssertMessage(pieces...)`, so the message is made only when cond fails,
   and the hook gets `cond: message` (Text.kpp's __kppAssertText). Until then the parentheses held one
   comma expression, so `assert(x, "text")` asserted the text's pointer and passed, silently. Spec
   kpp/assert_message_pieces.
3. Compile-time reflection: `for constexpr (m : members(T))` with `m.name`, `m.type` and
   `object.[m]`; `enumerators(E)` and `count(E)`; `nameof(expr)`.
4. `if constexpr` and `for constexpr` at every scope (function, class, namespace), over typed
   `config` constants and type lists (`types<A, B, C>`, or `const` arrays of structs for lists
   with data). A file may start with `requires config::platform == Platform::X;`.
   Done 2026-10-24: `--config name=value` (and `--release`) generate a `config` namespace of
   `const` values plus `enum class Platform { Windows, Linux, Mac }`; `if constexpr` folds at
   statement scope on any constant, and at namespace and class scope on conditions of config
   constants and literals (the parser evaluates those, so the other branch is never parsed);
   `requires <condition>;` at the top of a file. `for constexpr` and type lists: not yet.
   **Discarded branches (2026-11-02, kovarex's decision for the converted game's DEBUG and
   release code, `if constexpr (config::debug) { ... } else { ... }`).** In a function body the
   branch a constant condition discards is not checked, in a function that is no template as in a
   template's instance: it may name what only the other configuration declares (a member, a
   function, a type), and nothing in it (a local class, a lambda, a static_assert, a call that
   would instantiate) is checked or emitted. It must still parse. (C++ checks a discarded
   statement outside templates; kpp does not, so that one source holds both configurations.) A
   conversion's resolve of the C++ walks both branches, as C++ does (the converter rewrites
   both). Spec language/discarded_branch_in_plain_function.
   **Implicit else after a leaving branch (kovarex, 2026-11-21, option A of three).** When every
   branch of an `if constexpr` (or of an `else if constexpr` chain, every link constexpr) but one
   always leaves, the statements after it in its block, up to the next case label, are the
   continuation of the one that does not: its implicit else. "Always leaves" is judged by the
   statements alone, as a switch case's end is: `return`, `throw`, `break`, `continue`, `goto`, a
   block whose last statement leaves, an if/else whose both branches leave. So
   `if constexpr (!std::isStruct<T>) return {};` discards the rest of the function for the
   instances that are no struct, and `if constexpr (!cond) continue;` the rest of a `for
   constexpr` element. The parser writes the rest as that branch (BlockStmt::implicitElse, kpp text
   only, not a conversion's C++), so the checker, codegen, the evaluator and the language server's
   inactive code treat it as any discarded branch. Its objects are destroyed at the block's end,
   as before. A label among those statements is an error (a goto from before the if could not
   enter them): write the else. A `fallthrough;` that ends the case stays the case's last
   statement, after the implicit else (2026-12-02, met in converted code): the instances that take
   the open branch run on into the next case, as C++'s do, and those that take the leaving branch
   leave; with nothing else after the if there is no implicit else. C++ instantiates the rest; code
   that compiles as C++ means the same in kpp, which only accepts more. Specs
   kpp/if_constexpr_early_exit_discards_the_rest, if_constexpr_early_exit_label_in_the_rest_is_error,
   if_constexpr_early_exit_before_a_fallthrough.
5. Typed unions (`union enum`, section 6).
6. Real enums with `str()`, `fromStr()`, `count` and iteration (section 6). Done 2026-10-24
   except `fromStr()`, see 8.4.
7. `_` as a name that may be declared any number of times in a scope, each an unnamed local that
   lives to the end of the scope. Done 2026-10-24.
8. Attributes for the real compiler modifiers: `[[noinline]]`, `[[forceinline]]`,
   `[[vectorcall]]`, `[[optimize]]`, `[[no_sanitize]]`. Done 2026-10-24 for `noinline` and
   `forceinline`; the others are accepted and ignored for now. GCC's `__attribute__((noinline))`,
   which a converted C library keeps, is `[[noinline]]` (2026-12-02: it was skipped, so that kpp's
   release build inlined the function of libbacktrace's harness that calls backtrace_full, and its
   traces lost a frame; spec interop/c_gnu_noinline_is_a_frame_of_its_own). C++'s `[[nodiscard]]` and
   `[[deprecated("why")]]` warn as C++ compilers do (2026-11-06, thread E's battery): an expression
   statement that discards a call's result where the function, or the class or enumeration it
   returns, is `[[nodiscard]]` (a cast to void says it is meant), and a call of a `[[deprecated]]`
   function, with its reason. A warning is no error. On by default, unlike the other warnings'
   flags (`--access-warnings`, `--return-copy-warnings`), since the program's author asked for
   them by writing the attribute (decided 2026-11-06, kovarex: "yes"). In a template instance's
   body a warning counts once codegen emits the instance, as C++ warns in the instances it makes.
   Spec language/nodiscard_and_deprecated_warn.
   Misleading indentation (2026-11-10, kovarex: "It is good to have warning for this"): a statement
   indented as if it were in the body of the if, else, for or while above it, a single statement
   without braces on its own line, is a warning at the statement, as clang's -Wmisleading-indentation
   (the same cases: the next statement starts its line at the body's indentation, deeper than the
   keyword's line; a tab counts to the next multiple of 8 columns, a line mixing tabs and spaces is
   left alone). On by default, as kovarex asked, since 2026-11-10: it was under `--indentation-warnings`
   (still accepted) while the converted game had 4 such places, each an `#ifdef` block's contents the
   converter kept indented where it dropped the directive, until the converter dedented them (cce68cd90;
   convert.cmd's headline counts every warning). Spec language/misleading_indentation_warns.
   `[[noreturn]]` (2026-11-10, kovarex: "ok, do [[noreturn]] then") marks a function that never
   returns: it throws, aborts or exits. A call of one ends a path, so no return is needed after it.
   With it, control reaching the end of a function that returns a value is an error, as C#'s and
   Java's is: "control can reach the end of f, which returns int32: return a value there, or end that
   path with a throw or a call of a [[noreturn]] function". C++ leaves that undefined, and kpp returned
   garbage. A path ends at a return, a throw, a `[[noreturn]]` call, an endless loop no break leaves,
   an if whose branches both end, or a switch whose cases all end and that has a default or names
   every enumerator of its enum (every alternative of a typed union; `fallthrough;` goes on to the
   next case). A try ends when its block and its handlers all do. A `for constexpr` ends when one of
   its element bodies does. A `[[noreturn]]` function may neither return nor reach its end.
   main's end returns 0, as in C++. A template is judged per instance, where its `if constexpr` is
   decided, and a body with a goto, a label or asm is not judged. The attribute goes on any
   declaration of the function (an out-of-line definition takes its class's), after a template's
   header and before a declaration's `when` too: until then attributes there were dropped,
   `[[nodiscard]]` included. The stdlib's exit, _Exit and abort are `[[noreturn]]`, and so is a C
   function whose header says so (since 2026-11-11): `__declspec(noreturn)` (the UCRT's exit and
   quick_exit, windows.h's ExitProcess), `__attribute__((noreturn))` before the declaration or after
   its parameters (glibc's, MinGW-w64's) and C11's `_Noreturn` (FreeBSD's, musl's); a parameter's
   attribute is the parameter's (a callback that does not return). One that ends a process only when
   given its own (TerminateProcess) is not: the converted game's createMinidumpAndTerminate,
   `[[noreturn]]`, ends with `_Exit(1)` after its TerminateProcess (a source edit). Specs
   language/end_of_a_value_returning_function_is_error, language/noreturn_ends_a_path,
   language/noreturn_function_that_returns_is_error, kpp/attribute_before_when_belongs_to_its_declaration,
   interop/c_header_noreturn_ends_a_path, interop/c_header_noreturn_callback_parameter.
   Unused names are errors (2026-11-11, kovarex: "just keep the (void)name; or [[maybe_unused]] for now.
   Just don't make it error for empty methods/functions"; item 1 of thread D's survey of missing checks): a
   local nothing uses, a local only ever assigned (`x = e;`, `x += e;`, `++x;` as statements; a value used,
   `a[i++]`, reads it), a parameter nothing uses and a lambda's capture its body never names. `(void)x;`
   (a use) or `[[maybe_unused]]` keeps one, and the unnamed local `_` needs neither. A parameter is not
   judged in an empty body, a virtual function, an override (written so or found so) or main (the system's
   signature); nor a pack or an unnamed one. A class object whose making or ending does something (a
   guard, a class with a constructor or destructor of its own, or a member or base with one), a reference
   to a class (it may keep a temporary alive) and a lambda that copies what it captures are used by being
   there, as C++ compilers take them; so is a condition's variable. A name counts wherever it is spelled:
   a template's argument (`Sequence<count>`), a local class's member, a decltype qualifier. A template is
   judged once, in its own walk. On by default since 2026-11-16, when the game's kpp branch was free of them
   (its PR #8726; `--unused-checks` is still accepted); `tools/unused/fix.py` writes `[[maybe_unused]]` where
   a compile's errors (`--diagnostic-columns`) point, a capture left to a hand.
   Specs kpp/unused_names_are_errors, kpp/unused_names_kept_or_exempt.
   A private data member nothing names is an error too (kovarex's 2026-11-11 rule names private fields with
   locals, parameters and captures), kept by `[[maybe_unused]]`: named is spelled in a member function of its
   class (in the class or out of it), in a class nested in it, in a lambda or a local class in such a member, in a
   constructor initializer's argument or another member's default initializer, or in a type (`decltype(this.x)`), or
   by code another configuration keeps that its class's files spell (a false `when` the parser dropped).
   Its own initializers are no use (`x(v)`, `int x = 0;`), as clang's -Wunused-private-field takes them. Not judged:
   a class with a friend (it may name them anywhere), a static member, a public or protected one, one whose type's
   making or ending does something (the locals' rule), one whose type depends on a template's parameters, a `when`
   member, a union's, a typed union's and an imported C struct's. Each walk unit records the data members of its
   classes it names (Walker::recordFieldNames: by name, read from the member list unrecorded, so a layout edit
   stays incremental), and after a build's walks, a compile server's walk of an edit too, the fields no record
   names are reported (GlobalScope::reportUnusedFields, a unit of its own whose errors go before the next report).
   On by default since 2026-11-17, when the game's kpp branch was free of them (its PR #8773: of 53, 18 removed and
   35 kept with `[[maybe_unused]]`); `--unused-field-checks` is still accepted.
   Specs kpp/unused_private_fields_are_errors, kpp/unused_private_fields_kept_or_exempt.
   A local read before anything is assigned to it is an error (2026-11-11, kovarex's "ok" to item 2 of thread
   D's survey: zero is the rule for what has no initializer, "Sanitizers and debug checks" below, and a read the
   compiler can prove comes first is an error): "the local x is read before anything is assigned to it (it is
   still the zero kpp gives it): initialize it where it is declared". A local of a scalar type (a number, an
   enum, a pointer) declared without an initializer, read where nothing that may assign it came first on any
   path from its declaration. What may assign it: an assignment (`+=` and `++` read it first), its address, a
   reference to it that is not const (a parameter, a local, a cast, a lambda's capture), a kpp enum's method
   that is not const called on it (`this = North;`; a const one reads it), a constructor given it (it may take
   it by reference), a call or an operator the walk left undecided (a template's `stream >> x`), asm. A loop's pass after the first finds assigned what any pass may assign, a try's handler what its block
   may, a case what the case going on into it may. A read that only some paths reach unassigned is not judged
   (C++ compilers' "may be used uninitialized"): it reads the zero. Not judged: a class object, an array, a
   body with a goto or a label; no read is sizeof's, decltype's or noexcept's operand, nor `(void)x;`. Each
   local once, at its first such read; a template once, in its own walk; a lambda's body as its own (a capture
   by copy reads the local where the lambda is made, one by reference may assign it). The converted game in
   debug, release and final, the standard library on Windows, Linux and FreeBSD and the spec have none
   (Walker::checkFlow, Resolver/FlowChecks.cpp). Specs language/read_before_assignment_is_error,
   language/read_before_assignment_only_where_certain.
   Item 2's other reads before a value are errors too. A local read in its own initializer ("the local x is
   read in its own initializer, before it has a value": `int x = x + 1;` read garbage, as kpp zeroes only what
   has no initializer), any type; its address and sizeof are no reads. And a member of a scalar type that a
   constructor's initializers read before it is initialized ("the member second is read before it is
   initialized: members are initialized in their declaration order, second after first"): the bases first,
   then the members in their declaration order whatever the list's order. A member's default initializer is
   the class's and is not judged there. Specs language/local_read_in_its_own_initializer_is_error,
   language/member_read_before_its_initialization_is_error.
   Two more silent wrong answers of the survey are errors on the same walk (no game place, so on at once): a
   reference or pointer to a local returned ("this returns a reference to the local x, which ends when the
   function returns": a local's, a by-value parameter's, a lambda's own), and sizeof of a parameter declared
   as an array ("sizeof(values) is a pointer's size"). Specs language/reference_to_a_local_returned_is_error,
   language/sizeof_of_an_array_parameter_is_error.
   An integer division or remainder by a constant 0 and a constant index outside a built-in array are errors
   where they run (2026-11-11, kovarex's answer to item 3 of thread D's survey: not a shift by more than the
   width, which is taken modulo it, section "Sanitizers and debug checks", nor signed overflow, which wraps):
   "division by zero: the divisor of this integer `/` is the constant 0", "the constant index 3 is outside the
   array's 3 elements (int32[3], 0 to 2)". A constant is what the evaluator computes from literals,
   enumerators, a namespace's variables and a class's static ones, operators, casts, sizeof a type and calls
   of constexpr functions; a local's value is not taken as one. Not judged: a branch a constant decides away
   (`if (shards != 0) h % shards`, `n > 0 ? h / n : 0`, `false && x`), `&a[3]` (the pointer past the end),
   sizeof's operand, a floating division (IEEE's infinity), a class's last data member (C's flexible array,
   `int data[1];`, as clang takes every trailing array), what in a template depends on its parameters. Only a
   built-in array (std::Array's operator[] checks its index in debug builds). Checked by the same walk of a
   body's paths as a read before assignment, and as a body with a goto may be entered anywhere, there every
   statement is taken as reached. An array of arrays is named as C++ spells it, the outer bound first
   (`int32[2][3]`; it was `int32[3][2]` in every message). Specs language/constant_division_by_zero_is_error,
   language/constant_index_outside_an_array_is_error, language/constant_mistakes_only_where_they_run.
   The likely slips are errors (2026-11-11, kovarex's answer to item 4 of thread D's survey, which proposed
   warnings: "Maybe, make these errors, but not warnings? What is the reason to have them in the code
   anyway?"), judged on the same walk of a body's paths, where they run:
   - a function's name where a truth value is taken (a condition, `!`, `&&`, `||`, `?:`), or its address:
     always true. "the function ready is always true here (a function's address is never null): call it";
   - an `else` indented as an outer `if`'s that belongs to the inner `if` it follows (C++'s dangling else);
   - `return std::move(x)` of a local of the type returned: kpp builds a returned local in place, which the
     move stops. A member's or a parameter's move is not one;
   - an assignment `=` as the condition of an if, a while, a do or a for (in its own parentheses it is
     meant: `if ((p = find()))`; a compound one, `while (bits >>= 1)`, is no mistyped `==`);
   - an `if` or `else` whose body is `;` (an empty block, `{}`, says it on purpose);
   - a switch on an enum that names neither every enumerator's value nor a default: an enumerator is covered
     by a case of its value, whatever names it, since C++ cannot name two of one value (`LastValidType =
     Empty`, StackWalker's `case 7:` for SymDia; thread C's rule, 2026-11-12). A kpp enum's switch names every
     value by its own rule; a C or C++ text's switch (cRules), one with a case range and one with a value the
     walk cannot evaluate are not judged;
   - an integer division stored in a floating variable, assigned to one or returned as one
     (`double h = a / b;`), given to a floating parameter, or to a floating member in a list (by name or
     in order), or to a class taking a floating value (a constructor of one floating parameter and none of
     an integer one: `std::Optional<f64> b = 5 / 6;`; these since 2026-11-25): it truncates first. `double(a) / b`, or `double(a / b)` when the truncation is
     meant; constants that divide exactly (`3600 / 2`) are not one.
   The last four are on by default since 2026-11-16, when the game's kpp branch was free of its 24 (13
   assignments as conditions, 8 empty bodies, StackWalker's switch without NumSymTypes, and 2 divisions,
   ChartRenderer's `64 / alert.sprite->getFinalWidth()` among them; its PR #8726); `--slip-checks` is still
   accepted. Specs
   language/function_name_as_a_condition_is_error, language/else_indented_as_an_outer_if_is_error,
   language/return_std_move_of_a_local_is_error, kpp/slip_checks_are_errors, kpp/slips_that_are_not.
The spellings above are the working proposal; each is settled and recorded here when the feature
is implemented.

### 8. Compile-time iteration, reflection, enums, typed unions, tests (decided 2026-10-24)
The spellings below were accepted by kovarex on 2026-10-24; they implement items 1 and 3 to 6 of
section 7. Everything here is instantiated at compile time by the same machinery as templates:
a body written once is checked and generated once per element.

**8.1 Compile-time lists.** `types<A, B, C>` is a list of types. A `const` array or a brace list
of constants is a list of values. Data that belongs to a type is a static member of the type
(`static const char* name = "custom-input";` in `CustomInputID`), not a second column of the
list, so the X-macro lists with strings become `types<...>` plus `T::name`.

**8.2 `for constexpr`.** The body is instantiated once per element; the loop variable is a type
or a constant:
```
for constexpr (typename T : types<CustomInputID, EntityID, ItemID>)
  registerLoader<T>(T::name);
for constexpr (int i : {1, 2, 4})
  table[i] = make(i);
switch (type)
{
  for constexpr (typename T : messageTypes)
    case T::kind: return parse<T>();
}
```
A static_assert or constexpr variable in the body is checked once per element, in a function that
is no template as in an instance (2026-11-09); an `if constexpr` whose condition is no constant is
an error, never a test at run time, and says why, as a static assertion does: what the evaluation met (kovarex,
2026-11-22: "the condition of an if constexpr is not a constant expression" said nothing of the constexpr function it
called).
A compile-time evaluation runs a for constexpr (kovarex, 2026-11-22: "The constexpr for should actually be allowed in
constexpr functions"): the body once per element, the variable bound as the code generator binds it, `break`,
`continue` and `return` as at run time, over `types<...>`, a list of constants, `members(T)` and `alternatives(U)`.
`template<typename T> constexpr bool firstMemberConvertsImplicitly() { for constexpr (auto m : members(T)) return
std::isConvertible<m.type, T>; return false; }` is a constant, in `if constexpr` and `static_assert`. Until then the
evaluation stopped at the loop, and the function was no constant at each use. Specs kpp/for_constexpr_in_constexpr_function,
if_constexpr_condition_no_constant_says_why_is_error.
As in C++26's expansion statements ([stmt.expand], 2026-11-10, E's battery a3): `break` in the body leaves the
statement and `continue` goes on to the next element, each destroying the element's objects; a list of constants
for an `auto` variable (`for constexpr (auto v : {1, 'c', 2.5})`) gives each element its own type, as a
`template<auto V>` argument has it; a lambda in the body may capture the variable by name (`[v]`, `[&v]`), and reads
the element's constant. Directly in a switch's body, a for constexpr whose elements are the switch's cases (below)
belongs to the switch: `break` in it leaves the switch (C++26 has no labels in an expansion statement).
What each element has its own of (a local class or enum, a static or thread_local variable) has nodes of
each element's own: a copy of the body per element, made only for a body that declares one, a local
class seeing the loop variables as an instance's classes see its arguments (2026-11-10).
At namespace and class scope the body may hold function definitions and explicit
specialisations, which share their spelled name and differ by the element's type (overloads);
it may not declare data members or variables, because there is no way to name them per element
and no token pasting. Per-element data is an array indexed by the element, or a typed union.
Done 2026-10-25: `for constexpr` inside functions over `types<...>` and over a brace list of
constants; the loop variable is a template parameter of the body (a type, or a constant usable as
a template argument and an array bound), and the body is re-typed and generated once per element
the way a pack expansion is. Since the same evening, `case` labels inside the body: `switch (kind)
{ for constexpr (typename T : kinds) case T::kind: return parse<T>(); }` makes one case per
element (the label and the statement it labels are the body). Not yet: a list named by an alias or
a `const` array, bodies at namespace or class scope.

**8.3 Reflection.** `members(T)` is the list of T's non-static data members, bases first, in
declaration order; each member `m` has `m.name` (a string literal), `m.type` (usable where a
type is written), `m.offset`, `m.initializer` (its default value alone, below), `m.hasInitializer`, and `object.[m]` is that member of `object`. `enumerators(E)`
lists an enum's values with `e.name` and `e.value`. `nameof(x)` is the last name of `x` as a
string literal (`nameof(this->sprite)` is `"sprite"`, `nameof(Direction)` is `"Direction"`).
In `if constexpr`, types compare with `==` (`if constexpr (m.type == bool)`).
```
template<typename T> void addValues(const T& object, Values& result)
{
  for constexpr (auto m : members(T))
    result.add(object.[m], m.name);
}
```
Reflection reads declarations; it never creates names.
Done 2026-10-25: `for constexpr (auto m : members(T))` with `m.name`, `m.offset` and
`object.[m]` (bases' members first, then the class's own, in declaration order; a member
descriptor is a compile-time value the loop binds, like a template argument). Done 2026-10-29:
`m.type`, written where a type is (`m.type copy = object.[m];`), and `alternatives(U)` (8.5). Not
yet: comparing types with `==` in `if constexpr`.
*enumerators(E)* (kovarex, 2026-11-25, option B of the "Generated enum name strings" study: the game's hand-written
name switches replaced by std::snakeName / std::kebabName, docs/stdlib/enumnames.md, built on it): an enum's values in
declaration order, one entry per value, its first enumerator (as the generated str() names a value: `Last = Blue`
adds none), in the forms members(T) has: `for constexpr (auto e : enumerators(E))`, `enumerators(E)[i]`,
`enumerators(E).size`. Each `e` has `e.name`, the enumerator's name as a string literal, a constant expression, and
`e.value`, its value as E, a constant (a case label, a template argument, `if constexpr`). Nothing else ("an
enumerator's descriptor has name and value only"). `switch (value) { for constexpr (auto e : enumerators(E)) case
e.value: S }` over a kpp enum names every value, so a function ending in it where each S returns ends there. A
`static constexpr` in the body is the element's own (8.2), so `case e.value: { static constexpr auto text =
make(e.name); return text.chars; }` keeps one constant per enumerator. Any enum declared in kpp or imported, not an
enumeration of a class template's instance (codegen error); of a type that is no enum it is an error, as members(T)'s
of one that is no class. Specs kpp/reflection_enumerators, reflection_enumerator_name_builds_constant_text,
reflection_enumerators_of_a_type_that_is_no_enum_is_error.
e.name and e.value in a constexpr function's for constexpr are each element's, as m.name is (descriptorTypeOf); spec
kpp/reflection_descriptor_per_element_in_constexpr_function covers every descriptor kind.
A name inside a descriptor's type is written after it (2026-11-25, the coordinator's report from the game's
IDButton<ChatIconID>::createToolTip): `typename a.type::IDType` (or without `typename`) where a type is, `a.type::baseID`
where a value is, `decltype(a.type::baseID)`, for members(T)'s m.type too; until then "a type the compiler could not
resolve" and "not declared", the workaround `using Alternative = a.type;`. Spec kpp/reflection_descriptor_type_qualified_name.
*m.initializer* (kovarex, 2026-11-21, for InputActionTestMaker's VariableToCode: "you read the defaults by constructing
the whole class"): the member's default value alone, a prvalue of `m.type`, made in a temporary of its own without the
object: its default member initializer as typed for the class (a class template's instance's, evaluated at each use: a
call in it runs each time), else its default construction as the class would make it (zero, then a class's default
constructor or a kpp enum's). `if (!(value.[m] == m.initializer))` compares a member with its default and builds nothing
else. Errors: an initializer that names `this` (a member) has no object to read it in ("m.initializer is Range::end's
default member initializer alone, with no object, and it names this"); a reference member has no value of its own. An
object the initializer makes has its own `this`. Not a constant expression yet (the interpreter does not read
descriptors). Specs kpp/reflection_member_initializer, reflection_member_initializer_in_class_template,
reflection_member_initializer_naming_this_is_error, reflection_member_initializer_of_a_reference_is_error.
*m.hasInitializer* (2026-11-22, for kovarex's generic VariableToCode: SelectMapperSlotFromParameters' `ItemStackIndex
index;` held 0, equal to its m.initializer, and the generated call dropped the argument its constructor needs): a `bool`
constant, true when the member has a default member initializer (`= v`, `{v}`, a bit-field's included), false when
m.initializer is only its default construction. Usable in `if constexpr` and in constant expressions
(`if constexpr (!m.hasInitializer || ...)`). An alternative's descriptor has none. Spec kpp/reflection_member_has_initializer.
*members(T)[i] and members(T).size* (kovarex, 2026-11-22, option A, for InputActionTestMaker's VariableToCode: "can't I
just check for the first member?"): `members(T)[i]` is the descriptor the loop's `m` is for T's i-th member, anywhere an
expression is, with `.name`, `.type` (`members(T)[0].type` where a type is written: `std::isConvertible<members(T)[0].type, T>`
asks whether T converts implicitly from its first member's type), `.offset`, `.initializer` and `object.[members(T)[i]]`;
`alternatives(U)[i]` an alternative's alike. `members(T).size` (and `alternatives(U).size`) is how many, a `u64` constant.
The index is a constant expression (a template's parameter, a constexpr local); one past the last is an error naming the
count ("members(Pos)[2] is past its last member: Pos has 2"). In a template whose T is still open the descriptor is typed
per instance. Specs kpp/reflection_member_index, reflection_member_index_in_templates,
reflection_member_index_past_the_end_is_error.
*qualifiednameof(T)* (kovarex, 2026-11-21: "Basically getting string name of type, how do we do it in kpp?", for a generic
VariableToCode writing `<enum type>::<value>`): a string literal, T as kpp source names it from anywhere, to paste back into
code: its namespaces and enclosing classes (`RidingState::Direction`, `ActionData::BuildParameters`), kpp's names of the
built-in types (`i32`, `u8`, `f32`, `f64`, `bool`, `char`), a template's arguments (`std::Vector<ActionData::Kind>`,
`Box<i64, 3>`), `const` and `*` as written (`const ActionData::Kind*`). Its operand is read as typeid's: a type (`m.type`,
a template parameter, bound) or an expression, not evaluated, whose type without its reference and top-level const it
names. `nameof(T)` stays the last name as written (`"T"` in a template); `typeid(T).name()` stays the short name. A
type with no such name is an error: one local to a function, a lambda's closure, an anonymous struct alternative, one
declared in a class template, a function type ("qualifiednameof(Local): a type local to a function has no name to write
outside where it is declared"). A requirement asks it (kovarex, 2026-11-21, option A): `requires { qualifiednameof(T); }` is
false for such a type, true for one it names, so `if constexpr (requires { qualifiednameof(T); })` guards a generic
VariableToCode against InputAction::AdjustBlueprintSnapping's anonymous struct. Specs kpp/qualifiednameof,
qualifiednameof_local_class_is_error, qualifiednameof_anonymous_alternative_is_error,
qualifiednameof_requires_false_without_name.
A template's instance an alias names is written by the alias (kovarex, 2026-11-21, option A; `using DragBuild =
NamedBool<class DragBuildTag>;` and `using EntityID = ID<EntityPrototype>;` give `DragBuild` and `EntityID`, not
`NamedBool<DragBuildTag>` and `ID<EntityPrototype>`), inside other types too (`std::Vector<EntityID>`, `const EntityID*`),
with the alias's namespaces and classes (`Game::ItemID`, `Surface::Index`). Of several aliases the one closest to the
global scope is the name (kovarex: "When there is a global one that one is used, even when there is some specific one in a
class or a namespace ... if 2 use it, and one is closer to global scope, use the one that is closer"): a top-level alias
before one in a namespace or a class, one namespace or class deep before two. Two names at that closest depth (an alias of
the alias beside it is one more) decide nothing, and the template and its arguments stay, as they do with no alias. An
alias counts when it is a `using X = ...;` at namespace or class scope that code outside may name: not an alias template,
not one in a function or in a class template, not private or protected, not private to its file. An alias of a type that
is no template's instance changes nothing (`using Number = i32;` leaves `i32`). An alias declared again under the same name
is one. The table (GlobalScope::aliasNameOf) is made at the first qualifiednameof codegen writes, from the scopes as
indexed, and again after the index changed: a program that uses no qualifiednameof pays nothing.
Specs kpp/qualifiednameof_alias, server_alias_edited_read_by_qualifiednameof.
Error messages name instances the same way (kovarex, 2026-11-21: "use this in error messages as well, this would make them
much more readable"): the build's errors and warnings as printed (the checker's, codegen's, debugValue's) have each
aliased instance's printed name replaced by its alias (`std::Vector<EntityID>`, not `std::Vector<ID<EntityPrototype>>`).
A message writes a class by its own name (`ID<P>` for both `ID<A::P>` and `ID<B::P>`), so a name another class instance
prints alike stays as printed, and so does one that is part of a longer name. The rewrite is of the finished text
(GlobalScope::withAliasNames), as the printer's text also makes the IR's names; its table is made at the first message
with a `<`. Specs kpp/error_message_names_instance_by_alias, error_message_keeps_instance_printed_alike.
*methods(T)* (kovarex, 2026-11-23, for the game's LuaBinder: registration lines generated from the accessors themselves,
`for constexpr (auto f : methods(T)) LuaBinder<T>::registerByName<f.pointer>(f.name, f.isNoDiscard);`): the twin of
members(T) for member functions, in the same forms: `for constexpr (auto f : methods(T))`, `methods(T)[i]` and
`methods(T).size`. It lists the member functions declared in T itself that have an address, in declaration order: not
static, not a constructor or destructor, not an operator or a conversion function, not a template, not `= default` or
`= delete`, nothing implicitly declared, and not those of T's bases (a base's are `methods(Base)`, whose pointers a derived
class's code may use as any pointer to a base's member). Each overload is an entry of its own. A member under a `when`
whose condition is false is not there (it is not declared), as for members(T). Only public functions are listed (unlike
members(T), which lists private fields): a generic loop over a class with private helpers cannot skip one by its name
before naming its pointer, whose access would be checked there. Each `f` has
`f.name`, the function's name as a string literal; `f.pointer`, the pointer to the member function as a constant, typed
`R (T::*)(Args...)`, const and noexcept as the function is, usable as a template argument (`registerRead<f.pointer>`),
in constant expressions and as a value; `f.isNoDiscard`, a `bool` constant, true for a function declared `[[nodiscard]]`;
`f.parameterNames` (kovarex, 2026-11-24, for the LuaBinder's typed method parameters, whose error messages name the
parameter: `getParamRequired<T>(L, i, "name")`), a `const char* const*` constant: the function's parameter names as
declared in the class, each a string literal ("" for an unnamed one), then a null pointer, so a function without
parameters has the null pointer alone. It is a constant address (one array per function and program), usable wherever f
is, also in a lambda written in the loop, which captures nothing; it is read at run time, not in constant expressions.
Their count and types are the pointer's (`R (T::*)(Args...)`). Nothing else: no default arguments, no attributes beyond
nodiscard. Spec kpp/reflection_methods_parameter_names. A descriptor's name is a constant expression, the
string literal it is, for members(T), alternatives(U) and methods(T) alike (2026-11-23: until then only the code generator
read it): `if constexpr (std::StringView(f.name).startsWith("luaRead"))` or a constexpr function over it picks a branch, and
the branches not picked are not instantiated, so a loop over methods(T) skips a function before naming its pointer (kpp has no
attributes of its own the loop could read instead). Spec kpp/reflection_name_is_a_constant. A class without such functions lists none (`.size` is
0). methods(T) of a type that is no class is an error, as members(T)'s is. Like members(T) it is read only where it is
written: a program that does not use it pays nothing.
*ownMembers(T)* (kovarex, 2026-11-25, for the game's prototype explorer: each class's rows from its own members, its
base's rows from the base's own, `Values::addMembers<super>`): members(T) without the bases' members, the non-static data
members T itself declares, in declaration order, in the same forms (for constexpr, `ownMembers(T)[i]`, `.size`,
`ownMembers(T)[i].type` written as a type) and with the same descriptors (`m.name`, `m.offset`, `object.[m]`, ...): a walk
of a class's own members instantiates nothing for an inherited one. A class that declares none lists none. Spec
kpp/reflection_own_members. *Access through a descriptor* (same day): `object.[m]` reads the member its descriptor names
whatever its access. members(T) and ownMembers(T) list private and protected fields, and the descriptor is the permission:
a generic function in another class (the explorer's Values) reads a class's private fields without a friend line per class.
Until then the access checker refused it ("X::f is private, named in ...") for a class the resolver walked, and let it
through for one whose walk was left to the code generator (a class with bases). Spec kpp/reflection_reads_private_members.

**8.4 Real enums**, the proposal's syntax with the inner brace block for the values:
```
enum class Direction : u8
{
  { North, East, South, West, None }
  bool isVertical() const { return this == North || this == South; }
};
Direction::count                       // 5
for (Direction d : Direction::values)  // iteration, in declaration order
d.str()                                // "North"; a user-written str() replaces the generated one
Direction::fromStr("North")            // Optional<Direction>
Direction::UnderlyingType(d)           // its number, as u8: the underlying type, written or int (2026-11-16)
switch (d) { case Direction::North: ... } // exhaustive, no default; an invalid value aborts
```
Inside the enum's methods `this` is the value and the enumerators are in scope unqualified.
An `enum class` of kpp source written as C++ writes it, without the values' own block (`enum class BuildMode : u8
{ Normal = 0, Forced = 1 };`), is the same kpp enum (kovarex, 2026-11-21: "The C++ style should be equivalent, it is
basically the same kind of enum, just without extra brackets, as the enum didn't need any extra methods manually
defined"): count, values, str(), enumeratorName(), fromStr(), UnderlyingType, the exhaustive switch and the abort on a
value outside the enumerators. Until then only the block made a kpp enum, and 883 of the game's 885 enum classes had
no str(). Not an unscoped `enum`, C's, an imported header's or one whose enumerators a macro writes. Specs
kpp/enum_class_written_as_cpp_is_a_kpp_enum, enum_class_written_as_cpp_switch_names_every_value.
Comparison, copying and `switch` work on the value; the underlying type is explicit or `i32`.
A method that is not const changes the value it is called on, as a class's method changes its object
(`void turn() { this = Direction(...); }`, then `d.turn()` changes d); a const method's `this` is const, and
a method that is not const is not called on a const value (kovarex, 2026-11-11: "assigning to this means
changing the value of this, as when you assign a reference of an object"; until then a call passed a copy and
the assignment changed a copy of that, silently). Specs kpp/enum_method_changes_the_value_it_is_called_on,
enum_const_method_assigning_this_is_error, enum_method_not_const_on_a_const_value_is_error. A static data
member declared in the enum and defined after it (`const std::Array<Dir, 2> Dir::vertical = {...};`) is that
member, as a class's is (2026-11-11: the definition was another variable, and the member read zeros, silently;
spec kpp/enum_static_member_defined_after_the_enum).
An enum may declare constructors, as a class does (kovarex, 2026-11-11, on the Direction class turned into
an enum: "Direction class had default constructor to set the direction to none"; `Direction() { this = None; }`).
Its default constructor makes every value of it that has no initializer, wherever kpp would make it zero: a
local, a global, a static, a member, an array's elements, `E()`, `E{}`, `return {};`, new and new[], a
container's new elements, the members of an aggregate its braces leave out. One with parameters makes `E(args)`,
`E x(args);`, `E x{args}` and a member initializer's `m(args)`; `this` is the value made, as in its methods. `this`
starts as the zero, so a constructor that assigns it on some paths only makes the zero on the others (2026-11-23: the
storage's old bytes, the game's ActivationType read garbage; spec kpp/enum_constructor_starts_from_zero).
`E(x)` of one number or enumeration value stays the conversion, so a constructor taking one is an error at its
declaration, as is a member initializer (an enum has no members). An enum that declares constructors and no default one
keeps its implicit default constructor, which makes the zero value, as a class keeps its own beside its other
constructors (design.md 29; kovarex 2026-11-21: the game's RailLayer, with `RailLayer(Deserialiser&, bool load = true)`,
had no default value; until then such a value was an error); `E() = default;` writes that implicit one out (it was
"codegen does not support a defaulted function without its object"); a value made without an initializer of an enum whose
default constructor is deleted is an error. A conversion operator converts the value as a
class's converts its object (`operator bool() const`, explicit unless marked implicit: a condition, `!`, `&&`,
`||`, `?:`, a cast). Every kpp enum has the generated `const char* enumeratorName() const`: the enumerator's
name, or null for a value that is none (`str()` gives "?"); a hand-written one replaces it. Every enum with
`isValid()` has the generated `template<class X> E checkValid() const` (kovarex, 2026-11-21: "The pattern of throwing
when it is not valid is very often repeated, with the message always specified in its own way"): the value when it is
one of the enumerators, else a throw of `X("Invalid <qualifiednameof(E)> value: <its number>.")`, so a loader writes
`Distraction mode = Distraction(value).checkValid<RuntimeError>();`; a hand-written checkValid replaces it. A union
enum's Tag has it as well (2026-11-22: UpgradeIDBase's `Tag(raw).checkValid<DeserialiserException>()` found it missing;
kpp/typed_union_tag_check_valid). In an enum's
member function template, as in its other methods, `this` is the value (until then a pointer there). Specs
kpp/enum_check_valid, enum_member_template_this_is_the_value. The constant
evaluation runs an enum's constructors as a class's, `this` the value: `E()`, `E(args)`, `{}` and a member
without an initializer are constants, and a constant global holding one is constant data, as one holding C++'s
Direction with its constexpr default constructor was. It runs the enum's other methods too (2026-11-12, thread
B's report: `Dir::East.turned()` and `d.turn()` were no constant), `this` the value: one that is not const changes
the value where it was called on. Specs kpp/enum_constructors, enum_constructors_everywhere,
enum_constructor_in_constant_evaluation, enum_method_in_constant_evaluation, enum_conversion_operator,
enum_enumerator_name, enum_deleted_default_constructor_made_without_initializer_is_error, enum_with_constructors_keeps_its_implicit_default, enum_defaulted_default_constructor_makes_the_zero,
enum_constructor_taking_one_number_is_error, enum_constructor_member_initializer_is_error.
An enum's member operators are its operators, as a class's are (2026-11-12, thread B's report: with
`Dir operator+(const Dir&) const` in the enum, `a + b` was typed int32 and codegen refused it, and in a constant
the built-in `+` added the two values, silently): binary, compound (`a += b` changes a), unary, in a constant too.
They rank with the free ones as a class's do (Walker::operatorFunction). Spec kpp/enum_member_operator.
Done 2026-10-24: the brace block, methods with `this` as the value, `count`, `values`, the
generated or hand-written `str()`, `switch` without `default` that must name every value (a
compile error otherwise) and aborts on a value outside them; `nameof(x)` from 8.3. A plain C++
`enum class` without the inner block keeps the C++ rules. Done 2026-10-25: `fromStr(const char*
text)` returns `Optional<E>`; the compiler declares it on every kpp enum and lowers it to the
library's `enumFromStr<E>(text)` (stdlib/core/Optional.kpp), which walks `E::values` comparing
`str()`; a `String` passes its `c_str()`, and a hand-written `fromStr` replaces the generated one.

*isValid()* (kovarex, 2026-11-20: "a way to check that the loaded value is correct (one of the available values)"
after loading an enum from a deserialiser; "Lets not do fromUnderlying then, and just have method to check the value
in the enum"): every kpp enum, every `enum class` written in kpp and a typed union's Tag have the generated `bool
isValid() const`, true when one of the enumerators has the value (gaps and enumerators of one value too, a value of
an enum with no enumerators never), false for any other; a hand-written one replaces it, as `str()`'s does. `E(x)`
stays the plain conversion that checks nothing: about 250 of the game's conversions make values outside the
enumerators on purpose (sentinels such as `LuaEventType(-1)`, enums used as typed numbers such as `Color32`).
`[[c]]` and imported C enums have none (under C's rules every number of the type is a value). Its body is a switch
on the value, which LLVM makes a range check or a bit test; the constant evaluation runs it. Spec kpp/enum_is_valid.

An enumerator of a scoped enum is named through its enum outside the enum, in a case label too
(kovarex, 2026-11-07: "for readability and simplicity ... for now, this is a simple rule"):
`case Direction::North:`, no bare label on a switch over the enum and no `.North` shorthand. Inside the
enum's own methods `North`, `Direction::North` and `This::North` (23c) all name it. A bare one outside is
the error "'North' is not declared (...): write `Direction::North`, not `North`" (spec
language/scoped_enumerator_needs_its_enum;
the game has none, as kpp never accepted one).

**Every enum is scoped** (kovarex, 2026-11-18: "Ok, lets do it", the end state of "No plain enums" below; deferred
2026-11-19: built and pushed as 2e0355dbd with the game's three branches rewritten (wube/Factorio #8805-8807), then
reverted, kovarex: "too many changes now, and I prefer to do it later once all enums are class first". The order now:
first every enum written in kpp becomes `enum class` (the game's plain ones by the same reference-qualifying rewrite),
the question of the `class` keyword after that. The prerequisites below stay built.) The proposal:
kpp has `enum` and `union enum` only, with today's class rules: an enumerator is `E::X` (in a case label too), a
union's alternatives `U::Tag::X` outside its subscript, no implicit conversion to an integer, no arithmetic and no
comparison with one. `enum class` and `union enum class` become errors (no alias). C's rules stay for imported C
headers and for an enum marked `[[c]]` (converted C libraries, kpp-written mirrors of C APIs). An enum indexes an
array, `E::count` sizes one; a bitmask enum becomes `flags` (27); a class holding only an enum
(`class X { enum Enum {...}; }`) becomes the enum. Underlying types stay exactly as they were (enums are saved).
In steps: the prerequisites below (built), then the switch with the stdlib, tests, converter and the game's
branches (wube/Factorio kpp, kpp-2.1.24, kpp-2.1.25) rewritten in lockstep. std::Vector takes a scoped enum's index as
std::Array does (kept from the switch).

*`[[c]]`* (built 2026-11-18): `[[c]] enum Mode {...}` or `enum [[c]] Mode {...}` written in kpp keeps C's rules, as
an imported C header's enum does: its enumerators in the scope around, converting to integers. On an `enum class`
it is an error ("[[c]] gives an enum C's rules, which an enum class does not have"). `--plain-enum-warnings`
skips it. Specs kpp/c_enum_attribute, kpp/c_enum_attribute_on_enum_class_is_error.

*An enum indexes an array* (built 2026-11-18): a value of a scoped enum indexes a built-in array (`int
counts[Color::count]; counts[Color::Green]`), read and written, in a constant too, as its number does; a debug
build checks it against the array's bound ("the enum index is outside the array"). std::Array takes one by its
`operator[](E)` (a scoped enum's, with Array's own assert; a C enum converts to the index as before: 034272dea took every
enum there, which the constant evaluation does not run yet, and the game's LED key tables stopped being constants, spec
kpp/c_enum_indexes_array_in_constant). A pointer is not indexed by
one, nor is any other container: a cast says what the number means there. Spec kpp/enum_indexes_an_array.
`--plain-enum-warnings` no longer counts a typed union's `u[Name]` as an array's index nor `u == U::Name` as a
comparison with an integer (spec language/plain_enum_warnings_skip_c_enums_and_typed_union_uses).

**No plain enums** (kovarex, 2026-11-07: "plain enums are not nice"; decided, not built): kpp code has only
`enum class`; imported C and C++ headers keep theirs. As with the other rules, the error comes behind a flag
first, counted, then the converter's rewrite, then the error by default. `--plain-enum-warnings` (built) lists
each plain enum in kpp code and each use of its enumerators by kind ("Solid of Flags used in a bit operation
(the enum at PATH:LINE)"). The game (tests.cmd's build, Factorio 4c178a5b915): 208, 115 in src, 79 in libraries
(converted C: Lua, stb, trio, StackWalker), 13 in tests, 1 in the stdlib (Win32.kpp); by their heaviest use,
144 only as their own type (14 nameless), 20 flags in bit operations, 20 an array's index or size, 24
integers otherwise (Lua's opcode tables). Uses: 498 in bit operations, 466 in arithmetic, 375 as an index, 177
compared with an integer, 40 as an array's size, 16 converted. The form each kind converts to is a proposal
with C and the coordinator (enum class with its C++ underlying type, flags with bit operators, `count` for
array sizes, named constants for nameless ones and opcode tables). Spec language/plain_enum_warnings_mode.

An enumeration of a class template belongs to its instance (2026-11-06): the type carries the
instance's arguments, so `enum : T`, `sizeof`, promotion, overload ranking, a bit field, `count`,
`values`, `kppEnumeratorName` and `UnderlyingType` read the argument's type and the instance's
enumerators (GlobalScope::underlyingOf, one answer for the checker and the code generator). One in a
function's body is a copy of that instance's, whose walk keeps what its arguments make the underlying
type. Off Windows one without a fixed type is as wide as that instance's enumerators; on Windows it
stays int, as MSVC's is (clang's MSVC target widens it: not followed). Its methods, `str()` and
`fromStr()` are the instance's: a call passes the enumeration's type with its arguments as the class
type, its body is typed and emitted per instance (2026-11-07; a compile error before). Specs
language/enum_underlying_type_from_template_parameter, enum_local_to_a_template_instance,
enum_wider_than_int_in_a_template, kpp/enum_of_a_class_template_instance and enum_method_of_class_template.

An enumeration may be a template (kovarex, 2026-11-21: the game's NamedBool, `template<class Tag> enum class
NamedBool : u8 { {False, True}; ... };` in place of a class wrapping an enum). C++ has none; each instance is a type
of its own, as an enumeration of a class template's instance is (above, the same machinery: the type carries its
arguments), so `NamedBool<A>` and `NamedBool<B>` overload, a static method called through an instance or its alias
(`DragBuild::fromBool(b)`) is that instance's and returns it, and a function template deduces Tag from
`const NamedBool<Tag>&`. Inside its body the name alone is the instance it is in. Named without arguments outside it,
or with the wrong number, it is no type (a compile error). Spec kpp/enum_template.
Neither instance converts to the other without a cast (`DragBuild d = PlaySound::True;` is an error, as between two
enumerations; until 2026-11-22 codegen compared only the declaration and let it through). Spec kpp/enum_template_instances_do_not_convert.

**8.5 Typed unions**, the proposal's `union enum`: an enum whose every value carries a typed
payload, stored as the tag plus storage for the largest alternative.
```
union enum Property : u8
{
  { {Integer, int}, {Double, double}, {Text, std::String}, {Comment, std::String} }
  std::String str() const;
};
Property p;
p[Integer] = 5;                        // sets the tag, constructs the value (destroying the old one)
if (p == Property::Integer) use(p[Integer]);   // p[Integer] on another tag: release_assert
switch (p) { case Integer: return std::format("{}", p[Integer]); case Text: return p[Text]; ... }
```
An alternative is written `{Name, type}`, the tag first as an enum's enumerator is (kovarex 2026-11-17, with no
transition period: until then it was `{type, Name}`, now an error, "expected the name of the alternative: an alternative
is written {Name, type}" at a keyword type, "expected ',' between the name and the type" at a qualified one, and the
type not declared at a name; spec kpp/typed_union_type_first_is_error). Alternatives are listed by `alternatives(Property)` for reflection. `InputAction`,
`EditorAction`, `NetworkMessage`, `UpgradableEntity` in Factorio are this shape.
Done 2026-10-25: `union enum` with methods; `p[Integer] = v` (the value first, which may read what the
union holds; the alternative held takes it by its operator=, as std::variant, and another is
destroyed and the value constructed: kovarex 2026-11-06; the rule below), `p[Integer]` (a release_assert on another tag), `p == Integer`,
`switch (p)` (exhaustive, as for a kpp enum), copying, assignment and destruction following the
tag. Decided on the way: a default-constructed union holds its first alternative,
default-constructed; the tag type is the nested kpp enum `Property::Tag` (so `tag.str()` and
`Property::Tag::count` exist), and the alternatives' names are in the union's scope, as unscoped
enumerators. The parser desugars the union to a class with the tag member and an anonymous union
of the alternatives; the compiler adds the tag-aware operations. Not yet: a generated `str()`.

Decided 2026-10-28 (proposed for the converter's mapping of `std::variant` to named typed unions:
the game constructs them from values and saves and loads them generically; approved as written),
done 2026-10-29:
- *From a value.* `U u = x;`, `u = x;`, `return x;` in a function returning U, and x passed for
  a `U` (or `const U&`) parameter set the alternative whose type is x's type without references
  and `const`, when exactly one alternative has that type: `AIState next() { return
  Patrolling(...); }`. No other conversion takes part (an `int` does not set a `double`
  alternative), and a type two alternatives share (`{Text, String}, {Comment, String}`) is a
  compile error naming both (write `u[Text] = x`). A function's value is its pointer, as `auto` takes it: `Callback c =
  isEven;` sets the alternative of type `bool(*)(i32)` (2026-12-02, as std::variant's converting constructor does; no
  alternative can be a function; OpenTTD's newgrf_act14 tables of handlers; spec
  kpp/typed_union_from_a_function_sets_its_pointer_alternative).
- *`alternatives(U)`*, as `members(T)` (8.3): U's alternatives in declaration order, for `for
  constexpr`. An alternative `a` has `a.name` (a string literal), `a.type` (usable where a type is
  written) and `a.tag` (its `U::Tag` value; `int(a.tag)` is its index); `u[a]` and `u == a.tag` are
  `u[Name]` and `u == Name` for it.
- *`u.tag()`*, generated like `str()`: the `U::Tag` value held (`U::Tag::count` already exists).
- Setting by index needs nothing more: `for constexpr (auto a : alternatives(U)) if (index ==
  int(a.tag)) { a.type value; load(value); u[a] = move(value); }`. The variants' save and load in
  SerialiserHelper/DeserialiserHelper become one override each, written this way.
Decided on the way: the tag data member is internal (`__tag`), so that `tag()` is the method. In
a `for constexpr` body over a value variable `a`, `a.type` is read as a type wherever one may be
written (`a.type value;`, `a.type()` constructs one, `Vector<a.type>`); a member descriptor of
`members(T)` has `m.type` too. The two errors are compile errors: "the typed union D has no
alternative of type int32", "a String is ambiguous for the typed union D: its alternatives Text
and Comment both have that type". Overload resolution ranks the conversion from a value like a
converting constructor's.
Spec snippets: kpp/typed_union_from_value, kpp/typed_union_alternatives.
*A switch over the alternatives* (kovarex 2026-11-17, for InputAction's save and load: one generic switch each instead
of a case per action): `a.tag` is a constant expression, so it labels a case of a `for constexpr` in a switch's body
(8.2), decides an `if constexpr` and initialises a constexpr variable or a template argument:
```
switch (this.tag())
{
  for constexpr (auto a : alternatives(InputAction))
    case a.tag: output << this[a];
}
switch (InputActionType(index))   // a tag read at run time
{
  for constexpr (auto a : alternatives(InputAction))
    case a.tag: this[a] = load<a.type>(input);
}
```
An alternative needing other code is an `if constexpr (a.tag == InputActionType::Build)` in the body, braced with its
label (`{ case a.tag: ...; ... }`). A tag labelled twice (by hand and by the loop) is the error a value twice is.
Until then `a.tag` was a constant only to codegen's own reads (`u[a]`, `u == a.tag`), and a case label, an if
constexpr condition or a constexpr variable reading it were errors. Specs: kpp/typed_union_switch_over_alternatives,
kpp/typed_union_switch_over_alternatives_twice_is_error.

*Every alternative: `u[]`* (kovarex 2026-11-22, for the hand-written switches of UpgradeIDBase and the like, `case
Entity: this[Entity].save(output); case Item: this[Item].save(output);`, one of which read `this[Item]` in its Entity
case; options study S-A, U1, R1, V1). `u[]` repeats the statement it is in once per alternative of the typed union u,
in a switch on u's tag, `u[]` being that alternative's value (`u[a]`):
```
void save(Serialiser& output) const { output << this.tag(); this[].save(output); }
const PrototypeBase* getPrototype() const { return this[].getPrototype(); } // each alternative's pointer converted
std::String describe() const { return ::describe(this[]); }                // the overload of each alternative
```
- *Where:* an expression statement and a return are each case's statement. The initializer of one variable of a
  written type (`i64 w = u[].weight();`) and an if's or while's condition are a lambda's switch called in their place,
  the variable's type (or bool) its return type, so each alternative's value converts to it. An `auto` variable is an
  error for now ("write the variable's type"): a deduced lambda's return type from returns in a `for constexpr` is
  void (pending language/lambda_return_type_from_for_constexpr). Anywhere else (a for's header, a switch's condition:
  the parser's error; a default argument, a member's initializer: the checker's) is an error. One statement is for one union: `u[].a + w[].a` is an error, `u[].a + u[].b`
  reads one alternative twice.
- u is evaluated once, before the switch (`get()[].bump()` calls get once), bound as `auto&&`; const follows it, so a
  const u's alternatives are const and overloads are chosen per alternative and constness.
- A void alternative is the void value (`out << u[]` takes an `operator<<(Out&, void)`); a member of it is an error.
- *Ends a path* (section 7, item 8: control reaching the end) where its statement does in every alternative:
  `return u[].f();` and a throw end it, `u[].f();` does not, so `int value() const { this[].get(); }` is "control can
  reach the end of value" (2026-11-23; it was accepted). A call that is `[[noreturn]]` per alternative is not judged.
- *One error* when the statement is not valid for some alternatives, never the switch's: "not all of UpgradeID's
  alternatives have the member save: Fluid (FluidID) and Nothing (void) have none; Entity (EntityID) and Item (ItemID)
  have it" when a member is missing, otherwise "u[] is not valid for every alternative of U: Second (B): <its error>
  (valid for First (A))", ten alternatives named at most. `x[]` of a value that is no typed union is an error.
- The parser writes the statement as `{ auto&& __kpp_unionN = u; switch (__kpp_unionN.tag()) { for constexpr (auto
  __kpp_alternativeN : alternatives(__kpp_unionN)) case __kpp_alternativeN.tag: S } }`, S the statement with each u[]
  `__kpp_unionN[__kpp_alternativeN]` (alternatives of a generated variable: its type's), and reads it again; the
  checker gathers each alternative's errors of that loop into the one error. Its code is the hand-written switch's
  (the study's measure: the same IR). Format mode reads `u[]` as written. Not yet: `u[A, B]`, some alternatives alone.
Specs: kpp/typed_union_every_alternative, kpp/typed_union_every_alternative_missing_member_is_error,
kpp/typed_union_every_alternative_invalid_is_error, kpp/typed_union_every_alternative_of_no_union_is_error,
kpp/typed_union_every_alternative_placement_errors, kpp/typed_union_every_alternative_outside_a_statement_is_error;
tests/format/typed_union_every_alternative.kpp.

*An alternative of type void* (kovarex 2026-11-17, for InputAction's 61 actions without data, which held an empty
InputActionNoData): `{Stop, void}` carries no value. It is built from its tag alone (`Action(Action::Tag::Stop)`, a
tag read at run time too) or as the first alternative's default, and is held, switched on, copied, moved, assigned and
compared like any other (two unions holding the same void alternative are equal). `u[Stop] = void()` sets it (kovarex,
2026-11-17), the alternative held destroyed and the union's own members kept, as `u[Move] = value` keeps them: InputAction's
loading sets its tick and player first, then the action (`this[a] = void()` in generic code). Its descriptor's `a.type`
and `VariantAlternative<I, U>` are void. `u[Stop]` read is the void value (option A, kovarex 2026-11-17: void is a
value), so `out << u[a]` over every alternative takes an `Out& operator<<(Out&, void)` and generic code needs no `if
constexpr`; `std::isSame<a.type, void>` still tells it. A value assigned to it and `void()` assigned to an alternative
that has one are errors.

*void as a value* (kovarex 2026-11-17, option A; docs/differences-from-cpp.md). `void()` is the one void value. A
function may take a parameter of type void beside others (`int count(int a, void, int b)`, `Out& operator<<(Out&,
void)`), and an argument of type void (`void()`, a call of a void function, a void alternative) is passed to it,
evaluated first; a lone `(void)` still means no parameters, as in C. Codegen passes LLVM's empty struct, `{}
zeroinitializer` (Emitter::parameterType); lambdas and function pointers take one as functions do. No reference to void
exists: a void argument fails the deduction of a `const T&` or `T&&` parameter (2026-11-17: the game's Serialiser has a
`template<class T> operator<<(const T&)`, which took `output << this[a]` with T void beside its `operator<<(Serialiser&,
void)`). Spec: kpp/void_value. A typed union indexed with a tag known only at run time (`this[type] = void()`) is an
error naming the switch to write (kpp/typed_union_indexed_with_a_runtime_tag_is_error); until then codegen's "indexed
with something other than one of its alternatives". The parser stores it as an empty class of the union's own (`__Void`, one byte in the
storage the other alternatives share), so no part of layout, building or destruction sees a void field. Until then
`{Stop, void}` stopped on "codegen does not support sizeof void". Specs: kpp/typed_union_void_alternative,
kpp/typed_union_void_alternative_set_with_value_is_error.

Decided by kovarex 2026-10-31: *from a tag and a value*. Several tags may carry the same type, as
before (many InputActions with the same data, told apart by the tag); construction from a value
alone works only when exactly one alternative has that type, and is an ambiguity error
otherwise. An explicit construction from (tag, value) constructs that alternative directly:
`U(U::Text, x)`, `U u(U::Int2, 7);`, `return U(U::Comment, s);`, with no default construction of
the first alternative first (so it works for a union whose first alternative is not
default-constructible). Constructor arguments are taken in place: `U(U::Pos, 1, 2)` constructs
the alternative from them. The tag is a constant (a tag read at run time is an error). Specs:
kpp/typed_union_from_tag_and_value, kpp/typed_union_from_tag_and_value_errors.

Decided 2026-10-29 (the converter's std::variant ordering, asked by the coordinator): *comparisons*
are std::variant's. `a == b` holds when both hold the same alternative and its values are equal
(`!=` is its negation); `a < b`, `>`, `<=`, `>=` and `<=>` order by the alternative held, in
declaration order, then by the values of it (their `<=>`, or their `==` and `<`). A union's own
operator takes precedence; a class whose defaulted `==` or `<=>` has a typed union member compares
it so. A union whose alternatives are each void or one integer compared by value (an integer, an enumeration over one, a
class with no base whose one data member is such and fills it, compared by a defaulted `==` and, for an order, a
defaulted `<=>` and unsigned), none kept on the heap, compares as one integer, `((tag + 1) << W) | value` with W the
widest alternative's bits, a narrower one's value its own low bits of the storage (the game's QualityID is a u8 beside
u16 IDs), a void alternative's value 0 and a valueless union's key 0: the same answers, no branch (kovarex, 2026-11-25, so that
the game's SignalIDBase, a hand-packed u32 of a type and an ID index, can be a union enum without a slower `<=>`; spec
kpp/typed_union_plain_alternatives_compare_as_one_integer). `VariantAlternative<I, U>` is the type of the I-th alternative (a built-in of the
compiler's, as std::variant_alternative_t). Spec snippets: kpp/typed_union_comparisons,
kpp/typed_union_variant_alternative.

The converter's union for a std::variant has std::variant's API for the code it does not rewrite: `get<T>()`,
`holds<T>()`, `getIf<T>()`, `emplace<T>(args...)`, `index()`, and since 2026-12-02 `size` (its number of alternatives)
and `get<I>()` (`&`, `const&` and `&&`), what the stdlib's visit, variantSize and get<I> read: a std::visit whose
variant the converter cannot tell (it writes the others as a switch over the alternatives) visits the union as
std::visit does. Until then the stdlib's visit, chosen by the union's index(), was "the constexpr variable count is no
constant" (OpenTTD: 4 calls; cppinput variant_visit_the_converter_cannot_tell_visits_the_union). A union written in
kpp has none of them, and visit or get of it is an error (kpp/typed_union_variant_api_is_error).

`u[Name] = x` and `u = x` are std::variant's assignment ([variant.assign]):
- x is evaluated first, a temporary `T(...)` included: it may read what the union holds, directly or
  through a reference, and if that throws the union keeps its alternative.
- The alternative held takes x by its operator= (for x of another type the one the checker chose
  for it, as `get<T>(v) = x`).
- Another alternative goes, and the new one is built in its place from x. Where building it from x
  can throw and the class's move cannot, a temporary of the class is built before anything goes, and
  moved: such a throw leaves the union as it was.

As for std::variant, an x that refers into the alternative held is gone when x goes to the place
itself: `u[Name] = move(u[Other].member)`, a copy that cannot throw, a class whose move can. A class
with no copy or move constructor cannot be assigned a value of its own class (a compile error;
std::variant refuses it too).

*Built in place.* No assignment builds an alternative where it stays, as the value comes first. A
class that must not move (the game's Targeter, registered with the deserialiser while it loads) is
built by the union's destructor and placement new from a tag, which is std::variant's emplace:
`u.~U(); new (&u) U(U::Name, T(input));` or `new (&u) U(U::Name, a, b);`, with no move, whichever
alternative was held, which goes first (the arguments must not refer to it). The converter's
generated `emplace<T>(args...)` and the game's loading are written so. Until 2026-11-06 `u[Name] =
T(...)` was built in place when the union held another alternative, the held one destroyed before
the value was evaluated: reading it directly stopped on the alternative check, and reading it
through a reference silently read the destroyed object, printing empty strings (thread B; specs
kpp/typed_union_new_alternative_reads_the_held_one, kpp/typed_union_value_reads_the_held_one_through_a_reference,
kpp/typed_union_value_of_another_type, kpp/typed_union_alternative_built_in_place,
kpp/typed_union_assigned_class_that_cannot_move_is_error).

`a = b` of two unions is std::variant's too: the same alternative by its operator=, another by the
rule above, for b's alternative as a value to copy or move.

A union whose new alternative's construction throws once the held one has gone (`u[C] = x` or `a =
b` by the rules above) holds none, as std::variant's
valueless_by_exception: its tag is `Tag::count` until an alternative is built, it is destroyed as
holding nothing, a copy of it is valueless too, it equals only a valueless union and orders before
every other, and `switch` on it aborts as on any invalid enum value. `u = u` keeps u. (2026-11-06,
E's battery: the tag was set first, and the never-built alternative was destroyed later; specs
kpp/typed_union_alternative_that_throws_is_not_destroyed, kpp/typed_union_valueless_and_self_assignment.)

*Data members of its own* (kovarex 2026-11-16, for the game's InputAction: its update tick and player index
beside the action's payload). Data members declared in the union enum's body are built by their default
member initializers before the alternative, copied, moved and assigned before it, and destroyed after it,
as any class's members; traits (trivially copyable, default constructible, nothrow) count them. They are
laid out first, then the tag, then the alternatives' storage, so members and tag share one head as a
hand-written tagged union has them: `union enum InputAction : u16 { {...} u64 updateTick; u16
playerIndex; }` with 112 bytes of alternatives is 128 bytes (the tag first made 136: `tag 2, pad 6`
inside the union and `pad 6` after the members). The debugger shows them before `[tag]`. Until
2026-11-16 the members were left out of every one of these operations (a copy's tick was garbage) and
laid out after the storage. A constructor of the union's own (not a copy or move constructor) builds the members by its
initializers, then the first alternative, default-constructed, before its body, which may set another
(`this[Text] = ...`, the game's loading constructors); a delegating one builds the whole union by the
one it names (`: Action(Action::Count, n)`); from the body on, an exception destroys the alternative held
then and the members (kpp/typed_union_own_constructor). A constructor of its own taking the value comes
before the alternative of the value's type. What is not decided yet is an error, never a silent wrong answer:
- A copy or move constructor, destructor or assignment operator declared in a union enum ("the typed
  union X declares a destructor: ..."): the union's own copies, destruction and assignment are the
  compiler's, which would never call them.
- The built-in `==` and `<=>` of a union with members of its own ("... which the built-in == would
  leave out: declare its operator=="), as std::variant's compare the alternative alone.
Specs: kpp/typed_union_data_members, kpp/typed_union_data_members_before_tag,
kpp/typed_union_own_constructor, kpp/typed_union_own_copy_constructor_is_error, kpp/typed_union_own_assignment_is_error,
kpp/typed_union_own_destructor_is_error, kpp/typed_union_data_members_compared_is_error.

*Assignment and conversions* (2026-11-16, found moving the game's InputAction onto a typed union): an
alternative whose class has no usable operator= (a const member, a deleted operator= as CargoDestination's)
is destroyed and built anew from the source's, so the union stays copy and move assignable (the traits say
so); a constructor of the union's own taking a tag read at run time is called as any constructor (a
constant tag first, with no own constructor taking the arguments, builds that alternative); and a value of
another type converts to the union by its own converting constructors or the value's conversion operators
(`implicit operator InputAction()`) when no alternative has its type. Specs:
kpp/typed_union_assignable_with_alternative_without_assignment, kpp/typed_union_from_conversion_operator.

*`union enum class U`* (2026-11-16, for InputAction, whose 358 named constructors `InputAction::Build(...)`
have the names of its actions): the alternatives' names are in `U::Tag` alone, as an enum class's
enumerators, so U's own members may take them. `U::Tag::Count` is the tag (`u[U::Tag::Count]`,
`u == U::Tag::Count`, `case U::Tag::Count:`, `U(U::Tag::Count, 3)`), and an alias (`using InputActionType =
InputAction::Tag;`) names it as the game did. Spec: kpp/typed_union_scoped_tag.

*The subscript names its alternatives first* (2026-11-18, kovarex's AddPinParameters as a union enum class, whose
alternative SpacePlatformHub is also a class of the game's): in `u[Name]` a lone name that is one of u's alternatives
names that alternative before any other lookup, in a `union enum` and a `union enum class` alike, as a case label of a
switched plain enum names its enumerator. A class, function or another enum's enumerator of that name in scope does not
take it; a variable or parameter of that name is an error ("'Hub' in the subscript of the typed union Pin names its
alternative Hub and also a variable in scope: write `Pin::Tag::Hub` ..."), never one silently chosen. The subscript
takes a tag of the union's own (`U::Tag::Name`, the name alone, `a` of `alternatives(U)`, a constant of type U::Tag) and
anything else is an error ("the typed union Pin is indexed with a value of type int32 ..."). Until then the name was
looked up first and the alternative tried only when nothing was found: a class of that name was codegen's "indexed with
something other than one of its alternatives", and an integer constant or another enum's enumerator chose the
alternative of its number, silently (`p[Side::Left]`). Case labels and `U(Tag, ...)` keep the scoped rule: a union enum
class's tag is written `U::Tag::Name` there, as an enum class's enumerator is. Specs:
kpp/typed_union_subscript_names_its_alternative_first, kpp/typed_union_subscript_errors.

*Creators* (kovarex 2026-11-17, for InputAction's 657 hand-written `InputAction::CloseGui(data)`): a `union enum class
U` makes a static creator per alternative, `U::Name(args...)`, which builds that alternative from the arguments as
`U(U::Tag::Name, args...)` does (a value of its type, by copy or move, or its constructor's arguments, in place), and
`U::Name()` for a void alternative. A plain `union enum` makes none: its alternatives' names are its own. The parser
writes them at the body's end (a member template forwarding its arguments, std::forward: a static_cast of an array
reference is a codegen gap, pending language/static_cast_forwards_an_array_reference). A member the union declares
with a creator's signature takes its place, as a class's own default constructor or operator= takes the compiler's
(kovarex 2026-11-17): `Name()` for a void alternative, a function of one parameter pack for one with a value. Any other
function of that name is an overload beside the creator (InputAction's `SetCircuitModeOfOperation(EnumType mode, bool
value)` calls it); a data member or alias of that name leaves no room for one. Building from a tag and a pack of one element (`U(U::Tag::X, forward<A>(a)...)`) builds it from that
element, which stopped on "taking the address of a" before. A creator with a value is constrained on its alternative
being constructible from the arguments (`requires (std::isConstructible<VariantAlternative<U::Tag::Name, U>, Args&&...>)`,
2026-11-18), so a wrong argument is an error at the call naming the alternative ("no ResourcePatch takes (MapPosition,
EntityID): the creator builds the alternative ResourcePatch of type ResourcePatchData, and no constructor of it takes
them"), not codegen's inside the creator; isConstructible of a typed union takes its own constructors, a value of exactly
one alternative's type (or converting to it by an operator) and a tag with an alternative's arguments, never a tag alone
(it was an aggregate's). Spec kpp/construction_in_template_instance_without_constructor_is_error. Specs: kpp/typed_union_creators,
kpp/typed_union_creator_declared_by_the_union.

*An anonymous struct alternative* (kovarex 2026-11-18, for InputAction's payload shells, `ActionData::CloseGuiData` named
only as `{CloseRemoteView, ActionData::CloseGuiData}`): an alternative's type may be a struct written in place,
`{Close, struct { Browsing browsing; Sound sound = Sound::Off; }}`. Decided with kovarex's options (1A, then 2D, 3A,
4A as recommended):
- *No name to write* (1A, "it is not really called"): code reads it as `const auto& data = u[U::Tag::Close]`,
  `VariantAlternative<U::Tag::Close, U>` or `a.type`. The parser declares it in the union as the struct `__Alt_Close`
  from the body's tokens, and every printed name (messages, the IR, debug info, the language server's hover and
  outline) shows it as the alternative's: `U::Close` (alternativeStructShown). Completion leaves it out. Two
  alternatives' anonymous structs are two types, even when written alike.
- *Data members alone, one per declaration* (3A): a function, constructor, static member, nested type, alias,
  friend or bit-field in it is an error ("the anonymous struct of the alternative Sized holds data members alone: a
  function is not one (name the struct to give it one)"), as are `int x, y;` and a member its creator could not take
  as written (an array: std::Array). A payload that needs more stays a named struct. It is a struct, so
  `std::isStruct` holds and `members(T)` reads every member.
- *Its creator takes the members as parameters* (2D): in a `union enum class`, `U::Close` is a function (not the
  forwarding template) whose parameters are the members as written, in order, those whose initializers end the list
  with them as default arguments (`= x` as written, `{x}` as `= T{x}`): `U::Close(Browsing::Yes)`. With no arguments,
  where some member has no default, it builds the struct default-constructed, as a named struct's forwarding creator
  does (kovarex 2026-11-18: `InputAction::OpenLogisticsGui()` keeps working as written). The struct itself keeps member-wise construction's rule, a value for every member (design.md 30), so `U(U::Tag::Close, a, b)` and
  `isConstructible` never build it from fewer: the Deserialiser case that rule prevents cannot come back through it.
- *Save and load* are the program's: the game reads such a struct by inspection (`std::isStruct`, `members(T)`), and
  its bytes are a named shell's with the same members in the same order.
- *Format*: on the alternative's line with a one-line body's spaces; a body written over lines is kept as written.
Specs: kpp/typed_union_anonymous_struct_alternative, kpp/typed_union_anonymous_struct_alternative_errors,
kpp/typed_union_anonymous_struct_alternative_named_in_errors; tests/format/typed_union_anonymous_struct.kpp.

*inline(N)* (kovarex 2026-11-16, option D of the InputAction study: "without the inline, everything is
directly in the object, the inline creates the limit"). `union enum InputAction : u16 inline(112)` keeps an
alternative of at most N bytes in the union and one larger on the heap, its storage holding the address;
N is a constant expression (a class template's may use its parameters). Which alternatives are boxed is
decided at layout, by sizeof, and is the same in the resolver's sizeof and the code generator's; the union
is as large as its members, tag and largest inline alternative (at least a pointer). The program never
names the box: `u[Big]` is the value (a `T&`), `a.type` is the value's type and `a.boxed` tells whether it
is on the heap. Building it allocates (malloc, freed if its construction throws, the union holding none
meanwhile); a copy allocates a copy of the value; a move takes the allocation (the value's address stays,
nothing is allocated) and leaves the source holding none, so that reading the source's alternative stops on
the alternative check ("the typed union's alternative was moved from"), never at null; assignment of the
same alternative assigns the value (a source moved from replaces it), `u[Big] = x` assigns the value held
or allocates a new one; destruction destroys the value and frees it; comparison compares values. A union
with a boxed alternative is neither trivially copyable nor trivially destructible (a Vector copies it
element by element), and is no constant (it is made at run time). Not yet: a boxed alternative aligned to
more than 16 bytes (an error), and the debugger shows a boxed alternative as its address. Found on the way,
a silent wrong answer of every class template's typed union: `Holder<Tracked>(Holder<Tracked>::Value, 4)`
was a list of the tag and the first alternative's value, the alternative's constructor never run (the
instance's Tag was not the template's). Specs: kpp/typed_union_inline_boxes_larger_alternatives,
kpp/typed_union_inline_with_members_in_a_vector, kpp/typed_union_template_from_tag_and_value.

**8.6 Tests in the compiler.**
```
test directionIsVertical
{
  check(Direction::North.isVertical());
  check(Direction::East.str() == "East");
}
```
A `test name { ... }` declaration (8.6 had a quoted name; 8.7 made it an identifier) may appear at namespace scope or inside a class (where it
sees private members). `check(expr)` records a failure with the expression text, the location
and the operand values and continues; `require(expr)` ends the test. Tests are compiled only
with `kpp --tests`, which generates the runner (`--run-test <name or file>` selects); without
the switch they cost nothing. Fixtures are ordinary classes constructed in the test.
Done 2026-10-30 (thread G; the runner's details in "Running and testing kpp code"): `kpp --test
FILES [-- runner arguments]` builds and runs them, `--tests` builds them (with `--exe`). The
selection is the runner's `--filter TEXT` (repeatable, `*` matches anything) instead of
`--run-test`, plus `--list` and `--report FILE`. `check` and `require` are statements inside a
test's body only (elsewhere `check` is an ordinary name); a comparison's operand values are
printed when `toString` or a `str()` method can say them. A failing `require`, or an `assert`
inside a test, ends the test by throwing, so destructors run. The build has the constant
`config::tests`, and the program's own `main` is renamed `__kpp_program_main`. `--test` and
`--run` run nothing when the build printed an error, whatever its exit code: a test the parser
could not read would otherwise silently not run (kpp/test_build_error). Not yet: a
compile error for two tests of one name, `--jobs N`.
Spec snippets: kpp/tests_in_compiler, kpp/test_runner, kpp/test_check_values, kpp/test_require,
kpp/test_filter, kpp/test_list, kpp/test_report, kpp/test_in_class, kpp/test_build_error.
8.7 replaces the quoted name: a test's name is an identifier.

**8.7 Suites, fixtures, dependencies and the rest of the checks (decided 2026-11-06).**
kovarex decided this on 2026-11-06 so that the game's tests (Factorio's UnitTest++ fork: 562
`SUITE`s, 7,648 `TEST`s, 1,186 `TEST_FIXTURE`s, 131 `TEST_PARAMETRISED_FIXTURE`s, 69 `DEPENDENCY`s,
13 `TEST_GENERATOR`s, 52,089 check macros) convert to native tests instead of their expanded macros.
Done 2026-11-06:
the names, suites with depends and tags, fixtures, `generate`, the order, the errors across files
(driver::checkTestSuites), the char-pointer error, after a failure, `--exit-on-failure`, `--suite`,
`--skip-suite`, `--tag`, the hooks, the message arguments, `fail` and `requireThrows`/`checkThrows`.
The mixed-sign rule, a call's values and `--jobs` are done too. The parser
writes each test, fixture class and suite registration as tokens it then reads (parseTest,
parseSuite); the runner (compiler/src/tests.cpp) orders the suites when it starts.
```
suite DragBuildingBelt depends DragBuilding, TransportBelt
{
  test GhostForwardsOverObstacle : GameViewFixtureForBelts
  {
    buildEntities(1, "<<<  v  ");                 // the fixture's member
    require(entityAt(3, 1) != nullptr, "row ", 1);
  }
}
```
- **Names.** A suite's and a test's name is an identifier, case-sensitive as every kpp name; there
  is no quoted form (the 8.6 strings are renamed when this is implemented). Suite names are a name
  context of their own: they are found only after `suite` and `depends` (and by the runner), never
  by ordinary lookup, so `suite Beacon` beside `class Beacon` hides nothing. A test's name is
  scoped to its suite: two suites may each have a test `Empty`. A test's full name is
  `Suite.Test`; a test outside a suite keeps `file > test`. Compile errors: two suites of one name
  (a suite is one block in one file), two tests of one name in one suite, a `depends` naming no
  suite, a dependency cycle (the error lists it).
- **Suites.** `suite Name [depends A, B] [tags t1, t2] { ... }` at namespace scope. Its other
  declarations (helper functions and classes) are in a scope of the suite's own, seen by its tests
  only. Dependencies are between suites only. `tags` replace Factorio's `SUITE_MODPACKS`: without
  `--tag`, the runner runs the untagged suites; `--tag t` runs those tagged t.
- **Order.** Suites run in dependency order (Kahn's algorithm; of the suites that are ready, the
  first by name); the **tests of a suite run in the order they are declared in it** (kovarex),
  then the tests outside suites in today's order. The runner computes the order when it
  starts, the same every run, and `--list` shows it. `--shuffle [SEED]` alone changes it: it shuffles within the dependency order
  and prints the seed.
- **Fixtures.** `test Name : Fixture` or `test Name : Fixture(arguments)`: the body is a member
  function of a class derived from `Fixture`, so it names the fixture's members unqualified. The
  fixture is constructed before the body and destroyed after it, also when the body fails; a
  failure or exception while constructing it fails the test with `test failed: creating fixture
  Fixture: <what>` (the body does not run), one while destroying it with `tearing down fixture`.
- **Generated tests.** `generate Name { ... }` in a suite runs when the runner starts and adds
  tests with `addTest(name, function)` (a `String` and a `Function<void()>`): Factorio's
  `TEST_GENERATOR` (one test per save file, per entity pair). They take the generator's place in
  the suite's order, in the order added; their full name is `Suite.Generator.name`.
- **Checks.** `check(expr)` continues after a failure and `require(expr)` ends the test, as in
  8.6; the converter writes `require` for every Factorio `CHECK*` (Factorio's fork ends the test at
  each failed check). New forms: `check(expr, arguments...)` and `require(expr, arguments...)`
  print the arguments after the failure as `println` prints them, C text and a `str()` method too, and
  `?` for a value with no text (Factorio's `_SIGNED` ids, which the converter cannot type);
  `fail(arguments...)` fails and ends the test (`CHECK_FAILED`); `requireThrows<T>(expr)` evaluates
  `expr` inside a try, fails and ends the test unless a `T` (or a class derived from it) is thrown,
  and is the caught exception; `checkThrows<T>(expr)` is an `Optional<T>` and continues. These are
  statements of the language, as `check` is: kpp has no lazily evaluated arguments.
- **Values in a failure.** Besides a top-level comparison's two operands (8.6), a top-level call
  shows its arguments' values, `!call` too, each after its text unless it is a literal (a number, a
  string or character literal, true, false, nullptr; kovarex 2026-11-11): `check failed: isClose(x,
  1.5, 0.01) (x = 1.52, 1.5, 0.01)`, so `CHECK_CLOSE`, `CHECK_BETWEEN` and `CHECK_CONTAINS` become ordinary functions. The
  values are the ones the function took, after their conversions, so the check means what the call
  alone means and each argument is evaluated once; `--report` lists them as `values`. The compiler
  keeps them where the call has them, and a check that passes runs nothing for them, except that a
  class by value is copied bytewise first (the callee may change it). So what a reference parameter
  shows is the object as the call left it; a class by value with a destructor has no value (the callee
  destroyed it), nor has an `InitializerList`; a null pointer shows `null`, an argument left
  to its default is not listed, and a `char*` is read as C text. A call of a function or a member
  function has them; a call through a pointer or of a closure has none. The checked call is not
  inlined by kpp. Its cost, measured on the game's tests (52,089 checks, 2026-11-07): kpp of
  1dd08930 against the same with call values, one converted tree and stdlib, tests.cmd's build
  command from scratch, interleaved, each run after 20 s of load under 10%: the build 19.5 s (19.8,
  19.5, 19.5) against 19.2 s (19.3, 19.2, 19.2), factorio-test.exe 522,752 bytes larger (0.37%),
  and the 9,501 tests in 16 shards (suites.py --shards 16) 67.4 s (67.4, 67.4) against 67.7 s
  (68.4, 66.9): no difference beyond the noise.
- **Values are shown only when every one prints** (kovarex, 2026-11-11): a value prints through
  kpp's toString convention (its type's `appendTo`, design.md 14, or else its `str()`; a number, a
  bool, a character, text, a null pointer). When one of a comparison's operands or of a call's
  arguments cannot print, or has no value, the failure shows the expression and its location
  alone: `check failed: takesOpaque(o, nullptr, nullptr)`, never a `?` or one side. The standard
  library's containers print later (no `appendTo` yet).
- **Integers in a check compare by value.** Inside `check` and `require`, a comparison of a signed
  and an unsigned integer compares their values (`std::cmp_equal`'s rule): `check(-1 ==
  4294967295u)` fails, which outside a check (design.md:1029, the signed side converted) is true.
  It keeps `CHECK_EQUAL`'s meaning. The rule covers the comparison that is the check's whole
  expression: nested in one (`check(!(a == b))`, `check(a == b && c)`) it is C++'s, as a game's
  `CHECK(a == b && c)` always was.
- **Char pointers in a check.** Inside `check` and `require`, `==` or `!=` between two char pointers
  (`const char*`, `char*`, or one of them and a string literal) is a compile error, "compares
  addresses: write StringView(a) == b, or cast to (const void*) to compare the addresses":
  Factorio's `CHECK_EQUAL` compared their text (`strcmp`), and the converter, which has no types
  in test bodies, writes `require(a == e)` for every `CHECK_EQUAL`; the error points out the sites.
- **Test functions.** A function or class declared `test` (`test void requireBuildable(...)`,
  `test class GameViewFixture { ... }`) is compiled only in a test build and may use `check`,
  `require` and `fail`. A failure there names the check's location, then one `called from` line per
  test function up to the test (`file:line:column: called from here`): Factorio's
  `_SOURCELOCATION` variants and its own check macros. A lambda inside a test is part of the test.
  The line is the call's, the place `CallerLocation` gives it, for constructors, operators,
  conversions and virtual calls too. A destructor has no call site, and a call through a function
  pointer or a `Function` has none either: they add no line, never a wrong one. Nor does a virtual
  call whose named function has no body (a pure one), a constructor while its member initializers
  run, or a function-try-block's function. How: frames replace the hidden `CallerLocation` parameter
  first planned, so no signature changes. Before a call of a test function in test code, the call
  site goes to a per-thread variable (`kpp_test_call`), and the body's first statement, a
  `__KppTestFrame` the parser writes, takes it onto a per-thread list that its destructor leaves. A
  noted site reaches its own call's frame or none. Two things can run in between: a constructor holds
  it in a slot of its own while its member initializers run, which may throw (`kpp_test_hold`,
  `kpp_test_release`), and a virtual function without a frame that overrides a test function drops
  it on entry (`kpp_test_forget`). A test function is therefore not inlined, and costs about 10 ns a
  call, a constructor about 2 ns more; code that is no test function and overrides none pays nothing.
  Which functions are test functions (coordinator, 2026-11-06): every function and class declared
  in a suite is one implicitly; `test class X` makes all its member functions test functions,
  and an out-of-class body writes `test` itself, in another file too: a file's parser cannot know
  the class, and a build without tests must skip the body. Omitting it is a compile error. A
  function's first declaration decides, so later declarations
  may repeat or omit `test`, and adding it later is a compile error. Both rules hold for function
  templates, members of class templates and member templates, where `test` comes first (`test
  template<typename T> void f(T);`).
- **After a failure** (Factorio's behaviour, `tests/TestRunner.cpp:33-60`): the failed test ends,
  the run goes on, dependents included. `--exit-on-failure` (off by default) stops after the first
  failed test has finished; the rest count as not run (`3 tests, 1 failed, 1 not run`), and since
  dependencies run first, a failure in a dependency stops the run before its dependents. With
  `--jobs N` it starts no further suite. Reporting only: a failed test of a suite whose
  dependency, directly or further back, had a failure, prints `failed: B.x (after failures in: A)`.
  Whenever a test failed, the summary names the root failures, those no failed dependency explains,
  **the most fundamental first** (kovarex 2026-11-10, FFF-366: when something basic breaks, the
  simplest failing test comes first, not a 100-line game test): a root of a suite with fewer
  dependencies before it (its longest chain, 0 for none) comes before one with more, then the
  run's order; at most 20 names, then `and N more`; and when some failures came after failed
  dependencies, how many: `3 tests, 2 failed (root failures: A.y; 1 after failures in their
  dependencies)`. The order of the output, the marks and this list do not depend on how the tests
  ran: serially, or under `--jobs` and `--durations`, where tests run at once and in any order but
  are reported in the suites' order (kpp/test_root_failures_simplest_first).
- **The runner's options** add `--suite NAME` and `--skip-suite NAME` (repeatable), `--with-dependencies`
  (adds the suites the selection depends on, whole, whatever selected the others; `--skip-suite`
  still wins), `--from NAME` and `--after NAME` (start the selection in the order at a suite, a test's
  full name or a test's name when one selected test has it, or just after it; an unknown or ambiguous
  name is an error, exit code 2, and so are both options together), `--tag TAG`, `--exit-on-failure`
  and `--shuffle [SEED]` (an unsigned number; without one the runner picks it; it prints `shuffle seed:
  N`, and one seed gives one order on every target). Names on the command line
  match case-insensitively (a convenience, as Factorio's command line has it); `--filter` matches
  the full name. A `--filter` no test matches, a `--suite` or `--skip-suite` no suite has, and a
  `--tag` no suite has are errors, exit code 2: each would run nothing, or skip nothing, and pass. `--report` lines gain `"suite"`, `"seconds"` and `"status": "not run"`, and the summary line is
  `{"summary":{"tests":N,"failed":N,"notRun":N,"seconds":S}}` (notRun: the tests `--exit-on-failure`
  left). `--help` prints the runner's options, then calls the program's `void testsHelp()` (its own
  options: the game's prints its option parser's help), and runs no test (kpp/test_help, 2026-11-10).
  The user's guide to all of it: [testing.md](testing.md). A test that
  ran longer than 5 minutes gets a line when it ends, `slow test: Suite.Test ran longer than 300 s`
  (`--slow SECONDS` sets the limit).
- **Hooks.** If the program defines them, the runner calls `void testsSetup(const Vector<String>&
  arguments)` before the first test, with the arguments it does not know itself (without it an
  unknown argument is an error, exit code 2), `void testAfterEach()` after each test (a failure in it
  fails that test), and `void testsTeardown()` after the last. The converted game keeps its options
  (`--config`, CRC mode, heavy mode, graphics) and its per-test checks (leaked entities) there.
  `void testBeforeEach()` comes before each test; a failure that ends it leaves the test's body out
  (the game's `crcDumper.open`). `void testRun(Function<void()> run)` wraps a test: `run` builds the
  fixture, runs the body and destroys the fixture, and the hook may call it again (the game's
  rerun on `LatencyTestDesyncError`, for the desync report). Without the hook the runner calls `run`
  once. A failure's `TestEnded` passes through the hook; a hook that catches everything must let it go.
  `void testAssertFailed(const char* file, int line, int column, const char* text)` replaces what a
  failing assert does in a test build (it fails the test): the game's throws, and its tests check that.
- **What a test build adds for the program.** `StringView currentTestName()` is the running test's
  full name, empty outside a test. `bool runTest(StringView name)` runs a registered test in place,
  through `testRun` and without `testBeforeEach` and `testAfterEach` (as the game's `Test::Run`),
  and `bool runCaptured(Function<void()> body)` runs a function the same way (the game's
  MetaTestRunner builds its inner test on the spot). Both return true when it passed; its failures
  are not printed and do not fail the caller, which writes `require(runTest(name))` if they should.
  `name` is `Suite.Test`, or `Test` when one test has that name (exact, case-sensitive); an unknown or
  ambiguous name, or the running test itself, fails and ends the caller. `TestEnded` is what a
  failed `require` throws, for a destructor that must not let it out (the game's TestScenario::clear).
- **A name that the statements hide.** In test code `check`, `require` and `fail` are statements, so
  `check(a, b)` is a check with a message. When a call of that name there would find a declaration (a local
  lambda, a member, a fixture's member, a function of an enclosing namespace, a member of a base
  that depends on a template parameter, which the instance reports, or a function of an argument's
  namespace) the statement is a compile error, "rename the declaration": the call would otherwise
  silently be read as a check.
  Elsewhere they stay ordinary names, and a test may call one qualified (`math::check(1)`,
  `::check(1)`). Decided (kovarex, 2026-11-07): a global `check` is no exception, and a member named
  check stays fine: `obj.check(x)` and `this->check(x)` are member access, never the statement
  (kpp/test_check_member_call).
- **Catch2's tests** convert to these too (2026-12-01, OpenTTD's 95 `TEST_CASE`s): in a file that includes
  Catch2's header the converter writes its macros in kpp's syntax (Converter/CatchTests.inl). `CHECK` is `check` and `REQUIRE` `require`, a test's name its words as an
  identifier, each `SECTION` a test of its own (Catch2 runs the test once per section), a `GENERATE` a loop over
  its values, and `INFO` and `CAPTURE` the messages of the checks after them; what has no counterpart stays
  Catch2's macro, a compile error. `kpp --test --this-pointer` builds such tests before the passes convert
  `this`: the driver's own sources, the runner's, keep `this` the object (kpp/test_runner_beside_this_pointer).
Spec snippets: kpp/test_suite_helper_uses_require, kpp/test_before_each, kpp/test_current_name,
kpp/test_run_by_name, kpp/test_run_by_name_unknown, kpp/test_run_captured, kpp/test_run_hook,
kpp/test_ended_public, kpp/test_check_hidden_name_is_error, kpp/test_check_member_call, kpp/test_check_hidden_by_dependent_base_is_error,
kpp/test_check_dependent_base_without_the_name, kpp/test_check_hidden_by_argument_namespace_is_error,
kpp/test_with_dependencies, kpp/test_from, kpp/test_after, kpp/test_from_unknown_is_error, kpp/test_shuffle,
kpp/test_slow, kpp/test_called_from_kinds, kpp/test_called_from_never_stale, kpp/test_class_template_body_outside,
kpp/test_template_declared_test_later_is_error, kpp/test_class_template_body_outside_needs_test_is_error,
kpp/test_member_template_body_outside_needs_test_is_error, kpp/test_member_template_of_class_template_outside_needs_test_is_error, kpp/test_declared_test_later_is_error,
kpp/test_class_body_outside_needs_test_is_error, kpp/test_class_body_outside, kpp/test_function_redeclared_without_test, kpp/test_suite_order, kpp/test_suite_declaration_order,
kpp/test_same_name_in_two_suites, kpp/test_suite_declared_twice_is_error,
kpp/test_duplicate_name_in_suite_is_error, kpp/test_suite_depends_unknown_is_error,
kpp/test_suite_depends_cycle_is_error, kpp/test_suite_name_hides_nothing, kpp/test_suite_tags,
kpp/test_fixture, kpp/test_fixture_constructor_fails, kpp/test_generate, kpp/test_check_message,
kpp/test_fail, kpp/test_require_throws, kpp/test_check_call_values, kpp/test_check_mixed_sign,
kpp/test_function_called_from, kpp/test_dependents_annotated,
kpp/test_exit_on_failure_before_dependents, kpp/test_hooks, kpp/test_identifier_name,
kpp/test_check_char_pointers_is_error.

### 9. Exceptions and RTTI (decided 2026-10-24)
- kpp has exceptions, with C++'s `throw`/`try`/`catch` semantics, implemented on LLVM's
  unwinding (the Windows personality); the non-throwing path costs nothing. Factorio's 3,198
  `throw` sites convert as they are.
- `dynamic_cast` and `typeid` work for the whole hierarchy (Factorio's 647 casts): a type
  descriptor behind the vtable names the class and lists its direct bases with their offsets, so a
  downcast or a cross-cast through any base finds its target. No virtual bases: a `virtual` base
  specifier is an error (2026-10-31, classes/virtual_base_is_not_supported). A non-virtual base
  reached along two paths is two subobjects, as in C++: a qualified name (`b.Right::id`,
  `b.Right::get()`) goes through its own path, and a conversion to the repeated base itself is an
  error, ambiguous (2026-10-31, classes/repeated_base_conversion_is_ambiguous; the game has four
  such classes, Unit and SpiderUnit with Targetable twice, Loader and InfinityPipe with Freezable).
  `dynamic_cast` follows [expr.dynamic.cast] 8 and a handler [except.handle] 3: a base there twice or
  not public is no target (a descriptor says which base is public; a class with every base public
  and none twice takes the first hit, the fast path nearly every class is on). A failed cast to a
  reference throws BadCast, `typeid(*p)` of a null p BadTypeid (classes/dynamic_cast_public_unambiguous_subobject,
  classes/handler_takes_public_unambiguous_base, classes/failed_reference_cast_and_typeid_of_null_throw).
- The vtable is MSVC's and COM's (2026-10-29): the object's first word points at the first
  virtual function's slot, the slots follow in declaration order (an override takes its base's
  slot), `this` is the first argument and a class result goes through a hidden pointer after it.
  The type descriptor is the slot just before the first function (where MSVC keeps its RTTI
  locator), and the slot before it holds the offset of the subobject whose vtable pointer it is
  within the whole object (0 for the first one). So a COM interface (ID3D11Device) can be declared
  as a kpp class with its virtual functions in the header's order, and a C table of functions
  called through one (spec interop/c_object_with_vtable). Not MSVC's: a virtual destructor's slot
  is a plain destructor (MSVC's takes a flag; COM interfaces declare none), overloaded virtual
  functions keep declaration order (MSVC groups them; COM has no overloads), and a class argument
  is passed as a pointer to a copy where MSVC passes 1, 2, 4 and 8-byte structs in a register.
- Multiple inheritance (kovarex, 2026-10-28: full C++ multiple inheritance, without virtual bases;
  implemented 2026-10-29) is laid out as MSVC does: the polymorphic bases first, in declaration
  order, then the other bases, then the members (bases are still built in declaration order and
  destroyed in reverse). The first polymorphic base is the primary base: at offset 0, its vtable
  pointer is the class's own, and the class's new virtual functions extend its vtable. A
  polymorphic class without a polymorphic base has its own vtable pointer at offset 0, before its
  bases. Every other polymorphic base keeps its vtable pointer in its subobject, pointing at a
  vtable the class has for that subobject: the base's slots in the base's order, each holding the
  final overrider, or a thunk that moves `this` from the subobject to the overrider's class and
  jumps to it. A virtual function that overrides only a secondary base's function also gets a slot
  in the class's primary vtable (the Itanium ABI's choice; MSVC adjusts `this` in the overrider
  instead), so a call through the class itself needs no thunk. A call moves `this` to the subobject
  of the class that declares the function and calls through that subobject's vtable pointer.
  A call that no override can change is a direct call, as C++ compilers make it: through a final
  class, or to a function marked final, where the slot holds the function itself (no thunk), so
  LLVM may inline it (2026-11-27, kovarex's choice after the switch-dispatch study; the game's
  update loop calls `static_cast<T&>(entity).update()` per type, 63 of its 68 types final; spec
  classes/call_through_final_class_or_function_is_direct, tests\finalcalls.ps1).
  A covariant override whose result does not start with the class the slot gives back takes a new
  slot in the primary vtable (both C++ ABIs' choice), which calls through its class use; the
  slots it overrides keep their callers through a thunk that moves the result to the base they
  expect, a null pointer staying null. Each slot records the class its callers expect
  (2026-11-06; spec classes/covariant_override_moving_result_along_primary_bases).
  Constructors point every vtable pointer at the class's vtables once the bases are built, and a
  destructor points them back at its class's on entry, so virtual calls during construction and
  destruction reach the class being built or destroyed, as in C++. A copy gets its own class's
  vtable pointers and an assignment keeps the target's. `delete` through a base frees the whole
  object (found with the offset in slot -2), and `catch` takes any base of the thrown class. Until
  the layout file exists (the compile-time evaluation section), the code generator lays classes out
  under its shared lock.
- Bit fields are laid out as MSVC does: consecutive bit fields share a storage unit while their
  declared types have one size and their widths fit (`uint8_t x : 5; bool on : 1;` share a byte,
  `int a : 3; unsigned b : 4;` four bytes); a type of another size starts a new unit, aligned to
  that type (2026-10-29, spec classes/bitfields_of_one_size_share_a_unit). An unnamed bit field of
  width 0 (`int : 0;`) right after a bit field ends that unit: the next field starts at a boundary
  of its type's alignment, which the class takes too; anywhere else it is nothing, as MSVC has it
  (2026-11-05, spec classes/zero_width_bit_field_ends_its_unit). That is Windows' layout (the MSVC and
  the GNU dialect alike). Off Windows bit fields are laid out by SysV's rules, the target's C (2026-11-05,
  the targets table below): a bit field starts at the next free bit unless it would straddle a boundary
  of its type's size, then at its type's alignment; a zero-width one pads to its type's alignment;
  bit fields share bytes with each other whatever their types, and a member that is no bit field
  starts at the byte after them; a named one gives the class its type's alignment (an unnamed one
  does not). Bit fields that share bytes are one storage unit, a byte array at its exact offset, read
  and written as an integer of its bytes, align 1. A [[packed]] class keeps MSVC's rules. Spec
  interop/c_struct_bit_fields_match_c: a struct shared with C, its size, alignment, offsets and
  fields as C's on each target.
- Every empty base takes no storage (Itanium's rule), on every target: MSVC gives only the first
  empty base none unless the class says `__declspec(empty_bases)`, so a class with two empty bases
  (`struct T : Empty, Empty2 { char c; };`) is 1 byte in kpp and 2 with MSVC (found comparing with
  clang, 2026-11-06). kpp shares classes with C alone, which has no bases.
- A base's padding holds nothing of a class derived from it, on every target: the derived class's own
  parts start after the base's whole size. MSVC lays them into the padding an alignas base's alignment
  adds (`struct alignas(16) B16 { char x; }; struct S1 : B16 { int y; };` is 16 bytes with y at 4, in
  kpp 32 with y at 16), and Itanium (Linux, FreeBSD) into a non-POD base's tail padding (bit fields
  of a class derived from `struct BaseB { int x = 1; unsigned k : 2; }` start in BaseB's last bytes:
  8 bytes with g++, 12 in kpp), as for a polymorphic base (the targets table). So a copy of a base
  subobject, its size in bytes, never touches the derived class's members. Found comparing with clang
  and g++ (thread B's batteries, 2026-11-06); the same reason as the empty bases above.
- `[[no_unique_address]]` on a data member of an empty class: it takes no storage, on every target
  as an empty base (MSVC ignores the attribute; kovarex 2026-11-06), at offset 0 as Itanium's layout
  has it, and a class holding only such members is empty itself. Two objects of one type have two
  addresses, so a member whose class another part of the class holds (a base, another member, inside
  either) keeps its byte; so does one aligned to more than a byte. Itanium gives such a member an
  address inside the class without a byte of its own, so `struct { [[no_unique_address]] Empty a, b;
  int x; }` is 8 bytes in kpp and 4 with clang, `struct A : Empty { [[no_unique_address]] Empty e;
  int x; }` too, and with `alignas(16)` on Empty `{ [[no_unique_address]] Wide w; char c; }` is 32
  and 16: sizes alone, every address differs. On a class that is not empty the attribute changes
  nothing: a member's padding holds nothing of the class around it, the rule for a base's. Anywhere
  but on a non-static data member that is no bit field it is an error, as clang's. Specs
  classes/no_unique_address_*. `[[msvc::no_unique_address]]`, MSVC's spelling, which MSVC honours and
  clang and g++ ignore on the other targets, is the same attribute (2026-11-30: Unreal's
  UE_NO_UNIQUE_ADDRESS converted for Windows; the parser skipped it, and TAtomicRefCount's empty member
  took a byte and its padding, 8 bytes for MSVC's 4, silently; spec
  classes/msvc_no_unique_address_is_no_unique_address).
- On Windows a class with a vtable pointer of its own lays its bases and members out from their
  largest alignment after it, as MSVC does: `class Over { virtual ~Over(); char c; alignas(16)
  double d; }` has c at 16 and d at 32 (48 bytes), where Itanium's layout (the other targets) puts c
  right after the pointer, at 8 (2026-11-06, F's battery f9; spec classes/msvc_parts_after_own_vtable_pointer).
- A pointer to a data member is the member's offset in its class, -1 when null: 4 bytes on Windows
  (MSVC's ABI, as MSVC and clang for Windows have it), 8 on the other targets (Itanium's). A pointer to
  a member function is its function, and beside it the adjustment of `this` (16 bytes) where the class
  has a base at an offset (MSVC's multiple inheritance model). The code generator's layout and the
  compile-time sizeof and alignof follow one rule (GlobalScope::hasBaseAtOffset, setMsvcAbi), so
  `Size<sizeof(int A::*)>` and a run-time sizeof agree (2026-11-06, F's batteries; spec
  classes/data_member_pointer_size_on_windows).
  MSVC's unknown inheritance model (24 bytes, for a pointer to a member of a class incomplete where
  the pointer's type is written) has no counterpart: symbols do not depend on order, every class is
  known, so such a pointer has its class's size (the game's CommandWrapper::command, to a member
  function of CommandProcessor, is 8 bytes where the C++ build has 24).
  Zero-initialization makes a pointer to a data member null, -1, wherever it zeroes one (C++'s
  [dcl.init] 6.1, the null member pointer value): a value-initialized one (`Data d{};`, `Data()`,
  `new Data()`, `new Data[n]()`, `T{}` and `T()` in a template), a member without an initializer or a
  base of a zeroed class, an array's elements after its list, a union's first member, and a global's
  or static local's image (storeZero's storeNullMemberPointers, constant data's
  nullMemberPointerBytes). Until 2026-12-01 each was 0, the first member's offset, silently (spec
  classes/value_initialized_data_member_pointer_is_null). The null member pointer is a constant, the
  interpreter's Int 0 of its type as a null pointer's is: nullptr given to one and its type's
  value-initialization (Unreal's Projection tests `TIsMemberPointerToFunction(DecayedInvocable0Type{})`
  in an if constexpr; spec language/null_member_pointer_is_a_constant).
- A bit field's value promotes by its width, as C++'s [conv.prom] 5 has it, on every target
  (kovarex 2026-11-05: "follow the standard here"; MSVC keeps the declared type): an operand of
  arithmetic, a comparison or `?:` that designates a bit field of an integer type is an int when
  int holds every value of its width, an unsigned int when only that does (32 bits of an unsigned
  type), and as its type when it is wider; one of an enumeration or bool promotes as its type. So
  with `unsigned u3 : 3` and `uint64_t w3 : 3`, `u3 - 2` is the int -1 and `(w3 - 3) / 2` is 0,
  where MSVC computes 4294967295 and 9223372036854775807. An operand designates the field through
  parentheses, an assignment, a prefix ++ or -- and a comma's right operand, as clang's. The
  checker types the operators so (GlobalScope's bitFieldPromotion, a class template's width by
  its instance's arguments), codegen and the compile-time interpreter compute them so. Specs
  language/bit_field_promotes_as_cpp, language/bit_field_promotes_by_its_instance_width. Overload
  resolution ranks a bit field argument's conversion to the type it promotes to as a promotion
  (2026-11-06, [over.ics.scs]): `f(s.u3)` with f(int) and f(i64), or f(int) and f(double), calls
  f(int), as clang does, where kpp found it ambiguous; its declared type stays an exact match
  (h(unsigned) over h(int)), and a 32-bit unsigned field, which promotes to unsigned, takes
  n(unsigned) over n(i64) (spec language/bit_field_argument_ranks_by_its_promotion). A structured binding of a bit field promotes as the field does (2026-11-06,
  [dcl.struct.bind] 5): `auto [a, b] = s;` over `uint64_t w3 : 3` makes `b - 3` the int -1, in the
  checker's types (bitFieldPromotion finds the binding's field), at compile time and in codegen
  (bitfieldOperand through bindingBitfield); spec language/structured_binding_of_bit_field_promotes_as_the_field.
- Implemented 2026-10-24 (throw, try/catch, rethrow; `dynamic_cast` not yet) on Windows SEH
  rather than the MSVC C++ ABI: `throw` builds the object on the heap and raises an SEH exception
  (code 0xE0000001) carrying the object, its type descriptor and its destructor; every `try`
  gets a filter function that searches the descriptor's bases for each handler's type in order
  (so `catch (const Base&)` works, with the base-subobject offset applied); destructors between
  the throw and the handler run in cleanup funclets; a handler owns the object and destroys it on
  exit unless it rethrows. Calls that may throw become `invoke`s only where something has to
  happen on the way out, so code without destructible locals and without `try` is unchanged.
  Uncaught exceptions print `unhandled exception of type T: message`, call the terminate handler
  `setTerminate` installed (one for the program, kpp's own on every target), and abort; the search
  ends the program before anything unwinds, the throw site on the stack (2026-11-04). Rules that follow
  from this: a destructor is noexcept unless it or a base's or member's says otherwise, as in C++
  (see "A destructor's exception specification"), and a `noexcept(false)` one throws to the scope that
  ran it (spec language/noexcept_false_destructor_throws_to_its_caller); C functions do not
  throw (calls to them stay plain calls), but an `extern "C"` function that a kpp body defines is kpp's
  own and may throw, whichever of its declarations a call names (2026-11-15, B: Factorio's Lua is kpp
  with C's names, and lua_error throws; with plain calls the game's debug-asan tests leaked every failed
  Lua binding's exception, LeakSanitizer on Linux, and a handler around such a call caught nothing:
  spec language/extern_c_function_defined_in_kpp_throws_to_its_callers); an exception cannot pass
  through a C callback frame that was not compiled for
  unwinding; a handler of a pointer by value or by const reference takes a thrown pointer that
  converts to it, as C++'s [except.handle] 3.3 and 3.4 have it (2026-11-05, 0b2ed657: a derived
  class's, a less qualified one, any object pointer for `void*`, nullptr), and `catch (Base*&)`, a
  reference to a non-const pointer, its own type alone (3.1), as the standard says (kovarex
  2026-11-05: "as C++"), where g++'s, clang's and MSVC's programs give it a converted pointer too
  (spec classes/catch_of_base_pointer_takes_derived_pointer); `new T(args)` leaks the memory when the constructor throws (to fix with the allocator work).
- `new T[n]` (2026-10-29) allocates n elements with malloc and builds each in order (a class by its
  default constructor; a scalar is left as it is, or zeroed by `new T[n]()`; `new T[n]{a, b}` builds
  the first ones from the list and value-initializes the rest). When T needs destroying, the block
  starts with a cookie holding n in its last 8 bytes, right before the elements, as MSVC's runtime
  lays it out (16 bytes for a T aligned to 16, malloc's alignment; more alignment is an error), and
  `delete[] p` reads n back, destroys the elements the last first, and frees the block; for a T
  that needs no destroying there is no cookie and `delete[]` only frees. The elements' destructors
  are T's own: `delete[]` through a pointer to a base of the elements' class is undefined, as in
  C++. A constructor that throws partway leaks the block and the elements built so far, as
  `new T(args)` does.

### 10. Draft types for forward references (decided 2026-10-26)

When the resolver encounters an unresolved type name during Phase 2 (e.g. a class used before
its definition is indexed), it creates a *draft* `ClassDecl` marked with `ATTR_Draft` instead
of returning `Unknown`. All references to the same name in the same namespace share the same
`Ty*` pointer (a `TyKind::Class` pointing at the draft Decl), so when the real definition
arrives the Decl is filled in and every use sees the resolved type without patching.

**Mechanics.** Drafts live in a separate sharded map (`DraftShard[16]` in `GlobalScope::Impl`,
keyed by `{Scope*, symbol}`) to avoid data races with the lock-free Phase 2 scope lookups.
`getOrCreateDraft` allocates a `ClassDecl` with `ATTR_Draft`, gives it an empty `ownScope`
parented to the target namespace, and inserts it into the shard under a lock. The target
namespace is the nearest enclosing `ScopeKind::Namespace` of the use site (or root). A second
lookup for the same key returns the existing draft.

**Template parameter guard.** Template parameters (`T`, `U`, ...) are not in scope during some
`convertType` paths, so an unresolved `T` must not get a draft class. During `finishIndex`,
`collectTemplateParamNames` walks the scope tree and collects every template parameter symbol
into a set; draft creation is skipped when the symbol is in that set.

**Qualified names.** Multi-part names like `Container::value_type` are handled by creating a
draft for the first part (`Container`) and chaining the rest as `DependentMember` types
(`draftType::value_type`). If the first part carries template arguments (`Map<K,V>::iterator`),
they are resolved and stored on the draft's class type. This way every reference to the same
qualified path through the same draft shares a single type chain.

**Result.** On Factorio, front-end metrics are unchanged (69.6% resolved, 19.3% dependent,
11.1% unresolved type names). Drafts give formerly-unknown types a stable `Ty*` identity,
which downstream phases (codegen, template instantiation) can use when the definition appears.

### 11. Evaluation order: C++17's rules (decided 2026-10-30)

kpp evaluates operands in the order C++17 sequences them, so that converted code means what it
meant:

- An assignment, `=` and every compound one, built-in or a class's or a free operator function,
  evaluates its right operand before its left ([expr.ass] 1, [over.match.oper] 2): `table[key] =
  *value` reads `*value` before `table[key]` inserts (CompiledMapGenSettings::createContext read a
  moved FlatMap entry before this). The right operand keeps its value category: a temporary or an
  xvalue is still moved from, an lvalue copied.
- A subscript `E1[E2]`, a shift `E1 << E2` and `E1 >> E2`, and `E1.*E2` and `E1->*E2` evaluate
  their left operand first; a call evaluates the callee (and a member call's object) before its
  arguments ([expr.sub], [expr.shift], [expr.mptr.oper], [expr.call] 8). Overloaded operators
  follow the built-in operator's order.
- `new` allocates before it evaluates the initializer's arguments ([expr.new] 19).
- Otherwise C++ leaves the order unspecified (a call's arguments among themselves, the operands
  of `+`), and so does kpp: code must not depend on it.

Allocation functions (2026-11-06). `new T` of a class with its own operator new (a member, or a
base's) calls it with the size and the placement arguments, `new (args) T` choosing among the
class's by overload resolution, and a delete-expression calls the class's operator delete after the
destructor: its `operator delete(void*)`, else `operator delete(void*, size_t)` with the class's
size, never for a null pointer. `new T[n]` and `delete[]` call the class's operator new[] and
operator delete[] alike, with the size the elements and the cookie take; a sized operator delete[]
gets the size operator new[] was asked for, which a cookie keeps for an element type without a
destructor too (as the Itanium ABI has it; clang for Windows passes one element's size). A delete
through a virtual destructor calls the operator delete of the object's own class, which slot -3 of
its vtable holds (a function calling it, null for free). When the constructor throws, the memory
goes back through the class's usual operator delete for `new T`, and for a placement form through
the one whose parameters after the first are its operator new's, or none. They are static members
whether or not they say so; the type checker chooses them and records them on the node
(NewExpr::allocator, deallocator; DeleteExpr::deallocator; design.md 24). A class's operator new
hides the global ones (`new (p) T` it does not take is an error), and `::new` and `::delete` pass
the class's by. The library declares the global ones, `::operator new(n)`, `operator new[](n)`,
`::operator delete(p)` (sized or not: stdlib/core/Sizes.kpp), malloc and free with BadAlloc, calling
each other as C++'s do (new[] is new, a sized one the unsized one, delete[] delete), and their aligned
forms taking a std::align_val_t after the size (2026-12-01; stdlib/clib/AllocationFunctions.kpp), which
take and give back a block of that alignment (allocateBytes, freeBytes) and call each other alike. For
a type aligned to more than 16 bytes, new and new[] call the form taking its alignment, a class's own
or the global one, and a placement form's too when there is one, as C++17's do ([expr.new] 19); the
memory goes back through the forms taking it: delete through the sized one, delete[] through the sized
one with a cookie and the unsized one without, a throwing constructor's unwinding through the unsized
one (as clang and g++ do), a class's own the unsized one first ([expr.delete] 10). A program may
replace any of them by defining it ([replacement.functions]): its definition is that function (the
library's is never a candidate, nor emitted), and it may declare placement forms of its own. When a
program declares any global allocation function, every new-expression and delete-expression without
a class's own calls the global ones (a delete the sized one, as clang's sized deallocation; delete[]
the sized one when there is a cookie; a virtual destructor's through slot -3 with the whole object's
size); otherwise new and delete allocate with malloc and free themselves. The library's containers
allocate with malloc either way (docs/stdlib-conformance.md). Not supported yet, and an error: an
operator new that is a template. Specs: classes/class_operator_new_and_delete_are_called,
classes/class_operator_delete_when_the_constructor_throws, classes/class_template_operator_new_and_delete,
classes/class_operator_new_array_and_delete_array, classes/polymorphic_class_operator_delete,
library/global_operator_new_and_delete, library/program_replaces_global_operator_new_and_delete,
library/program_replaces_the_aligned_allocation_functions,
library/program_allocation_functions_leave_over_aligned_blocks_to_the_aligned_ones,
language/new_array_of_an_over_aligned_type_is_aligned, language/aligned_operator_new_with_align_val_t, and the errors
classes/placement_new_without_the_class_operator_new, classes/delete_without_a_usual_class_operator_delete.

An assignment used as an lvalue (`int& r = (a[i++] = v);`) is the place it stored to; its left
operand is evaluated once. Specs: expressions/assignment_evaluates_right_operand_first,
expressions/assignment_right_operand_first_keeps_value_category.

A const object is never modified (2026-10-31): a built-in assignment, compound assignment,
increment or decrement of a const value, and the implicit copy or move assignment of a const
class object, are errors ([expr.ass] 1, [expr.pre.incr]), in a template's instance only when its
function is emitted. `volatile T` alone is volatile, not const. A non-const member function is
no candidate for a const object ([over.match.funcs] 4-5): calling one, or the class's own
operator, on a const object is an error. Specs: language/const_value_assigned,
language/const_value_incremented, language/volatile_is_not_const,
classes/non_const_method_on_const_object_is_error.

Volatile (2026-11-06). A read or a write of a volatile scalar is `load volatile` or `store volatile`:
through its name, a pointer, a reference, an element, a member of a volatile object, whose members are
volatile as a const object's are const. Before this nothing reached the IR and an optimized build moved
such reads out of loops (silent wrong answer, spec language/volatile_access_is_kept_by_the_optimizer).
In a volatile member function `this` points to a volatile object, so its members are volatile, a
mutable one too (language/volatile_member_function_reads_its_members_as_volatile, 2026-11-07). Open: a
volatile class copied whole, and a volatile bit field, are plain accesses. Volatile overloads as const does (classes/overloads_on_volatile): it
is part of a member function's identity, its name in the IR and its out-of-line match, a `volatile`
object takes volatile members only, and a qualification more is the worse conversion. An out-of-line
pair that differed only in const or volatile took the first definition found.

Smaller rules of C++ (2026-11-06), each with its spec and clang's and g++'s output:
`c ? throw x : a` is `a`, its value category too (language/conditional_beside_a_throw_is_the_other_branch).
An object no call operator of which takes the arguments is called through a conversion to a pointer or
a reference to a function, chosen by the arguments among its conversions (GlobalScope::surrogateFunction,
classes/object_called_through_a_conversion_to_a_function); a call operator that takes them is used
first, where C++ can call the two ambiguous (`t(4)` with `operator()(long)` and a conversion to `int (*)(int)`:
kpp calls the operator). An array captured by copy is copied element by element
(language/lambda_captures_an_array_by_copy). A variable template that is not const is one object for
each arguments, linkonce, from a constant initializer; one built at startup is a compile error
(templates/variable_template_objects). The built-in subscript takes the pointer on either side: the
walk swaps `2[a]` into `a[2]`, IndexExpr::indexFirst keeps the left operand first
(expressions/subscript_takes_the_pointer_on_either_side). A character literal of two to four characters
is an int (language/multicharacter_literals). `_mm_srli_si128` and `_mm_slli_si128` take the
instruction's byte as their count, zero from 16 on (interop/sse_byte_shift_past_the_register). A brace
list of an SSE vector gives its lanes in order and zeroes the rest, as clang's vector literal and MSVC's
union do: `__m128 v = {x};` is (x, 0, 0, 0), in a local, a functional cast, a return, a member
initializer, an assignment and a global; one value of a vector, or of a class converting to one, is
that vector (2026-11-29: a list of one value was a splat, (x, x, x, x), a silent wrong answer, and one
of more was unsupported; interop/sse_brace_list_fills_lanes_in_order). More values than lanes are an
error, as clang's "excess elements in vector initializer": kpp's `__m128i` has 4 lanes of int32, where
MSVC's union takes 16 chars and clang's vector 2 int64; a lane's value narrowed is refused as an
element's is (interop/sse_brace_list_with_more_values_than_lanes_is_error).
An operator on SSE vectors works lane by lane, as clang's GCC vectors (2026-11-30): a float vector's `+ - * /` of two of
its type, or of it and a scalar converted to the lane's type and given to every lane, its `-` and `+`; an integer vector's
`& | ^` of two of its type and `~`; the result is the vector (interop/sse_vector_operators_lane_by_lane). A scalar
converts where nothing is lost, as clang's "implicit conversion would cause truncation" has it: a float to a double lane,
an integer of no more bits than the lane's mantissa (24, 53), another only as a constant the lane holds exactly (`v * 2`,
`v - 0.5`; not `v * 0.1` or a double variable with float lanes, interop/sse_vector_and_a_scalar_it_would_truncate_is_error).
Until then the usual arithmetic conversions made `v * 2.0f` a float, lane 0 times 2, given to every lane, a silent wrong
answer. An integer vector's other operators, and any with a scalar, are errors: kpp's `__m128i` has 4 lanes of int32 and
clang's 2 of int64, so `i + j` and `i & 1` would work on other lanes than clang's, and MSVC has no operators on vectors;
an intrinsic names its lanes (interop/sse_integer_vector_arithmetic_is_error). So are a comparison (clang's is a vector
of masks, not built), two vector types (clang reads the right one's bits as the left one's lanes), a float vector's
`% & | ^ << >> ~`, and `++` and `--` (interop/sse_vector_operator_not_built_is_error). A conditional of an SSE
vector and a scalar is the vector, the scalar given to every lane as an operator's is
(interop/sse_vector_conditional_with_a_scalar; it was the then branch's type, so `c ? 2.0f : v` was v's lowest lane in
every lane, a silent wrong answer), and a scalar beside an integer vector is an error. A vector converts to a vector of
its size by its bits (clang's lax vector conversion, and its cast), to none of another size, and to or from no scalar,
implicitly or by a cast, as clang has it: an intrinsic gives the lowest lane (`_mm_cvtss_f32`) or a value in every lane
(`_mm_set1_ps`), and MMX's `__m64` and a 64-bit integer convert by their bits
(interop/sse_vector_and_a_scalar_converted_is_error; until 2026-11-30 a vector converted to its lowest lane and a scalar
to every lane, implicitly too).
MMX's `__m64` is one int64 lane, as clang's; its operations are built since 2026-12-01 (SDL3's alpha blitters,
which clang compiles on x86-64): LLVM's on the 64 bits as 8, 4, 2 or 1 lanes, and SSE2's shifts, packs and products on
the low half of a register, as clang 20 builds them: no MMX register is used, `_mm_empty` is emms, and each gives what
clang 19's mmintrin.h gives (interop/mmx_operations). emms gives its function MMX, as clang's `_mm_empty` has
`__target__("mmx")` (2026-12-03): a ThinLTO link compiles a function that names no instruction sets for LLVM's generic
CPU, which has no MMX, and Windows' release build (lld-link's, where Linux's clang driver gives the link x86-64) stopped
with "Cannot select: intrinsic %llvm.x86.mmx.emms". An `__m64` given to an `__m128i` is an error, a vector of another
size (interop/mmx_vector_of_another_size_is_error: it was an invalid bitcast that clang refused in the IR).
GCC's target attribute (`__attribute__((target("sse4.1,avx2")))`, before a function's declaration or after its
result's type) gives the function the instruction sets it names, as GCC and clang do (2026-12-01, SDL3's
SDL_TARGETING functions; until then the parser skipped it): GCC's names are LLVM's features, added to the
definition's "target-features" beside those its operations give it (section 5, "MSVC's intrinsics that are
instructions": an SSE extension's operation gives its function the extension, with the attribute or without)
(`sse4` is SSE4.2, `no-X` takes X away); a name x86 has not, `arch=` and `tune=` are errors, and so is the attribute
on a variable; on arm64 it gives nothing, as clang ignores x86's names there (the game's zstd has its bmi2 functions
on Linux, whatever the processor). kpp's inliner leaves a function with the attribute alone (LLVM's inlines it where
the caller has its sets). AVX is the exception to section 5's rule: AVX decides how a function passes a 256-bit
vector (one register, where SSE passes it in two), so it comes from the attribute alone, and AVX's and AVX2's
`_mm256_` operations in a function without it are an error, as clang's "requires target feature", a lambda's too
(a lambda has not its function's attribute, as in clang; interop/avx_operation_without_avx_is_error).
`__m256i` is eight int32 lanes, as `__m128i` is four. A call that gives or returns a 256-bit vector by value is an
error where one of the caller and the function called has AVX and the other not, as clang's "changes the ABI": the
two would look for it in different places; so is such a call through a pointer or a virtual function, where kpp
cannot tell which the function called is (interop/avx_vector_by_value_without_avx_is_error). Two functions without
AVX pass one as SSE passes it, as clang does (where it warns). The operations built print what clang 19's print
(interop/gcc_target_attribute_gives_a_function_sse3_ssse3_and_sse41, interop/avx2_integer_operations); another
`_mm256_` one is an error until it is built.

### 12. The build description: build.kpp (decided 2026-10-31)
A project's builds are described in `build.kpp` at its root: kpp, run by the compile-time
interpreter, so it can compute but only describes (no I/O, no processes, no C). The project's code
is in `src/`, its own libraries and its copies of registry releases in `libraries/` (copies it may
change, decided 2026-12-03: section 35); registry libraries it keeps no copy of stay in a shared
cache, and `build.lock` pins every registry library. One project may build several executables
from shared sources, a target leaving files out (Factorio's `Main`) rather than having its `main`
replaced. With no build.kpp, `src/` is one executable with debug and release. Writing `project.use("json")` adds a
library: the next build finds it (`libraries/`, cache, registry) and records it in build.lock. Until
the registry exists, a release brings the official libraries in its `libraries\`, found after the
project's own copy (kovarex, 2026-11-04: the installed kpp alone is enough; build.md, "Where
`use("json")` looks"). In
the project's directory the compiler alone builds it (`kpp`, `kpp --release`). A kpp library is a
project without an executable: its build.kpp says `project.library(NAME)` with its version,
license, minimum kpp, source roots and test roots, its sources join the program of whatever uses
it, and `kpp --test` runs its tests (build.md, "kpp libraries"). Details, the research behind it
and what it needs: [build.md](build.md), "The build description".

**Targets and configurations (decided 2026-11-01).** kovarex: "One axis is built targets, libraries
etc. Second axis is configuration, aka debug, relase, fast relase, valgrind etc. Each named
configuration contains a list of config constant defining it (mainly). When selecting what to
build, we select target + configuration". build() runs once and declares the matrix: named
configurations (`project.configuration("fastdebug", "debug")`, debug and release built in) hold
`config::` constants, `optimize`, `debugInfo` and compiler options; constants are set for the
project, a configuration, a target and a cell, the command line's `--config` over them all. `kpp
TARGET CONFIGURATION` builds one cell into build/<configuration>/<target>.exe, with its own compile
server and cache. On "If configuration is SteamRelease and BuildTarget is FactorioMain: do
something special": an optional `void configure(Cell& cell)` runs once per cell on copies of its
target and configuration. Visual Studio gets one project per target and one solution configuration
per named configuration; the language server checks the chosen cell. Details:
[build.md](build.md), "Targets and configurations".

**Library options (decided 2026-11-01).** kovarex: "when I add new library to my project, I should
have some clear way to get noticed of what config values should be provided to the library, with
defaults or something." A library's build.kpp declares each option with a type, a default (none:
required) and a description (`zlib.option("debug", false, "...")`); its code reads
`config::zlib::debug`. Users set it through `use("zlib").config(...)`, a `zlib::NAME` constant of the
project, a configuration, a target or a cell, or `--config zlib::NAME=VALUE`. An unset required
option, an undeclared one and a value of the wrong type are errors; `kpp options` lists each cell's
values and who set them. Details: [build.md](build.md), "Library options".

**config:: defaults in source (decided 2026-11-04).** kovarex: "yes config:: default should exist. I
would imagine, that libraries can also define their own configs, which can have default, so the
library can be used without filling many values, but the library user can specify them if they
want." A file declares one at its top level, first on its line: `config bool finalRelease = false;`,
`config i32 level = 6;`, `config StringView mode = "fast";`, `config Platform home = Platform::Linux;`
(an enumeration named as from the global scope); `config i32 port;` has no default and is required.
A library's is `config::LIB::NAME`, the program's `config::NAME`. The default is the lowest value:
anything that sets it (build.kpp's project, configuration, target, cell, use(), `--config`) wins, its
value checked against the declared type. Errors: a required one nothing sets, two declarations of one
name that differ, a value of the wrong type, a declaration of kpp's own (debug, platform, mingw,
tests), a library's name declared both in source and by build.kpp's option(), and a `config`
declaration anywhere else (in a namespace, a class, a block). A top-level `config` followed by a name
is always one: a type named `config` there is an error. kpp reads the declarations from the tokens
(src/config.cpp) before any file is parsed, since the parser's declaration-scope if constexpr,
`when` and `requires` read config:: values; the parser never sees one. kpp takes a library's as its
options (`kpp options` shows the default and where it is declared). option() stays for now; whether
source declarations replace it is open. Details: [build.md](build.md), "config:: defaults in
source"; specs tests/spec/kpp/config_default_*.

**What build.kpp can run (decided by kovarex, 2026-11-16, option A+ of the analysis "build.kpp and running
scripts"; amended on 2026-11-24, "Command steps" below: the project being built may run commands).** kovarex: "The fact, that we can build the version from build itself, unlike in C++ version,
where it had to be done in various git hooks is nice. But I'm worried, the build.kpp can now run any script,
which looks like a huge security hole." build.kpp itself never could (the interpreter has no I/O), but the
root project's description named shell commands kpp ran: before-build (under `--check` too), after-build,
and compiler flags (clang has flags that load a plugin into it). The rule: building, checking or opening a
project runs only kpp and the compilers, never a command or program the project names; what projects used
commands for, kpp does itself, typed:
- the build number and revision from git, and a file's text: `buildInfo()` (docs/build.md, "Build
  information"; built 2026-11-16);
- copying or linking the executable and writing a missing config file after the build:
  `linkAfterBuild`, `linkAfterBuildIfThere`, `writeAfterBuildIfMissing` (docs/build.md, "Steps after the
  build"; built 2026-11-16);
- kpp options and clang flags a configuration or a cell gives (`argument`, `clangFlag`, `cFlag`) are an
  allowlist, as Go's cgo flags are (Project/Describe.cpp, allowedKppOption and allowedClangFlag; built
  2026-11-16): kpp's own options that name no program, sysroot, standard library or output (not
  `--clang-flags`, `--sysroot`, `--std`, `--exe`, `--emit-llvm`, `--cinclude`, `--lib`, `--exclude`, which
  have their own build.kpp calls where they are needed), and clang flags of one word that change only how
  code compiles (-O, -D, -U, -W, -g, -f and -m but -fplugin=, -fpass-plugin= and -mllvm, -std=, clang-cl's
  /O /D /W /EH /Zc: /arch: /std:); anything else is an error naming it. Tested by tests/project.ps1,
  section buildinfo;
- before-build and after-build commands are removed (2026-11-16, after the game's build.kpp moved off them,
  wube/Factorio #8763): one still given is an error naming what replaces it. kpp's own `--before-build`
  and `--after-build` of `--generate-visual-studio-files` without a build.kpp stay: a person types them.

**Command steps: the project's own commands come back (decided by kovarex, 2026-11-24).** The rule above was
too strict for a build that replaces FASTBuild everywhere (kovarex: "We already know we want to eventually
drop fastbuild, it should be all in kpp"): the game's Mac build runs `dsymutil`, `lipo`, `actool` and
scripts of its own after the link, and its Linux build generates Wayland protocol headers and builds
OpenSSL, all as FASTBuild `Exec()` nodes that run only when their inputs changed (a Factorio Mac developer's
list, 2026-11-23). What every other build tool does was looked at (make, CMake, MSBuild, Xcode's script phases,
FASTBuild, Cargo's build.rs: all run what the project names, without asking; Go alone runs nothing), and
kovarex decided: "if that is the norm, lets not complicate our life, and allow to make these commands as
well in build.kpp (the project, not libraries)". So:
- **The project being built may declare commands**, as steps of a target: `game.step("dsym").run("dsymutil",
  {"{exe}", "-o", "{exe}.dSYM"}).input("{exe}").output(...)` (docs/build.md, "Command steps"). A step is a
  program and a list of arguments, with no shell between; the files it reads and writes; and the steps it
  comes after.
- **A library may not** (kovarex: "libraries are libraries"): a build.kpp that declares a kpp library and a
  step is an error, for a library inside the project's repository too, so using a library still runs none of
  its code on your machine. The root project declares the steps its libraries need.
- **Only a build runs them.** `--check`, the language server and the generation of IDE files run no command;
  a step that is wrong (a circle, an output outside the project) is still an error under `--check`.
- **Only when out of date**, by size and time of the files it reads, a missing file it writes, a changed
  command, or a step before it that ran: a build with nothing changed starts no process.
- **No prompt** before the first build of a clone (considered, and left out: no build tool has one, editors
  do, and kpp's editor support runs nothing). kpp prints each command as it runs it.
- What stays from 2026-11-16: `beforeBuild` and `afterBuild` (a shell command line around every build) are
  errors; buildInfo() and the typed after-build steps stay the way to do what they do; the allowlist of kpp
  options and clang flags stays (a flag that loads a plugin would run code under `--check` and in the
  editor too).
- Not built yet: a step over several cells (a universal binary's `lipo` of the arm64 and the x86-64
  builds), steps run in parallel, and a typed step that copies a directory.
What stays: `debug(...)`'s command, which names the program F5 and `--run` start (the person starts it), and
`kpp measure`'s compare commands, which run only when a person types `kpp measure --compare`.

**build.kpp.user: each person's own settings (decided by kovarex, 2026-12-02).** kovarex: "We should start some
kind of config file, so people can specify some rules for how things are compiled: First thing what I want to do, is
how many different configurations are kept in memory. Now, my friend was trying kpp, and he had 4 different
configurations in memory, and the compile server rose to 50+GB and it was too much. So there should be some kind of
per user config file in the root folder of the project. It would be auto-generated by kpp when there is not one. For
starters, the first config value would be this maximum amount of configurations kept in memory, a default would be
2." So: `build.kpp.user` beside build.kpp, never committed (`kpp new`'s .gitignore names it; `*.user` is in most
already), written by a project's command with every setting at its default and a comment saying what it does when
the project has none. Its lines are `NAME = VALUE` and `//` comments, read by kpp itself: it describes no build,
only how this machine runs them, so it is no kpp code for the interpreter as build.kpp is. A name kpp does not
know, a setting given twice and a value out of range are errors, and the command builds nothing until it is fixed.
The first setting, `maxConfigurationsInMemory`, counts configurations as kovarex named them: a configuration is
the compile servers of its cells, one per target (the game's debug is factorio's and factorio-test's), and when
one more is built, the servers of the configuration used least recently exit, each server checking itself between
its builds, never during one. build.kpp's description's server and `kpp --test`'s (built in kpp's run cache) are
not counted. Details: [build.md](build.md), "build.kpp.user".

**What a library's build.kpp can do (audited 2026-11-11 at kovarex's request: "can a bad-actor
library added to my project, through its build.kpp, do something unexpected on my computer?").**
A build.kpp runs in the compile-time interpreter, in a kpp process of its own (Project/Describe.cpp,
describeCommand), compiled with projectlib and the settings kpp writes: it cannot read or write a file,
start a process, reach the network or the environment, or call C (a function without a body is no
constant; the interpreter runs memcpy, memmove, memset, memcmp, memchr, strcmp and strlen itself, on
its own values), and its steps and memory are bounded. Its one output is the description text, which
kpp parses; a used library's description is untrusted, since its build.kpp may overload projectlib's
helpers and write any text. Of a used library's description kpp takes only its library section (name,
version, licence, minimum kpp, roots, use(), system libraries, options, unscoped, thisReference, and its
C include directories, `cInclude`, decided and built on 2026-12-03, section 35): its executables,
configurations, before- and after-build commands, debug commands, compiler and linker arguments, the
project's C include directories and `kpp measure` commands are the project's own build.kpp's alone,
and a used library that declares C libraries is an error. What it could still point kpp at is checked
(Project/Describe.cpp; tests/project.ps1, section libraries):
- A library's roots and test roots are inside its directory, after links and junctions are followed;
  one outside is an error before any file of it is read (it would put any directory's .kpp files into
  the program).
- A library's C include directories (`cInclude`) are inside its directory too, checked the same way: the
  C import reads headers from them for every program that uses the library (one outside would let it
  read any directory's headers).
- A system library (`systemLibrary(NAME)`) is a name: letters, digits, `_ . + -`, not starting with
  `-`, optionally after one `:` (`:libssl.a`); kpp passes it to the linker as `-lNAME`, and a path or
  a name read as an option is an error, for a project's own too.
- A used library's `use(NAME, local(PATH))` names a directory inside the one holding the library, its
  own or a sibling's (factorio-in-kpp's minizip uses `../zlib`); the project's own build.kpp may name any.

- A used library's `extern "C" import` (a file under a `--library-root`) names a header of the include
  directories: a relative path without `..` or a drive, which clang finds only in the target's system
  directories and the project's own `--cinclude` ones; an absolute path or one with `..` is an error
  before clang runs (kovarex, 2026-11-11: "allow reading its own directory + system headers, not
  anywhere on the disc"; Driver/CImport.cpp; specs interop/library_c_import_*). A used library cannot
  give clang C text of its own, so it has no `#include` or `#embed` of a path either.

What it cannot be kept from: a used library's code runs natively wherever the program or its tests run
(as in every language's packages; kovarex: "that is general problem, I just wanted the build running to
not be dangerous"), and its build.kpp sees the command line's `--set` values.

**The game's DEBUG as config::debug (decided by kovarex, 2026-11-02).** "Obviously we need B the
proper way, we need to have debug and release configuration working properly." The converter
preprocessed the game as Factorio's FastDebug (DEBUG and _DEBUG defined), so the kpp release build
was FastDebug's code without kpp's asserts: 392 DEBUG conditionals compiled in, IsDebug true, a
HashSet in every TransportLine (found by thread B measuring the release build against C++). Each
conditional on DEBUG, _DEBUG or NDEBUG becomes `if constexpr (config::debug)` (NDEBUG
`!config::debug`) at the scope it stands at: function bodies (273), class bodies (61: debug-only
members) and namespace scope (57). A condition's platform parts fold first (`defined(WIN32) &&
!defined(DEBUG)` is `!config::debug`). The converter converts the game twice, with DEBUG and without,
marks each conditional in both, and merges the two texts per file; a difference outside the marks is
reported, never chosen silently. A discarded config branch in a function body is not name-checked,
so it may name what only the other configuration declares (spec
kpp/config_debug_branch_names_debug_only_members). The unit tests' CRCs and the menu maps are checked
in both configurations, and the release build is checked to hold no DEBUG code.

As converted (thread C, 2026-11-02):
- `kpp --convert --convert-marks [--convert-release]` converts the game as FastDebug or as Release
  preprocesses it (Release: NDEBUG for _DEBUG and DEBUG, no DISABLE_EXPRESSION_ID, as fbuild.bff's
  .BuildVanillaRelease), each #if group marked where its first and last directive stood, and each use
  of a macro of the file marked too (a macro may be defined otherwise in the other configuration: Lua's
  api_check, GameRenderer's CHECK_AND_ADVANCE_STATE). `kpp --convert-merge DEBUG RELEASE OUT CHOICES`
  makes the two one text. A group whose two texts are the same is written once, whatever its condition:
  so the platform parts of a condition fold, and a macro that a configuration's #if defines is
  followed to its uses, with no condition parsed. A group whose texts differ, where a statement,
  member or declaration stands, is written by section 19: each declaration of one configuration as
  `when (config::debug)` (`when (!config::debug)`), a local, member, static or namespace-scope one alike,
  so it is the enclosing scope's (a later group's use sees it, an object lives to the end of its block,
  a member is in the layout where the configuration has it); one declaration in each that differs only
  in its initializer as one choosing, `static constexpr u32 ITERATIONS = config::debug ? 16 : 128;`;
  and the statements between as `if constexpr (config::debug) { ... }` blocks, in order. Comments
  alone, no code in either text, of one configuration or the same in both (white space aside), are the
  comment, once, in no block (2026-12-06: the converter's `// macro written out at its uses: X` where
  one configuration defines X); comments that differ keep their conditions. A macro's use as a
  statement is `if constexpr (config::debug) { debug; } else { release; }`. A difference anywhere else
  is reported, and fails convert.cmd.
- A group whose debug text is its release text with asserts (Lua's check_exp, `(lua_assert(c), (e))`
  in debug and `(e)` in release) is written as the debug one: kpp's assert is the configuration's own
  (nothing, its expression unchecked, where config::debug is false).
- overrides/configuration-choices.txt takes a group no `if constexpr` can choose between from one
  configuration for both, with the reason: Main.cpp's create-console option, a part of a cxxopts
  call chain that exists in Release only.
- The converter's own rewrite of a header's macro now stands over the header's definition (C++ files):
  AlwaysInline.hpp's ALWAYS_INLINE, nothing under DEBUG and `__forceinline` otherwise, is
  `[[forceinline]]` in both. A function-like macro that is nothing (CHECK_AND_ADVANCE_STATE in
  Release) is expanded to nothing at its uses, where its uses were left as calls before.
- Counts (C:\Factorio 4c178a5b915, the whole conversion): 4,811 files, 554 groups whose
  configurations differ, in them 159 declarations written `when` and 5 initializers choosing; 459 groups
  whose configurations differ by asserts alone, 1 chosen.
- convert.cmd checks it (tests\configurations.kpp and debug-only.py, "configurations"): the converted
  BuildConstants' IsDebug is true in debug and false in release (`IsDebug = config::debug ? true :
  false`), and TransportLine's referenceSet and Rcu's writeLockCount occur only where config::debug is
  true, in a `when (config::debug)` declaration or an `if constexpr (config::debug)`.
- The scope question (2026-11-02) is answered by section 19: TestNoisePerformance's ITERATIONS chooses
  its value; FogShaderRenderLogic's ROW_STEP is two `when` constants of one name (its release one has a
  comment of its own, which one choosing would lose), and the `static_assert` after them names the one
  that exists; LogisticManager's neighbors, DeliverJob's point, LatencyOneTimeEffect's itTick and
  TextureCopyHelperDX11's sourceWidth are `when` locals.

**The game's FinalRelease as config::finalRelease (thread C, 2026-11-04).**
The official builds are FinalRelease of the all-in-one target: Release with FINAL_RELEASE,
PACKAGED_BUILD and ALL_IN_ONE=1. `kpp --convert-final` converts the game so (with --convert-marks),
and `--convert-merge DEBUG RELEASE OUT CHOICES FINAL` merges the three. All three defines come and go
together, so one constant, `config::finalRelease`, chooses them:
- A group whose release and final texts are the same is chosen by `config::debug` as before. One
  whose debug and release texts are the same, but whose final text differs, is chosen by
  `config::finalRelease` the same way: `when`, `config::finalRelease ? a : b`, `if constexpr` (197 in
  the game). A final build is never a debug one (BuildConstants.hpp's #error).
- One whose three texts all differ (2: IMGUI_ENABLED blocks, which FinalRelease leaves out, with
  DEBUG groups inside) has its debug and release texts merged first, and that text against the final
  one. A `when` inside reads `when (!config::finalRelease && config::debug)`.
- Links of an if-else chain that one configuration alone has (`#ifndef FINAL_RELEASE else if (b)
  {...} #endif`: Main.cpp, PlayerData.cpp, the tests' TestRun.cpp) keep their places, each condition
  joined with the configuration's: `else if (!config::finalRelease && (b))`, `else if
  (!config::finalRelease) x;`. A static_assert of one configuration (Map.cpp's) is
  `static_assert(!config::finalRelease || (c), "...")`.
- A group inside an expression is taken from one configuration (overrides\configuration-choices.txt,
  `release`, with the reason). There are five: SpriteLoaders' PACKAGED_BUILD condition, the developer
  options frame, and three cxxopts developer options. So the kpp final game keeps those developer
  options, and refuses only the internal mods' 16-bit sprites, as Release does.
- The program declares the constant with its default (build.md, "config:: defaults in source"):
  libraries/CommonUtil/FinalRelease.kpp, an added file of the conversion, holds `config bool
  finalRelease = false;` (CommonUtil, as Agui reads it too). factorio-in-kpp's final configuration
  sets it true; every other build, kpp alone included, takes the default (until 2026-11-04 the
  scripts passed `--config finalRelease=false`).

**The game's platforms as config::platform (thread C, 2026-11-05).** The game is converted as Windows
and as Linux too (`--convert-platform linux`, clang's x86_64-linux-gnu predefines and fbuild.bff's
Linux defines), each configuration's two texts made one by `--convert-merge-platform` as the
configurations are (`config::platform == Platform::Windows`, `== Platform::Linux`, each named, never
an `else`), then the configurations by `--convert-merge` (convert.cmd, since 2026-11-05;
CONVERT_LINUX=0 converts Windows alone).

**The game's build variants as config constants (kovarex, 2026-11-16: "bring those back using our
when/ if constexpr etc logic instead of #if/#ifdefs").** Factorio's packages are seven builds
(scripts/deploy's modes): the game (Space Age), the base game (no SPACE_AGE), the demo (DEMO,
DISABLE_UPDATER, no SPACE_AGE), the headless server (HEADLESS), Steam's with and without Space Age
(STEAM, DISABLE_UPDATER) and Steam's demo. Until 2026-11-16 the game was converted as the first alone,
and the others' code was gone. Each variant is now a config constant, declared beside finalRelease
(overrides/added/CommonUtil/BuildVariant.kpp): `config::steam`, `config::demo`, `config::headless`
(false by default) and `config::spaceAge` (true). DISABLE_UPDATER has none of its own: the builds that
define it are the Steam and demo ones, and its groups are chosen by those two. The game is converted
for each of the 16 combinations of STEAM, DEMO, HEADLESS and SPACE_AGE (`kpp --convert-define NAME`,
`--convert-undefine NAME`; DISABLE_UPDATER with STEAM or DEMO), and the 16 made one by
`--convert-merge-flag OFF ON OUT CONDITION`, which makes two conversions one as two platforms are, a
constant at a time: spaceAge, headless, demo, then steam (programs/factorio/variants.ps1, from
convert.cmd's each configuration and platform, before the platforms and the configurations; 16
conversions of about 26 s each, four at a time; CONVERT_VARIANTS=0 converts the game's build alone).
The two sides of each merge differ in that constant alone, every other one's choices made alike in
both, so a group one define decides is chosen by its constant alone, and one that several decide
(ApplicationVersion's BUILD_MODE: "steamdemo", "steam", "headless", "demo", "full") is chosen by each
in turn, right for every combination. Merging the shipped builds alone, two at a time, was tried first
and dropped: right for those seven, but a group was chosen by whichever constant told the two sides
apart, `isSpaceAge()` nested in `steam`, `demo` and `headless`. Combinations no package is built from
(Steam's headless server) cost conversions, not code. build.kpp's configurations set the constants
(`final-steam`, `final-demo` ...). The Steam API is called through Valve's flat C API and its manual
callback dispatch (programs/factorio/native/generate_steam.py writes kpp_steam.h from the SDK's
steam_api.json, the callback structs with the SDK's packing; their layouts are checked against the C++
SDK's on Windows and Linux).
- A link of an if-else chain that a variant alone has is joined with its constant, as a configuration's
  is (`else if (!config::demo && (...))`), not the whole if statement written once per variant; links on
  both sides of a merge are joined each with its own side's constant, one chain. Such a link's code then
  compiles in every build, so a link that calls what a variant alone declares calls a function every
  build has instead (source-edits.txt: Main.cpp's --apply-update, --benchmark-frame and the updater's).
- A merge's two sides line up again where an earlier merge widened a statement on one side alone
  (Main.cpp's option chain), and a class's `{` is told from a list's by its code, its comments left out.
- The fix passes (explicit by default, nullptr, `This::`) check the checkout in the packages' builds too,
  so that code only a variant compiles is fixed as the rest is; convert.cmd's "variant errors" gate checks
  the game, Main.kpp too, in the game's, the base game's, the demo's and the headless server's builds (0).
- Where a merge writes a constructor once per variant for one member initializer (EntityPrototype's
  `#ifndef DEMO nextUpgrade(...)`), the kpp branch writes it once, the initializer choosing:
  `nextUpgrade(config::demo ? IDConnector<EntityID>() : IDConnector<EntityID>(input, "next_upgrade"))`.

**One spelling on every platform (kovarex, 2026-11-05).** Code that differs between the platforms
outside an #if group cannot be merged, so a name the game spells per platform is one spelling,
declared per platform:
- Strings are UTF-8 on every platform; kpp has no wide or native string literal. The game's wide
  strings (`L ## x` in AppManager's ARG_STRING_TYPE and the tests' ForkTask STR, wchar_t program
  arguments, StringUtil::NativeString) are UTF-8 Strings on Windows as on Linux, converted to wide
  only where the Windows API takes them: wmain's arguments (converted to UTF-8 before fmain, which
  takes `char**` on every platform), ShellExecuteW's parameters (AppManager) and CreateProcessW's
  command line (ForkTask). A path's text in them is its `string()`, UTF-8.
- These are hand edits of the C++ before the converter reads it: programs/factorio/overrides/
  source-edits.txt (`@ FILE: why`, the old lines after `- `, the new after `+ `; every occurrence is
  replaced, on every platform and configuration, and an old text the file no longer has fails the
  conversion, so an edit is never silently stale).
- A C header's macro with a known kpp spelling is that spelling on every platform: errno is
  `(*platform::errnoLocation())` (the stdlib's accessor: `_errno()`, glibc's `__errno_location()`,
  FreeBSD's `__error()`), alloca is the builtin `__builtin_alloca`, which the C import declares on
  every target (malloc.h made it `_alloca` on Windows, glibc and SDL_stdinc.h `__builtin_alloca`). INVALID_SOCKET is a name on both: the game's constant on Linux,
  winsock2.h's, which the C import takes, on Windows.
- A string macro written out at its uses is marked there with the literals it joins, and a use
  whose literals differ is one expression choosing: InputState's `"left-" WIN_KEY_NAME` is
  `(config::platform == Platform::Windows ? "left-" "windows" : "left-" "super")`. A declaration whose
  initializers are literals that differ, strings included, chooses its value as a configuration's
  does: `const auto PLATFORM = config::platform == Platform::Windows ? "win64" : "linux64";`, also
  where a group holds several declarations of which some are the same.
- A use of a macro that is another name (FileOperations' ftello64: `_ftelli64` or `ftello`) is
  marked too, and differs as a group does.
- A group whose platforms' texts differ where no statement or declaration stands (a link of
  cxxopts' option chain, an entry of a brace list or an enum, a constructor's initializer, `||
  condition` in an `if`, the `if (signal != SIGHUP)` before a statement) is widened, on both alike,
  to the statement or declaration around it, which each platform then has whole: `if constexpr
  (config::platform == Platform::Windows) { ... }` and `... Linux) { ... }` blocks, or a `when`
  declaration for each (a constructor, an enum, a variable). The statement's other groups are inside
  it with their marks, and the configurations' merge after it merges them there.
- The forward declarations a converted file keeps at its top (a class no file of the platform
  defines: ChildProcessAgent on Windows) are both platforms' together, one platform's own `when`
  that platform (`when (config::platform == Platform::Windows) class ChildProcessAgent;`).
- Lua's hexadecimal numbers are lobject.c's own lua_strx2number on every platform, as on Windows
  (Linux's luaconf.h made it strtod: a source edit).
- StackWalker is Windows' alone (not in Linux's build): its files `requires config::platform ==
  Platform::Windows`. So is a file whose code is all in #if groups the other platform leaves out
  (the DX11 files, inside `#if defined(WIN32)`): its platform's text as converted, so that the
  configurations' merge merges its groups as before (as one platform group it was each definition
  twice, `when (config::finalRelease && ...)` and `when (!config::finalRelease && ...)`).
- The platform merge writes each group's marks back as they stood (alone on their lines or within
  one), so that the configurations' merge after it cuts each configuration's text alike.
- The C libraries (ogg, zlib, glad, zstd, minizip, fontstash, trio, stb_image) are converted for both
  platforms too (--c-sources with --convert-platform linux: the build's Linux defines and clang's
  predefines as C, release, glibc's LP64 limits and x87's long double; the Windows names their #if
  chains test are known undefined there) and merged by config::platform, each C macro's use marked
  as the game's are. Their own differences are source edits (c-libraries\NAME\source-edits.txt):
  xxhash's XXH_swap32 and XXH_swap64 are its functions on every platform, minizip's snprintf the C
  library's; and trio's TRIO_NO_FLOORL, TRIO_NO_CEILL and TRIO_NO_FMODL keep it from C's long double
  functions, which kpp calls on no platform but Windows (where long double is double).
- Texts that differ in comments alone (zlib.h's list of the library's names) are Windows'.
- The POSIX headers the game's Linux code includes (unistd.h, poll.h, termios.h, sys/socket.h,
  arpa/inet.h, netdb.h, sys/wait.h, arpa/nameser.h, resolv.h...) are imports by their paths, Linux's
  alone in c-imports-linux.kpp; a header only another platform's #if branch includes is no file of
  this one (RazerChroma's SDK headers are Windows' alone); each platform's build leaves out the
  other's files, as fbuild.bff's (Windows' PngLoad, StacktraceToStream and UnitTest++'s Posix
  SignalTranslator, Linux's minizip iowin32), so they are files of one platform; crc32fast is little endian without its own
  __LITTLE_ENDIAN and __BIG_ENDIAN (glibc's endian.h has them).
- Member macros are each platform's (winsock2.h's s_addr and s6_addr on Windows; glibc's s6_addr,
  sa_handler, st_mtime and ifa_broadaddr on Linux), marked so a statement using one is each
  platform's; an if-else chain whose links differ by platform is each platform's whole if statement
  (a link joined with `config::platform == ...` compiled the other's code: zlib's _wopen);
  SIG_DFL is nullptr; intrin.h is imported on every platform (immintrin.h off Windows).
- Windows-only replacements that were override definitions (CrashHandler's minidump without SEH,
  InterruptibleStdioStream's read with fgets) are source edits of the Windows branches, so Linux keeps
  its own code. The game's Linux code that assumed what kpp does not have: a path is wide text on
  every platform (its Path widens UTF-8 as on Windows), the last write time comes from stat, no C++
  ABI names (demangle and the current exception's type), no inline assembly (zstd's cpuid: GCC's asm
  statement is built since 2026-12-01, and zstd's source edit keeps x86's asm out until zstd is
  converted for arm64 too, merged by config::arch), no long double functions (trio's powl, a test's
  nexttoward as nextafter).
- FreeBSD is converted too (`--convert-platform freebsd`): with the game's Linux code (its defines,
  LINUX among them: FreeBSD runs the POSIX code the game has for Linux) and clang's
  x86_64-unknown-freebsd14.3 predefines (tools/ports/freebsd-predefines.txt). Linux's and FreeBSD's conversions
  are merged first (`--convert-merge-platform LINUX FREEBSD OUT Linux FreeBSD`: 3 groups differ in the
  game), then that with Windows' (`... Windows Linux,FreeBSD`: the second platforms' condition
  `config::platform == Platform::Linux || config::platform == Platform::FreeBSD`), the C libraries
  alike. What FreeBSD does not have of Linux's is a source edit (no inotify: no directory watching; no
  malloc_trim); its member macros are its own (sa_handler, s6_addr, ifa_broadaddr), and PosixMacros.kpp
  has FreeBSD's sys/wait.h macros beside glibc's. A choice's second arm (`?:`) is Linux's and
  FreeBSD's together; another platform (macOS) takes it until it is converted as itself. In the second merge, a
  `when` or an `if constexpr` block of the first one keeps its own condition where its platforms are among the
  second side's (`when (config::platform == Platform::FreeBSD)`, not `when ((config::platform == Platform::Linux ||
  config::platform == Platform::FreeBSD) && config::platform == Platform::FreeBSD)`; the block as it is, not in a
  block of the second side's condition), and a declaration or a run of statements that Windows has as it is and the
  second side as its first item, a `when` or a block of some of its platforms, the same text, is written once, of
  both (`config::platform == Platform::Windows || config::platform == Platform::Linux`); statements the first merge
  wrote whole for each platform (a table whose entries differ inside its braces) line up with Windows' text of
  them, several in a file (2026-12-06: OpenTTD's settings tables and game options window, Windows against Linux and
  macOS: "the platforms differ outside an #if group"; cppinput c_tables_of_three_platforms). An asm statement
  (`__asm__ __volatile__ (...)`) is a statement, not a declaration that a `when` takes (OpenTTD's cpuid, Windows' and
  Linux's: kpp refuses `when` there).
- macOS is converted as itself (`--convert-platform mac`, 2026-12-05, for OpenTTD's macOS build, which until then
  converted as FreeBSD): Linux's defines with the build's predefined macros (Apple clang's, --convert-predefines), its
  C headers' macros its own. Its member macros are FreeBSD's (sigaction's sa_handler, in6_addr's s6_addr, ifaddrs'
  ifa_broadaddr: BSD's) but sys/stat.h's times (`st_mtimespec.tv_sec`); sys/select.h's FD_SET, FD_CLR and FD_ISSET
  call the SDK's inline functions, which check the descriptor against the set's size (`__darwin_fd_set((fd), (set))`:
  its set is an array of __int32_t, and it has no __fd_mask); sys/_endian.h's htons, ntohs, htonl and ntohl, macros
  alone there (no function of those names is declared), are libkern's swaps, `((__uint16_t)_OSSwapInt16(x))` and
  `(_OSSwapInt32(x))`. OpenTTD's network code converted as FreeBSD had 13 "'__fd_mask' is not declared" and htons,
  ntohs and htonl undeclared (cppinput macos_fd_set_byte_order_and_member_macros). Apple's headers that OpenTTD's
  macOS code includes are C imports by their paths, as the POSIX ones are: CoreServices.h and ApplicationServices.h
  (CoreText's fonts, CoreGraphics), CoreFoundation.h, AvailabilityMacros.h, mach-o/arch.h, sys/mount.h, sys/sysctl.h
  and iconv.h, and its macOS game's AudioUnit.h and AudioToolbox.h (the sound and music drivers, cocoa_s.cpp and
  cocoa_m.cpp); they were removed as headers the conversion did not know, their names undeclared (no cppinput case:
  a case runs on Windows too, which has none of them). CoreFoundation's CFSTR("text"), a CFStringRef of a literal,
  is CFString.h's own function where clang's builtin is not, `__CFStringMakeConstantString("text")`: the same immortal
  string for the same text (a CFRelease of it does nothing, as of the builtin's), the C import having no function-like
  macro (OpenTTD's font_osx.cpp, `CFSTR("en")`: "'CFSTR' is not declared"; cppinput macos_cfstr_constant_strings).
- convert.cmd: the whole game's platform merge has no problem (C:\Factorio 4c178a5b915, debug: 246
  groups whose platforms differ, 34 files of one platform), and the merged tree built for Windows
  passes as before (headline 0, tests errors 0, smoke tests 16/16).

### 13. Integer types and sizes (decided 2026-11-01)
kovarex, 2026-11-01:
- "Distinct fixed types, deprecate long".
- "in Factorio, we mostly used the uint32_t and such, so I know what exactly I'm dealing with, it
  should be the standard and language standard names, in C++ these are just custom made macros. It
  shouldn't be uint32_t, it should be the simple ones u8, u16, u32, u64, i8, i16, etc".
- "int, unsigned int, short etc, they become deprecated, I always didn't like that they were so
  ambigous."
- "all the sizes should be unsigned not signed".
- On the size width, decided by measurement on Factorio: "If it doesn't make a difference... just
  have one String/Vector". It made none: sizes are u64 (below).

**The rule.**
- **kpp's integer and floating types are the built-in names** `u8 u16 u32 u64 i8 i16 i32 i64` and
  `f32 f64`. They are the standard way to write a number in kpp. Each is one of C++'s types under
  another name (`u32` is `unsigned int`, `i64` is `long long`, `u8` is `unsigned char`, `f64` is
  `double`), so C interop, layouts and overloads are C++'s: a converted `f(int)` beside
  `f(int32_t)` is one function.
- **The names are built in, as C++'s `int` is (2026-12-01).** What a bare name finds may not take one of
  them, `usize` included: a typedef, an alias, a class or enum, a class's own type, a function or variable of
  a namespace, a parameter, a template parameter or a local of that name is "`i32` is built in: it names a
  kpp number type, and only a data member, a member function or an enumerator may take its name (design.md
  13)". Those three may, as `this.`, an object, the class or the enum names them (`p.u32`, `Format::u8`; a
  bit-field `unsigned u32 : 32`, as C++'s tests write one). A lookup from kpp code finds no declaration of
  one, so a bare name of one is kpp's type in every file, beside such a member or declaration too (`sizeof(u32)`
  in a class with a member u32 is 4), and the library's code is not reported for one. Before, the names were
  the resolver's fallback where a lookup found nothing: a program's `typedef i64 i32;` made i32 eight bytes in
  every file, the library's too (an error only where the library's overloads of i32 and i64 became two of one
  function, and in none without the library), `struct f32` replaced f32 and a namespace's `using u8 = u16;`
  its u8, silently; a member u32 made a bare u32 in its class the member. Imported C keeps its own typedefs (a
  header's `typedef uint8_t u8;`, kpp's u8 where the two agree: the imported typedefs, below), and so does
  the C++ the converter reads. The converter drops a C or C++ alias of a number name for that same type
  (`typedef uint8_t u8;`, `typedef int32_t i32;`: Monocypher's in OpenTTD, found 2026-12-01, whose `typedef i32
  i32;` gave 4,509 errors of the library's code), keeps one for another type (an error), and renames a local
  or parameter of such a name (`size_t i16` is `usize i16_`). Specs language/kpp_number_name_declared_is_error
  and language/kpp_number_name_as_a_member_or_enumerator, cppinput kpp_number_alias_of_its_own_type.
- **C's names are for C interop.** These are `int`, `unsigned`, `short`, `long`, `long long`,
  `signed char` and `unsigned char` as numbers, and `int8_t` ... `uint64_t`, `size_t`,
  `ptrdiff_t`, `intptr_t` and `uintptr_t`. They are kept, with C++'s meanings, for the imported C
  headers and `extern "C"` declarations and blocks (a binding's aliases and C struct mirrors go
  there too). Elsewhere they are deprecated: `kpp --c-type-warnings` warns at each one, naming
  kpp's type, and is never an error. It is opt-in until the converter and the standard library
  have moved, then on by default; whether it later becomes an error is kovarex's call.
- **The types are C++'s, distinct** ("Distinct fixed types, deprecate long"). `char`, `signed char`
  and `unsigned char` are three types, and `int`, `long` and `long long` are three (the kpp v0
  section's "Types" has the rules and specs). `long` is as wide as the target's C `long`: 32 bits
  on Windows, 64 on LP64 targets.
- **Plain `char` (proposed, kovarex to confirm).** It stays as the text character type (a UTF-8
  code unit: String's element, literals), which is no C integer name and gets no warning. Code
  that computes with bytes as numbers writes `u8` or `i8`. The alternative is a new name (`c8`) with
  `char` deprecated like the rest; it buys nothing a reader needs, and every literal and String API
  would change.
- **`bool` stays. `float`/`double` (kovarex to confirm)** are, like the integers, C's spellings of
  `f32`/`f64`: either deprecated the same way (the converter maps them) or kept as plain synonyms.
  The game writes them 20,728 times.

**Proposed built-ins, for kovarex to confirm.**
- **`u128`/`i128`: yes.** LLVM has `i128` on every target. Add, subtract, compare and shift are a
  few 64-bit instructions on x86-64 and arm64, and multiply is about three. Division and remainder
  call compiler-rt (`__divti3`, `__udivti3`, `__modti3`): tens of cycles, as in C. clang accepts
  `__int128` on Windows x64 too, where MSVC has none. Tested here with clang 19 (`clang-cl`):
  division and remainder are right, but the link needs VS's `clang_rt.builtins-x86_64.lib`, which
  kpp would add to the link line. No Windows C API takes one, so calls between kpp functions are
  kpp's own. On Windows x64 clang passes an i128 argument by pointer and returns it in xmm0, and
  LLVM's own library calls followed another convention until recent fixes (LLVM issue 136428).
  So kpp calls compiler-rt only through clang's lowering, never declares such calls itself, and a
  spec covers each operation on every target.
- **`usize` is `u64`**, the width of every size (below), so the game's `size_t` maps to `usize`
  with no type change.
- **`f16` later, not now.** LLVM's `half` is a storage type everywhere. arm64 (every Apple M, and
  ARMv8.2 and later) has native half arithmetic. x86-64 converts with F16C and computes in float,
  except with AVX-512 FP16, which is rare. clang's `_Float16` on Windows x64 works but calls
  compiler-rt's `__extendhfsf2`/`__truncsfhf2` without F16C (tested). It is useful for GPU data;
  the game keeps its own half packing.
- **No `bf16`, no `f128`.** bf16 is storage with conversions only (AVX-512 BF16, newer arm64).
  f128 is soft-float everywhere (compiler-rt's `__addtf3` ..., about a hundred times slower).
  clang refuses `__float128` on Windows x64 ("not supported on this target", tested), and Apple
  arm64 has none.

**What the converter does (C), counted in factorio-in-kpp (src, tests and the converted libraries,
2026-11-01).**
- `uint32_t` 15,689 → `u32`; `int32_t` 14,017 → `i32`; `uint8_t` 5,453 → `u8`; `uint64_t` 2,135
  → `u64`; `uint16_t` 1,458 → `u16`; `int64_t` 837 → `i64`; `int8_t` 466 → `i8`; `int16_t` 345 →
  `i16`.
- `int` 6,623 → `i32`; `unsigned char` 209 → `u8`; `unsigned int` 72 and `unsigned` 26 → `u32`;
  `long long` 59 → `i64`; `unsigned long long` 53 → `u64`; `unsigned short` 22 → `u16`; `short`
  19 → `i16`.
- `long` 61 and `unsigned long` 24 stay `long` where they meet a C API (COM's LONG, zlib's uLong,
  GDI+, curl: most of them), else `i32`/`u32`.
- `size_t` 5,104 → `usize`, `ptrdiff_t` 26 → `i64`, `uintptr_t` 21 → `u64`, `intptr_t` 2 → `i64`.
- `char` 5,646, `bool` 34,224 and `wchar_t` 753 stay; `float` 10,553 and `double` 10,175 as
  decided above.

As converted (thread C, 2026-11-02, C:\Factorio 4c178a5b915; the conversion report's counts, the
converted C++ of src, tests, CommonUtil, Agui, cxxopts, StackWalker, Lua, crc32fast and UnitTest++):
- `uint32_t` 16,421 → `u32`; `int32_t` 14,110 → `i32`; `uint8_t` 4,938 → `u8`; `uint64_t` 2,158 →
  `u64`; `uint16_t` 1,432 → `u16`; `int64_t` 832 → `i64`; `int8_t` 459 → `i8`; `int16_t` 341 → `i16`.
- `int` 5,626 → `i32`; `unsigned char` 200 → `u8`; `unsigned int` 55 and `unsigned` 24 → `u32`;
  `long long` 56 (4 of them `long long int`) → `i64`; `unsigned long long` 53 → `u64`; `unsigned short`
  14 → `u16`; `short` 18 → `i16`.
- `long` 21 and `unsigned long` 23 stay, all of them: C's long is a type of its own, which kpp has no
  other name for, so writing `i32` would change the type (an overload, a `long*` for
  InterlockedIncrement). Whether they meet a C API is not the question until kpp names the type.
- `size_t` 4,683 → `usize`, `ptrdiff_t` 23 → `i64`, `uintptr_t` 21 → `u64`, `intptr_t` 2 → `i64`.
- `float` 9,915 → `f32`, `double` 10,122 → `f64`.
- Kept C's: inside `extern "C"` declarations and blocks, in literals and comments, plain `char`,
  `long double`; and the C libraries (converted by C's rules: zstd, stb_image, fontstash, zlib, trio,
  glad, minizip, ogg) and the hand-written or generated bindings (ImGui.kpp, glm.kpp,
  ComInterfaces.kpp), which are C interop. The names the converter writes itself (a printf piece's
  `uint32_t(x)`) and macro expansions are renamed too: it is a pass over the converted text.
- The parser read kpp's names as plain names where C's are known types: `(usize)-1` and
  `pi_v<f32> * x` (spec language/kpp_number_names_are_types_to_the_parser).

Each rename changes no type, so the IR is unchanged. C's checks are the ones in
C-integer-names-plan: map the new names back and get the old conversion byte for byte. C names
stay in the imported headers, the kpp-native shims (C) and `extern "C"` declarations. The standard
library wrote `int` 983 times, `size_t` 99, `long long` 98, `ptrdiff_t` 92, `unsigned long` 84
(Win32 bindings, which belong in extern "C"), `uint64_t` 62, `unsigned long long` 48 and `uint8_t`
41. It writes kpp's names since 2026-11-05 (1,025 places in core, io, platform and random, by
`--c-type-warnings`, the IR unchanged); C's stay in stdlib/clib (the C library's own interface),
in `extern "C"`, and for `long`, `unsigned long` and `long double`, which kpp has no other name for.

**The size width (decided 2026-11-01: u64, one String/Vector, by measurement).** Containers' sizes
and indices are unsigned (decided). The question was their width: `u32`, `u64`, or a
target-sized `usize`. kovarex asked: "In standard library, it used often size_t, as like the
'natural size', which was at the time solving the 32bit versus 64bit architecture switch (that is
how I saw it). But these days basically everything is 64bit (is it? research). Also research if
there is any impracticality, if standard library is built specifically around 64 bit types instead
of the generic size_t." H benchmarked the stdlib with u32 and with u64 sizes on Factorio (C made it
a one-line switch, removed with the decision).
- **Which platforms are 64-bit.** All of the desktops: Windows x64 and arm64; macOS, which has run
  only 64-bit code since 10.15; Linux. In Steam's survey, nearly every Windows and Linux system is
  a 64-bit one (Windows 11 64-bit 70.8% and Windows 10 64-bit 26.7% in December 2025). The consoles
  are 64-bit: PS4/PS5 and Xbox One/Series are x86-64, Switch and Switch 2 are arm64. So is mobile:
  iOS since iOS 11, and Google Play has required 64-bit since 2019. The 32-bit ones left:
  - WebAssembly's wasm32. Memory64 shipped in Chrome 133 and Firefox 134 (early 2025); Safari's
    status is unclear, and browsers cap a memory at 16 GB.
  - Microcontrollers (Cortex-M) and old 32-bit ARM Linux, which kpp does not target.
- **What 64-bit sizes cost.**
  - Memory: a Vector is {pointer, size, capacity}, 24 bytes with u64 against 16 with u32. Small
    containers inside hot objects (an entity's vectors) cost a third more, and so does cache.
  - Indices stored in data (Factorio's IDs and 32-bit indices) are a separate matter: they stay
    u16/u32 whatever the containers use.
  - Loops: a `u32` index on x86-64 must be zero-extended to address memory, and unsigned
    wrap-around is defined, so LLVM cannot always widen the induction variable or prove a loop
    finite. That can cost a vectorised loop. A `u64` (or signed) index has neither problem.
- **What 32-bit sizes cost.** Every container holds at most 4G elements (a 4 GiB byte buffer at
  most). The game was written against C++'s 64-bit `size_t` (5,104 uses), so with u32 sizes each
  place that passes a `size_t` to a size parameter narrows implicitly.
- **Other languages.**
  - Pointer-sized unsigned: Rust (`usize`, Vec is 24 bytes) and Zig (`usize`).
  - Pointer-sized signed: Go (`int`, 64 bits) and Swift (`Int`).
  - 32-bit signed: C# and Java (`int` lengths).
  - C++ is the pointer-sized unsigned `size_t`, regretted by many (Stroustrup, Sutter, Carruth),
    hence C++20's `std::ssize`.
- **Unsigned traps, and how kpp can help.**
  - `for (u32 i = n - 1; i >= 0; --i)` never ends.
  - `size() - 1` of an empty container is the largest value.
  - `a.size() - b.size() < 0` is never true.
  - A signed/unsigned comparison converts the signed side.

  kpp can warn of each: a comparison that is always true or false on an unsigned (`x >= 0`,
  `x < 0`), an unsigned subtraction compared against 0, and a mixed comparison (as C++20's
  `std::cmp_less` exists for it). Debug builds could trap a size subtraction that wraps.
- **What a decision changes.**
  - u64: one String/Vector everywhere, `usize` = `u64`, and the game's `size_t` maps to `usize`
    unchanged.
  - u32: C's switch, the game's narrowing sites, and a 4G limit.
  - Had the measurement shown a difference that matters, there were ways to have both:
    - a size-type parameter with a default (`Vector<T, u32>`);
    - separate compact containers (`CompactVector<T>` with u32 sizes, for hot objects);
    - a per-project setting. That one changes every library's layout, so kpp.net's packages would
      need a build per setting; it is the worst of the three.
- **The measurement** (H, kpp fe933d5b on Factorio 4c178a5b915).
  u64 against u32, with the same results as C++ at both widths (45/45 map checksums, 9,501/9,501
  unit-test CRCs):
  - time: release 0.983× on the 45 menu maps and 0.994× in the unit tests; debug 1.001× and 1.005×;
  - size: the exe +1.3% in release; peak commit +5.8 MB (median, release) of about 440 MB;
  - each container's header grows by the size fields (Vector 16 → 24 bytes, String 24 → 32), and
    nothing else does;
  - the reason u64 is not slower: the game indexes with `int`. At u32 that int becomes a u32 and is
    zero-extended for the address, which LLVM cannot hoist out of the loop (u32 wraps); at u64 it is
    sign-extended from an nsw counter, which induction-variable widening removes. `zext i32 to i64`
    in the release IR falls from 54,274 to 7,401.

  So the memory cost above is real but small, the loop cost goes the other way, and the 4G limit
  and the narrowing sites go away. Following kovarex's rule, every size is u64 with no switch:
  section 4's sizes bullet (C's) has the library side.

### 14. Text output: arguments in sequence, `Text`, `appendTo` and `<<` (decided 2026-11-01)

kovarex, 2026-11-01: format strings (`printf`'s `%d`, `format`'s `{}`) are fragile, because a text
that is not a literal can contain `%` or `{}` ("someone just does printf(someText)"), and C++
streams are not ideal either. kpp takes the form most languages chose (Pascal's `writeln`,
Python's and Lua's `print`, Go's `fmt.Print`, Nim's `echo`, Abseil's `StrCat`): the pieces as
arguments, one after another, with nothing parsed.

- **Calls:** `print("Hello ", name, " you are ", age, " years old");`. `print(someText)` prints the
  text as it is, always. `println` is `print` with a line end. There is no `printf` in kpp's
  standard library (kovarex, 2026-11-01); C's `printf` exists only as the imported C function that
  converted C code calls.
- **`Text`, the parameter type** (kovarex chose the name): a function that takes text from its
  caller declares `void log(Text text)` and is called as `log("Hello ", name)`, with no
  `log(format(...))` and no variadic template per function. A `Text` refers to the caller's
  arguments, like `StringView`: it is valid during the call only, and storing it (a member, a
  global, a return value, a capture that outlives the call) is a compile error. Its interface is
  `text.appendTo(out)` and `toString(text)`; it cannot be iterated (kovarex: the pieces can be of
  any type, so it is neither useful nor practical).
- **`Text` among overloads:** each argument packed into a `Text` ranks as one C's `...` takes, below
  every standard and user-defined conversion, so an overload taking the arguments as they are wins
  (spec `language/text_parameter_in_overloads`). A `Text` that takes no pieces ranks below an
  overload that matches the same arguments without one: `make(String)` beside
  `make(String&&, Text)` given one String takes `make(String)`, where C++ would call the pair with a
  `...` taking nothing ambiguous (the coordinator and thread C, 2026-11-02, for PropertyItem's
  `makeProperty`; spec `language/text_with_no_pieces_ranks_below_exact`).
- **`appendTo`, the one conversion a type defines:** `void appendTo(String& out) const`. Every
  other form comes from it: `toString(x)` (a new String), `out << x`, `a + b`, `print`, `Text`.
  There is no second, String-returning method to write (kovarex: one method, so a deep hierarchy
  is written in O(n) into one buffer, never O(n^2) through intermediate strings).
- **`<<` chains appends**, in the direction of Factorio's `Serialiser`/`MapSerialiser` (saving is
  `<<`; `>>` stays the reading direction, as `MapDeserialiser`'s): `out << left << " = " << right;`
  calls each piece's `appendTo` on `out` and returns `out`. **`<<` is the only append** (kovarex,
  2026-11-01): String has no `+=`, so `s += 65` cannot be read as a character or as "65"; the
  converter writes C++'s `std::string +=` as `<<` (`out << char(x)` where C++ appended an integer
  as a character). A `<<` chain into a String mixed with `&`, `|` or `^` without parentheses is a
  compile error, since `&` binds looser than `<<`. **`a + b` stays** for one-liners (kovarex: "the
  alternatives don't allow one liners in simple places"): a new String, when one side is a String
  or StringView and the other has `appendTo` (`String s = "x = " + equation;`), or when both sides are C
  text: string literals, char arrays or char pointers (`"names." + kind.str()`, `p + q`; kovarex
  2026-11-17: "having to always patch the corner case when putting two strings together for the extra
  case if one of them is c_str or not was always busy work"). The library's kppJoinCText makes it, a null
  pointer stopping at its release_assert; C++ adds no two pointers, so nothing it compiles changes meaning,
  and in a requirement or a substitution (`decltype(a + b)`) two pointers still do not form, as in C++.
  Any other pointer plus a pointer is an error (until then typed int64, silently). Specs
  language/c_text_plus_c_text_is_a_string, language/pointer_plus_pointer_is_error.
- **Built in and in the standard library:** every integer, float, `bool`, `char`, `String`,
  `StringView` and container has `appendTo`; formatting options are small objects with it
  (kovarex, 2026-11-01, one for every printf specifier the converter meets): `hex(x)`,
  `hex(x, digits)`, `hexUpper(x)`, `hexUpper(x, digits)`, `octal(x)`, `fixed(x, decimals)`,
  `significant(x, digits)` (C's `%g`), `scientific(x, digits)` (C's `%e`), `withSign(piece)` (C's
  `%+`), `alignRight(x, width)` and `alignLeft(x, width)` (fill optional), `zeroPadded(x, width)`
  (the sign first, as C's `%05d`), `address(p)` (16 uppercase hex digits, as MSVC's `%p`). For the {fmt} fields
  printf has no specifier for (kovarex, 2026-12-05, the names proposed for OpenTTD on 2026-12-02): `binary(x)`,
  `binary(x, digits)` (`{:b}`), `pointer(p)` (0x and lowercase digits, as {fmt} writes a pointer), `codePoints(text,
  n)` (a text's precision, `{:.50s}`), `join(range, separator)` (fmt::join) and `utcTime(seconds, pattern)`
  (fmt::gmtime's time fields, `{:%Y-%m-%d %H:%M:%S}`). `out << 65` appends the text "65"; a character is
  appended only from a `char`. A float or double prints, by default, the shortest text that reads
  back to exactly the same value (`0.1` is "0.1", `0.1 + 0.2` is "0.30000000000000004"); kovarex,
  2026-11-01: "by default, it should always print all the information, so nothing is lost".
  `fixed(x, n)` is for a chosen number of decimals.
- **One form, the member, for every type** (kovarex, 2026-11-01: "x.appendTo should be a language
  feature ... there is just one way to write this, so for example in templates ... it won't need a
  special case when the type is u32 compared to some class"). `x.appendTo(out)` is valid for every
  built-in type (integers, f32, f64, bool, char): the language provides it, written once in the
  stdlib as the built-in's member. An enum's `appendTo` is provided too and writes its enumerator's
  name (`Direction::north` is "north"; a value that is no enumerator writes `Direction(7)`).
  There is no free `appendTo` for users: a struct imported from a C header or a class of another
  library is printed field by field or wrapped.
- **No silent fallback:** printing, `<<`, `+` or `Text` with a type that has no `appendTo` is a
  compile error naming the type; a pointer prints only through an explicit `address(p)` or `pointer(p)`, but a
  char pointer, which is C text to its first zero (kovarex, 2026-11-16).
- **Localisation** (where the order of the parts changes per language) is not this mechanism: a
  later localisation library with its own tools (kovarex). `format("{}", ...)` stays only with a
  compile-time literal format; a non-literal format is a compile error.
- **Converted code is kpp too** (kovarex, 2026-11-01: "converting code to kpp is getting kpp code"):
  the converter rewrites every printf-family call, in the game (`ssprintf`, `printf`) and in
  converted C libraries, into `print`/`println`/`toString`/`<<` with the formatting objects for
  the specifiers; where C++ read a value narrower than its type (`%u` of a 64-bit value) it writes
  the narrowing (`u32(x)`), so the text stays identical (the harnesses and the game's CRCs check
  it). So **no format-string checking exists in the language**: the rule "a printf-like call's
  format matches its arguments" is retired. C's `...` stays only at the C boundary: calling a C
  variadic function, and a converted library whose own interface is variadic (trio's printf
  implementation, zlib's `gzprintf`, stb's `writef`); such a call is an ordinary variadic call,
  never format-checked (spec `language/variadic_with_own_format`).
- **Later:** `appendTo` may take a general writer (a file, a socket) besides `String`, so that a
  large save streams to its destination; nothing above changes.

Owners: thread D the language side (`Text` as a parameter type and its lifetime rule, packing a
call's arguments into it, the missing-`appendTo` error); thread C the library side (`appendTo`
throughout the stdlib, `operator<<` and `operator+`, `print`, `toString`, and the formatting objects,
docs/stdlib/).

As converted (thread C, 2026-11-02):
- A call of `ssprintf` with a literal format is `toString(pieces)`, a `printf` statement
  `print(pieces)`: the format's text between its conversions as literals (raw ones for a raw
  format), each conversion its argument as the piece that writes it (`%u` `uint32_t(x)`, the 32 bits
  printf read; `%lu` `(unsigned long)(x)`, C's long, 32 bits on Windows and 64 on Linux and FreeBSD, and a
  value that prints the same on the platform as it is, so that glibc's PRIu64, `%lu`, and Windows', `%llu`,
  make one text, and a statement for each platform where only one casts, `%lu` of a size_t (2026-11-30;
  `uint32_t(x)` on every platform until then); `%s` `StringView(p)`, or the String a `.c_str()` came from; `%5.2f`
  `alignRight(fixed(x, 2), 5)`; `%08x` `hex(x, 8)`; `%#010x` `"0x", hex(x, 8)`; `%c` `char(x)`; `%p`
  `address(p)`), `::` before a library name a member, local or parameter hides (NoiseProgram's
  `toString()`, Color's `hex()`).
- **The game's ssprintf is trio's text, not the C runtime's.** CommonUtil's ssprintf formats with
  `trio_vsnprintf` (StringUtil.cpp), whose floating conversions round as trio does: `%f` of 1.4140625
  is `1.414063` (a tie away from zero), where the C runtime and `fixed(x, 6)` give `1.414062`; `%.16f`
  of the double LuaPrintNumbers' 11th random value is `0.6643904868979008`, the exact rounding
  `...007`. The game's checksums hold that text (two unit tests' map CRCs). So ssprintf's `%f`,
  `%g` and `%e` are `trioFixed`, `trioSignificant` and `trioScientific`, the game's own pieces
  (programs/factorio/overrides/added/CommonUtil/TrioPieces.kpp, wrapping the converted trio's
  snprintf); widths, `+` and the `0` flag are the stdlib's `alignRight`, `withSign` and
  `zeroPadded`. A `printf` statement prints through the C runtime, whose text `fixed` and
  `significant` are (1.8 million values compared). The stdlib keeps exact rounding (docs/stdlib/text.md);
  whether the game switches to it is a change of the game's behaviour and checksums: kovarex's call,
  later.
- Counts (C:\Factorio 4c178a5b915): 3,306 ssprintf calls written `toString(pieces)` and 146
  `printf` statements `print(pieces)`; 605 `trioFixed`, 259 `trioSignificant` and 1 `trioScientific`
  among them.
- Left as they are (counted in the conversion report): 8 `*` widths and 2 `*` precisions, 32 calls
  whose format is chosen at run time (`global->localiseFormat(...).c_str()`, a translated key, a
  variable), about 460 calls inside macros the converter expands (the unit tests' CHECK macros, whose
  expansion is text the rewrite does not see), and conversions without a piece (the ' ' and `'` flags,
  `%E` `%G` `%a`, precision on integers and strings, wide strings: none in these calls).
- Step 2 (kpp 8613ccd6, whose message names only docs/build.md: the converter's step 2 and the Util
  smoke test's Log stub were swept into it from a work-in-progress commit; it had passed convert and the
  game gate, and master was gated in full after it). The game's own format functions (C-variadic,
  their last named parameter `format`: Logging's log, logVerbose and logAndAbortOrThrow, TagWriter,
  addDebugProperty, makeProperty, AbortException::make, InteractiveTestSelect::printf; 16
  declarations) take `Text text`, their bodies `toString(text)` where they called vssprintf, so the
  text is still written only where the C++ wrote it (TagWriter after its early return for saves not for
  humans, addDebugProperty when debug properties show). Their calls, and the Log macros' and
  SAVING_TAG's, are pieces: 1,090 macro calls, 139 direct calls, and 455 format calls inside macro
  expansions (a text-level rewrite of the expansion, each value with its type written: `int32_t(x)`,
  `StringView(p)`). A format chosen at run time, or literals the rewrite does not read (a C header's
  string macro among them), passes `ssprintf(format, ...)` as one piece, trio's text at run time, or
  the format alone as `StringView(format)` (43); a std::string there is no format (it took the
  string overload in C++ too). A `%s` of a pointer to another type (glGetString's `const GLubyte*`),
  or of an expression whose type the converter does not know, is `StringView((const char*)(x))`, as
  printf read it. D's fd763247 ranks a Text taking no pieces below an exact overload, so
  `makeProperty(x)` keeps `makeProperty(String)`. Left: 20 format calls in macro expansions whose
  arguments the text-level rewrite does not split (they compile as they are: strings, no
  conversions). A function of such a name and shape whose definition, where the conversion has it,
  gives its format to no vssprintf is no format function of the game's: it stays C-variadic as
  written, its calls too (2026-12-02: Unreal Navmesh's rcContext::log, `(const rcLogCategory category,
  const char* format, ...)` formatting through FCStringAnsi::GetVarArgs, had become a Text, its body's
  `format` and `ap` undeclared). Each of the game's seven definitions gives it to vssprintf, so its
  conversion is the same (cppinput format_function_name_formatting_otherwise_stays_c_variadic).
- A `%s` of a `.c_str()` or `.what()` call is C text whatever the class (kpp dd480a7c): 810 of the
  1,084 `StringView((const char*)(x))` became `StringView(x)`, 274 left.
- **No cast where the value already prints the same** (kovarex, 2026-11-16: the leftovers in
  InputAction::str()): a `%u`, `%d` or `%i` whose argument's declared type prints the conversion's text
  as it is (an unsigned type no wider than the conversion's, a signed one no wider for `%d`, an unsigned
  one narrower for `%d`; never char or bool) is the value itself: `%u` of a PlayerIndex (u16) is
  `playerIndex`, not `u32(playerIndex)`; an `int` read by `%u` keeps its `u32(x)`. A `%s` of the game's
  `toCStr(x)` (`toStr(x).c_str()`) is the String `toStr(x)`, and x itself where its declared type is an
  integer or a std::string, whose text is toStr's. Since C text is a piece (kpp 0.2.1513), a `%s` of C text
  is the pointer itself, an unknown type's `(const char*)(x)`, and a run-time format alone is passed as it
  is: no `StringView(...)` around either. Test: convert.cmd's printf formats step
  (tests\convert_formats), its output and its written form. The game's kpp branch got the same
  simplification from a script whose every rewrite the compiler confirmed by type (wube/Factorio#8774, 2026-11-17).
- std::to_string, by the overload C++ calls for its argument: an integer's is `toString(x)` (9 the
  converter's types show), a floating value's `toString(fixed(x, 6))` (8; std::to_string writes C's
  `%f` through the C runtime, not trio), and the rest's `toStringAsStd(x)` (307: a bool, a char or an
  enumeration, which C++ promotes to int, and the many arguments whose type the converter does not
  know: members, calls' results, locals), the game's template
  (programs/factorio/overrides/added/CommonUtil/ToStringAsStd.kpp) that picks among those by the type
  the compiler knows.
- printf is retired (kovarex, 2026-11-02: converted code is kpp). The C libraries' calls are
  pieces too: zstd's 104 `fprintf(stderr, ...)` (its dictBuilder's DISPLAYLEVEL messages, in macro
  expansions) `print(stderr, pieces)`, the stdlib's print(FILE*, Text) as C++23's std::print(FILE*,
  ...) (docs/stdlib/text.md); minizip's 5 printf statements `print(pieces)`. A `*` width is the
  argument before the value, the piece's width (alignRight and alignLeft take a negative width as
  printf does, aligned left): LuaHelper's 8 `printf("%*c...", depth, ' ', ...)` are
  `print(alignRight(char(' '), depth), ...)`. The C libraries' own variadic interfaces keep C's `...`
  (trio's printf family, zlib's gzprintf, stb's writef), and a write into a buffer has no piece. The
  exceptions, left as C writes them: minizip's 5 `_snprintf`, zlib's 3 `snprintf` and gzprintf's
  `vsnprintf`, stb_image's `sprintf`; in the game, PropertyTreeJson's `snprintf(buffer, ..., "u%04x",
  c)`, StringUtil's `sprintf(s, "%.14g", value)` and PerformanceLogger's 2 `snprintf(buffer, N,
  format, ...)` of a run-time format.

As converted, {fmt} (2026-11-30, for OpenTTD; kovarex chose pieces over porting {fmt} that day):
- A `fmt::format` call with a literal format, or `FMT_STRING(literal)`, is `toString(pieces)`, a
  `fmt::print` statement `print(pieces)` (its `FILE*` first where it names one): the format's text
  between its fields as literals (`{{` and `}}` one brace), each field its argument as the piece that
  writes it. A format of literals and the string macros among them is the text they join, as a
  printf's is (OpenTTD's `NBSP "{}B"`, `LRM "] {}"`; until 2026-12-02 a call in code with one stayed,
  cppinput fmt_format_of_string_macros_and_literals). `{}` and `{N}` read the arguments, each argument
  where its fields read it, every argument by one at least (its evaluation would go with it); an
  argument read twice is written twice only where its text is a name, a member, a literal, a cast or a
  condition choosing between them (`suspendable ? "@" : ""`), and a field's `{}` width or precision is
  the argument after the value, as {fmt}'s. Each argument is evaluated once, in the pieces' order (C++
  leaves the order of a call's arguments unspecified). A call in code whose fields read the
  arguments out of order, or one twice, is written whole once the rewrites inside its arguments are
  known, each argument's text where a field reads it, and stays where an argument holds a macro's or a
  variant's use, which are written after it (until 2026-12-02 every such call in code stayed, an error;
  cppinput fmt_fields_read_out_of_order_or_twice). `{:x}` `{:X}` `{:o}` are `hex`, `hexUpper` and
  `octal`, `{:08X}` `hexUpper(x, 8)`, `{:#x}` `"0x", hex(x)`; of a char, and its `{:d}`, they are its
  number as an unsigned char, as {fmt} writes a char (`{:02X}` of '\xC3' `hexUpper(u8(c), 2)`, C3; until
  2026-12-02 such a call stayed, cppinput fmt_integer_field_of_a_char_is_its_unsigned_number); `{:02}`
  is `zeroPadded(x, 2)`, `{:4.1f}` `alignRight(fixed(x, 1), 4)`; `{:e}`, `{:g}` and a float's `{:.3}` are
  `scientific` and `significant`, `{:+}` `withSign`, `{:<4}` and `{:>4}` `alignLeft` and `alignRight`
  with the fill; with no alignment a number goes right and text left, as in {fmt}.
- An enumeration's field is its number, `u8(x)` by its underlying type, as OpenTTD's formatter
  (core/format.hpp) writes it (164 fields). A value whose type the converter does not know (members
  of classes it does not resolve, calls' results, a class template's parameter) is `fmtText(x)` where
  the program has that formatter of every enumeration, which the conversion writes in the formatter's
  place: an enumeration's number; a value of the concept of a formatter that goes (below,
  ConvertibleThroughBase) the fmtText of the member's value that formatter writes, `x.base()`, a number,
  which a presentation such as `{:02x}` takes (until 2026-12-03 the value as it is: std::hex of OpenTTD's
  ClientPoolID was an error; cppinput fmt_field_of_unknown_type_through_base_is_its_number); any other
  value as it is (OpenTTD: 268 fields, none of them an enumeration in the code generated so far). Until
  2026-12-02 such a value was written as it is, and an enumeration among them printed its name where
  {fmt} wrote its number, silently (cppinput
  fmt_field_of_unknown_type_is_an_enumerations_number: `slot Fresh` for {fmt}'s `slot 1`); without
  that formatter {fmt} formats no enumeration, and such a value stays as it is. Written as they are,
  each counted in the conversion report: `{:x}` of a signed value or one of unknown type, `hex(x)`,
  whose negative value prints its bits where {fmt} wrote `-ff` (28); a floating `{}`, the library's
  shortest text, positional to 1e16, where {fmt} chose the shorter form (none in OpenTTD).
- The fields printf has no specifier for are the library's pieces of them (docs/stdlib/text.md; kovarex, 2026-12-05,
  the names proposed for OpenTTD on 2026-12-02; until then each such call stayed, an error):
  `fmt::join(range, separator)` is `std::join(range, separator)`, `fmt::ptr(p)` and the field of a `void*`
  `std::pointer(p)`, `{:b}` `{:0{}b}` `{:#b}` `std::binary(x)`, `std::binary(x, width)`, `"0b", std::binary(x)`, a
  text's precision (`{:.50s}`, `{:.2}` of a text) `std::codePoints(text, 50)`, and the time's fields of
  `fmt::gmtime(t)` (`{:%Y-%m-%d %H:%M:%S}`, `%Y` `%m` `%d` `%H` `%M` `%S` `%F` `%T` `%%`) `std::utcTime(t,
  "%Y-%m-%d %H:%M:%S")`, whose pattern is checked when compiling. `{:b}` of a signed value or one of unknown type is
  `binary(x)`, a negative one's bits where {fmt} wrote `-101`, counted as `{:x}`'s are. Left as they are, counted:
  options on a fmt::join's field, which {fmt} applies to each element (water_regions.cpp's `{:{}}`), another
  time's field, fmt::localtime (kpp has no time zones), and a format chosen at run time. OpenTTD (5bf68af4): 6
  joins, 1 pointer, 5 precisions, 3 times and 2 `{:0{}b}` written; 70 errors to 57 in the build of the IR (kpp
  4c328f25 with this, the fork's kpp/run.sh at a29b97ca). cppinput fmt_join_pointer_time_binary_and_precision,
  spec library/fmt_field_pieces.
- The calls in a macro's expansion (OpenTTD's Debug, GrfMsg, UserError, FatalError and ShowInfo) are
  rewritten in the expansion's text, the arguments' types taken from the macro use's arguments.
- Counts (OpenTTD 5bf68af4, Linux dedicated server, kovarex/OpenTTD's kpp/run.sh): 939 calls in
  macro expansions and 206 direct ones written `toString(pieces)`, 53 `print(pieces)`. Left as they
  are and counted: 22 (a chrono field 5, `{:b}` 2, a text's precision 4, a format chosen at run time
  3, fields that read their arguments out of order 3, a width on a value of unknown type 3, `{:X}` of
  a value that is no integer 2). Errors after the fix passes: 5,732 to 3,652. Not reached then:
  `fmt::join` and `fmt::ptr` (above). cppinput fmt_calls_as_text_pieces.
- `fmt::format_to(out, format, values...)` into an output iterator is `std::formatTo(out, pieces...)`,
  the library's (docs/stdlib/text.md), which writes the text through the iterator a character at a
  time and gives the iterator past it, as std::format_to does; the iterator stays as it is
  (`std::back_insert_iterator<std::string>` is std::BackInsertIterator<std::String>), so a copy of
  it still appends to its string, which writing the calls `out << pieces` on a `String&` would not
  keep (`auto it = builder.back_inserter();` would copy the string). OpenTTD (5bf68af4): 63 calls
  (gamelog's FormatTo overrides, the console's lists, StringBuilder's back_inserter), one left (a
  format of a macro and a literal); errors after the fix passes 1,775 to 1,675. cppinput
  fmt_format_to_output_iterator.
- The program's own format functions (OpenTTD's IConsolePrint, SlErrorCorruptFmt and format_append: a
  function template of a namespace whose parameters after a `fmt::format_string` one are only
  forwarding references to its own template parameters, the last a pack) take `std::Text text` in
  their place and are no templates. Their body's `fmt::format(format, values...)` is `toString(text)`
  and `fmt::format_to(std::back_inserter(out), format, values...);` is `out << text;`; anything else
  that names the format, a value or a template parameter leaves the function as it is, with a todo.
  Their calls with a literal format are the pieces, in a macro's expansion and in code the converter
  does not parse too (OpenTTD's DEFINE_POOL_METHOD functions, read by their tokens); a call given
  fewer values than the function takes is another overload's and stays (IConsolePrint's of a
  string). A call the pieces do not write has its format written `fmt::runtime(format)`, a compile
  error, where the function taking a Text would print the format's braces: no silent wrong text (4
  in OpenTTD: a chrono field, `{:02X}` of a char, a format of a macro and a literal, `{0}` read
  twice; the chrono field's alone since 2026-12-02). 3 functions and 158 calls written (OpenTTD
  5bf68af4; 161 since 2026-12-02); errors after the fix passes 3,652 to 3,507. cppinput
  fmt_format_functions_take_text.
- The program's formatters (OpenTTD's core/format.hpp: `struct fmt::formatter<T, Char> :
  fmt::formatter<typename T::BaseType>` for each type of its concept ConvertibleThroughBase, and
  `fmt::formatter<E, Char>` for every enumeration) are their types' text. One that writes a member's value
  through its base formatter (`return parent::format(t.base(), ctx);`, its parse, if any, its base's)
  gives each class it formats `void appendTo(std::String &out) const { out << this->base(); }` after
  base(): the class a specialization names (`fmt::formatter<Label>`, the value a number or a text), or each
  class whose own members meet the concept its parameter is constrained by (`typename T::BaseType`: a
  member type; `{ a.base() } noexcept -> std::convertible_to<int64_t>`: a const noexcept member function
  whose result is a number, or a type a parameter of the class gives, a number in each instance the
  program names: {fmt} wrote an enumeration's value by its formatter, as its number, where kpp's text
  writes its name). A class with no such function, or an appendTo of its own, gets none. The formatter
  goes once it gave a class its appendTo; the enumerations' one always becomes fmtText (their fields are
  their numbers, above); one of another shape stays, an error ("'fmt' is not declared"). OpenTTD (kovarex/OpenTTD
  7eb88e32's run.sh with md5 and Monocypher): both formatters, and the appendTo of StrongType::Typedef,
  PoolID, BaseBitSet, OverflowSafeInt and DestinationID; errors after the fix passes 554 to 502.
  cppinput fmt_formatter_of_a_type_as_its_append_to. A field of such a class whose options are more than
  its text writes (a presentation type, `0`, a sign, `#`, a precision, a width with no alignment) is the
  member's value, which {fmt}'s base formatter wrote: `{:x}` of a TileIndex is `hex(tile.base())`,
  `{:04}` of a year `zeroPadded(ymd.year.base(), 4)`, the argument in parentheses where a member call
  does not follow it as it is (`((TileIndex)tile).base()`); `{}` and `{:>4}` stay the class's text.
  Until 2026-12-01 such a field was `hex(tile)`, which no std::hex takes. OpenTTD: 24 fields in 19
  lines, code generation's errors 688 to 672 (two left: a pool item's index, typed by its template's
  parameter). cppinput fmt_field_with_options_of_a_class_through_its_member.

### 15. File-local names: `private` at file scope (decided 2026-11-01)

kovarex, 2026-11-01: "lets keep the private for per file private". A top-level declaration marked
`private` (`private const int COPY = 1;`, `private void helper() {...}`, a private type or
variable) is visible only in the file that declares it:
- inside its file it hides a global name of the same spelling, but for the file's calls a private function is
  a candidate beside the global functions of its name (kovarex, 2026-12-05, below); two files' `private` names never
  clash; naming it from another file is a compile error ("helper is private to zlib/inflate.kpp");
- everything not marked stays global and order-independent, as before.

Why (measured 2026-11-01 by the coordinator, a text scan of top-level declarations): Factorio's
own source has 125 file-level `static` declarations and 7 anonymous namespaces in 7,191 files, with
no name repeated across files, so there it marks internal helpers. The 15 C libraries the game
uses have about 16,900 file-local declarations (`static` functions and variables, `#define` in `.c`
files) and about 500 names reused across files (SDL3 316, curl 82, jpeg 28, zstd 26, Lua 24), which
the converter would otherwise rename one by one, again at every upstream update.

The converter maps C's file-level `static` and a `.c` file's own macros (as constants) and C++'s
anonymous namespaces to it. Owners: thread A the language (resolver, specs), thread C the
converter. It replaces the renaming lists (`private-names.txt`) and the macros written out as
values.

As built (thread A, 2026-11-01; specs `kpp/private_*`):
- `private` goes before the whole declaration (`private template<typename T> struct Box {...};`)
  and applies to every name it declares: a function, a variable or constant, a class, an enum, an
  alias, a template. A member defined out of line (`int Packer::add(int)`) is its class's.
  Attributes may stand before it as well as after it, as C++ writes them before `static`
  (`[[noreturn]] private void fail(int code)`), and are the declaration's either way (2026-12-01:
  SDL3's SDL_stretch.c is converted with `__attribute__((noinline))`, an #endif, then the `private`
  of its static; it was "expected declaration"; spec kpp/private_after_attributes). So may they before `extern "C"`
  and the one declaration it gives C's linkage, which C++ refuses: they are that declaration's (2026-12-03: the C
  conversion gives a function C's linkage after the attributes it begins with, `__attribute__((noreturn)) extern "C"
  void stop(int code)`, and kpp dropped them silently; spec kpp/extern_c_after_attributes). Before
  `extern "C" { ... }` they are an error, no declaration's (kpp/attributes_before_an_extern_c_block_is_error).
- Only in the global namespace: `private` inside a namespace is an error ("private is for a file's
  top-level declarations, not a namespace's"; the game's 7 anonymous namespaces are all at file
  scope), and so is a private namespace, import or `extern "C"` declaration.
- A declaration at namespace scope is never `static` (kovarex, 2026-12-05: "Does static on a global function make
  even sense in kpp? We have private for file only stuff.", and "Agreed" to the error; built 2026-12-06). At the
  top level the word is "a top-level declaration is not static: write private for a name of its file (design.md
  15), or nothing for a global one", in a namespace "a namespace's declaration is not static: its names are
  global, write nothing (private is for a file's top-level declarations)", in a test suite "a suite's declaration
  is not static: its names are its own already, seen by its tests (design.md 8.7), write nothing", and with C
  linkage "a declaration of C linkage is not static: C's names are the program's (write nothing, or private outside
  extern "C" for a name of its file)", each at the word, also after a template header, attributes or a `when`'s
  condition, and once for a declaration in a declaration-scope `if constexpr` or `extern "C"` block. Until then kpp
  took the word there as nothing, silently: the name was the program's (a suite's, the suite's), where C++ keeps it
  to its translation unit (OpenTTD's converted static operators were candidates for every file's operators,
  2026-12-02). A class's static members and a function's static locals are C++'s. The converter writes private or
  drops the word (below). The game's 792 (kpp branch: 465 in namespaces, 285 at the top level, 42 in suites, every
  `when` and `if constexpr` branch read) went in wube/kpp-factorio, the word dropped. Specs
  kpp/top_level_static_is_error, kpp/static_in_a_namespace_is_error, kpp/static_in_a_suite_is_error,
  kpp/static_with_c_linkage_is_error.
- A file's private names are a scope of their own. A lookup made for the file (from its functions,
  its global classes' members, its namespaces' functions, and `::name`) finds them before the
  global scope, so they hide a global or standard-library name of the same spelling there. A global
  template whose body calls its file's private helper calls that helper wherever it is
  instantiated. A member defined out of line in another file than its class's (`int Manager::run()`
  in Unreal's .cpp, Manager in its header) is that file's function: its body and a static member's
  out-of-line initializer see the private names of the file they are written in, not the class's
  file's (2026-11-22; they found none, or the global of the same spelling).
- Two private declarations of one name in one file are the usual clash ("top-level names are
  global"); two files' never meet. Naming another file's private name is "'helper' is private to
  PATH".
- A private operator function (`private bool operator==(const Item&, i32)`) is a candidate for its
  file's operators only, wherever in the file they are written (a top-level function, a namespace's, a
  member defined there out of its class's file, a global's initializer, a constant expression): beside the
  global ones, as C++ overloads a source file's static operator with those its headers declare (2026-12-01; one of
  a global one's parameters, which C++ never declares in the same translation unit, hid it in its file, and is an
  error since 2026-12-06, below). Another
  file's is no candidate, as a C++ static operator is none outside its translation unit, unless the operand
  is a class or enum private to that file too, as a function's argument-dependent lookup has it: a library
  template's instance sorts a private class by its file's private operator<. (Until then a class of a file
  with private names took that file's private operators to every file's code, silently, and a file's own
  were found from its top-level functions only: kpp/private_operators_of_two_files,
  kpp/private_operator_from_another_file_is_error.)
  An instance made in a file does not see that file's private operator for a global class, where C++ finds a
  source file's static operator from a point of instantiation in its translation unit ([temp.dep.candidate]): the
  instance is one for the program, made from its template's file, and its call is an error ("no operator< between
  const Shown and const Shown", kpp/private_operator_of_a_global_class_in_an_instance_made_in_its_file_is_error).
  kovarex, 2026-12-05: the difference is kept (an instance of its own for a file whose private operator it would
  call is about two days of instantiation and codegen work, for two calls of OpenTTD). The comparison is passed
  instead, a lambda written in the file, which sees its operators
  (kpp/private_operator_of_a_global_class_through_a_lambda_in_an_instance). OpenTTD's newgrf_badge_gui.cpp sorts
  with its static operator<=> this way and script_priorityqueue.cpp's std::find compares with its static
  operator==: 4 errors since the converter writes a .cpp's static operators private (2026-12-02; until then they
  stayed static, and so global, and window.cpp's `WindowNumber == WindowNumber` was ambiguous with
  script_priorityqueue.cpp's, 8 errors), each call changed in the fork to pass a lambda.
  A private operator whose operands such an instance takes without it is an error at its declaration (2026-12-06):
  by a global or member operator (one of its parameters, which it would hide in its file, one of others that takes
  them, an operator<=> a relation is rewritten to), a struct's implicit == (31), a typed union's comparison (8.5), an
  enumeration's, an explicit type's (33) or a conversion's built-in operator. The instance (std::find, std::sort,
  check(a == b)) calls that one, the file's own code this one: until then silently (a struct Point's private
  operator== comparing x alone: `points[0] == Point(1, 9)` true and `std::find` finding nothing, by the implicit ==;
  a private operator< hiding the global one: `std::sort` ordering by the global one). It is asked as the instance
  asks, from the global scope with the file's private names out of sight; an operand of a type private to the file
  brings them back (operandScopeOf), and what is found is then the file's own. A private operator template is an
  error unless an operand is of a type private to its file: what an instance takes without it is known for its
  instances alone (Box<T>'s implicit == for a Box<i32>). The game has no private operator, OpenTTD's two pass
  (kpp/private_operator_beside_a_structs_implicit_equality_is_error, kpp/private_operator_hiding_a_global_one_is_error
  and the other kpp/private_operator_*_is_error snippets).
- A private function is a candidate of its file's calls (`helper(x)`, `::helper(x)`) beside the global functions of
  its name, less a global one of its parameters, which it hides (kovarex, 2026-12-05: "it should be based on the whole
  function overloading, not just name"; built 2026-12-01): C++ overloads a source file's static function with the
  functions its headers declare. The private function is called where it takes the call best, a
  global one where the private one does not take it, and a call the private one takes and a global one takes better
  is an error ("the call of kind with (const Derived&) takes this file's private int32(const Base&) ..., and the
  global int32(const Derived&) ... better: rename the private function, or convert the arguments to its
  parameters"): C++ calls that global function only where the source file includes its declaration, which kpp,
  seeing every file's global names, cannot tell, so neither is called silently. A private and a global function
  that take a call equally well are ambiguous, as any two. Elsewhere the private function still hides the global
  ones (`&helper`, its name as a value). Until then it hid them in calls too: OpenTTD's (5bf68af4) widget.cpp
  `static RectPadding ScaleGUITrad(const RectPadding &r)` and its Dimension overload beside zoom_func.h's
  ScaleGUITrad(int), settings.cpp's, townname.cpp's and station_cmd.cpp's statics beside their files' own global
  overloads, and newgrf_house.cpp's and newgrf_town.cpp's static GetNearbyTileInformation(parameter, tile,
  grf_version8) beside newgrf_commons.cpp's GetNearbyTileInformation(tile, grf_version8): 31 errors ("no overload of
  ScaleGUITrad takes (int32)"). Specs kpp/private_function_beside_the_global_functions_of_its_name,
  kpp/private_function_taking_a_call_a_global_function_takes_better_is_error.
- In the IR a private entity's symbols and types carry its file (`inflate.kpp@<its file's
  tag>::helper`), so two files' private functions, globals, classes, vtables and template
  instances of one name stay apart. The tag is the one that names the file's lambdas, a hash of
  its path under its root, unique in the program (B, 2026-11-04; it was the hash of the absolute
  path, so the names, the PDB and the modules' hashes differed from checkout to checkout).
- The compile server rebuilds in full when a function made private or global is added or removed
  (the private scope comes from a whole index); body edits in a file with private names stay
  incremental.

As converted (thread C, 2026-11-02; the C libraries' harnesses byte-identical):
- A `.c` file's top-level `static` functions and variables are `private` (the `static` goes, also
  one a keyword macro writes: zstd's `FORCE_INLINE_TEMPLATE` is `private inline`); so are the types
  it defines that no header of its library spells (trio's math.c `ieee_double_shape_type`), its
  anonymous enums, and its functions whose declarations name such a type. 1,317 declarations in
  the 8 converted C libraries; the renames of statics with their file's name are gone (cover.c's
  `g_displayLevel` was `cover_g_displayLevel`).
- A C header given alone (a header-only library's implementation, stb_truetype.h): its statics.
  Its types stay global, since they may be its C interface's.
- A header's own names stay global: `private` would keep them from the files that include it.
  private-names.txt stays for those (zlib's inflate.h enumerator `OS`, beside an imported `OS`;
  stb_truetype.h's fallback packer types `stbrp_*`), renamed with their file's name as before.
- A `.c` file's static that the headers it includes name only as a struct's member or a parameter is
  its file's, `private`, as any other (2026-11-30): curl.h's curl_version_info_data has a member
  `protocols`, and version.c's and url.c's static tables of that name were the program's, one name
  twice (cppinput c_statics_named_as_a_headers_member). One a header names otherwise stays the
  program's (vorbisenc.c's _map_nominal, which its residue_44.h's tables point to).
- C's scopes that kpp has not (2026-11-30). The enumerators of an enumeration defined in a struct or
  a union are the file scope's in C, the class's in kpp: a use outside the class is written qualified
  by it, `connectdata::TRNSPRT_TCP` (curl's urldata.h), by its typedef's name for an unnamed struct;
  one in a class inside another stays as it is, an error where it is used. A struct, union or enum
  tag that a variable or a function of the library names too (C keeps tags apart, kpp has one name
  for both) is written with its keyword after it, `struct Curl_ssl_struct` beside the variable
  `Curl_ssl` (curl's vtls.h), wherever the keyword names it (cppinput
  c_enumerator_of_an_enumeration_in_a_struct, c_tag_and_variable_of_one_name).
- A `.c` file's own object-like macro that is a number the same at every use is a
  `private const auto` of its file, its uses its name: defined once (not #undef'd), at file
  scope, its body (the header macros it names written out, as the preprocessor rescans) a literal,
  a negative one or parenthesized as a whole, holding a number, no string and no name but its
  file's other such constants and type words (`sizeof(int)`). 107 in the C libraries (zstd 47,
  minizip 27, zlib 16, trio 14, glad 3). The rest stay written out at their uses: `#define SIZE
  1024*1024` (`x / SIZE` would change), strings (sizeof), bodies naming a variable (the use's local
  in C), macros defined twice, and every header's macro (each library's interface: its home is the
  library's scope, section 16, where a scoped library's interface headers make them constants).
- C++ (the game): a source file's `static` functions and variables at the global namespace's scope
  and its anonymous namespaces at that scope, unwrapped, their declarations each `private` (Atlas.cpp's
  helpers, AppManager.cpp's ConfirmationBoxConnectToServer): 93 declarations, the 7 anonymous
  namespaces. Not in a named namespace (private is no kpp there) nor in a header (other files
  include it; a header's `static` goes, as before). A function the file defines at that scope
  beside a private one of the same name, which C++ overloads with it in one scope, is private
  too where no other file spells the name, so the file's calls see both (Unreal's UnrealNames.cpp:
  the templates GenerateLowerCaseHash and BatchLoadNameWithHash beside their static overloads,
  2026-11-29). A static operator function too (2026-12-02; it has no name of its own, and its `static` stayed,
  so it was global, a candidate for every file's operators: OpenTTD's script_priorityqueue.cpp's
  `operator==(const ScriptPriorityQueue::PriorityItem&, const HSQOBJECT&)` made window.cpp's `WindowNumber ==
  WindowNumber` ambiguous through WindowNumber's conversion template; Unreal Core's UnrealNames.cpp has one,
  `operator==(FNameEntryHeader, FNameEntryHeader)`, which its own code calls).
- A source file's own name, a `static` or an anonymous namespace's, that a header only it includes names stays
  global, its `static` gone, where no other file spells it (2026-12-01): C++ compiles the header's text in the
  file, and in kpp the header is a file of its own, from which a private name is hidden. OpenTTD's table/settings.h,
  the settings table that settings_table.cpp alone includes, declares and names its callbacks (`static void
  TownFoundingChanged(int32_t new_value);`), and table/newgrf_debug_data.h calls newgrf_debug_gui.cpp's
  GetInspectWindowNumber: 72 errors "'SettingHelpWallclock' is private to settings_table.kpp", 44 names kept global
  (OpenTTD 5bf68af4). Not for the file's own header (Foo.h beside Foo.cpp: one file in kpp, which sees its private
  names), nor for a name another file spells, which stays private, its use in the header an error: global, it would
  meet that file's name, or overload it, where C++ keeps the two apart.
- Such a function that another file names (a header declares it) stays global; its file's calls see it beside
  the private one (2026-12-01, above: until then they found the private overload alone, an error, as OpenTTD's
  settings.cpp `GetSettingFromName(name)` beside its static GetSettingFromName(name, settings)).
- Not yet: declarations the converter's parse does not read (zstd_compress.c's
  ZSTD_encodeSequences family, after a parse error at `FSE_CTable const*`), which are not made
  private: the last pass drops their `static` (below), and their names stay global.
- A source file's own declaration of a function that the program defines nowhere with its parameters, and that the
  file never names again, goes (2026-12-02): C++ sees it in that translation unit only, where nothing calls it (a call
  would not link), and in kpp every file would see it beside the program's function of its name. OpenTTD's
  dedicated_v.cpp declares `extern bool SafeLoad(..., struct LoadFilter *lf = nullptr);`, which openttd.cpp defines
  with a std::shared_ptr<LoadFilter>: openttd.cpp's two calls were ambiguous between the two. One the file names
  stays, as before.
- The conversion's last pass over each output file's text (2026-12-06, ProgramPasses.inl's
  withTopLevelStaticsDropped, before an override's hand-written part is appended) drops every `static` at namespace
  scope the conversion left, which kpp now refuses (above): the text is parsed as kpp, both sides of every `when` and
  declaration-scope `if constexpr` read, and the parser's words of the error go. One a macro's use writes (OpenTTD's
  AIRPORT_GENERIC, squirrel's SINGLE_ARG_FUNC), one in a declaration the C++ parse did not read (its
  table/*_land.h rows by TILE_SEQ_LINE, 160), one in a named namespace, a header's, a template's whose header has a
  default argument (dropStatic stopped at its `=`; the declaration was written private beside it), a C header's.
  The name stays global, as kpp took it while the word was ignored there, so the conversion's code is what it was;
  the report counts them ("statics at namespace scope the conversion left, dropped"): 191 in OpenTTD's Linux
  server's conversion (kovarex/OpenTTD c51da066), which checks and builds its IR with no error as before.
  cppinput case statics_the_conversion_leaves_lose_the_word.

### 16. Library scopes: qualified by default, a library may be unscoped (decided 2026-11-01)

kovarex, 2026-11-01: "adding library means that I have to change unrelated code to remove
ambiguity is not nice"; "when I read zlib::close, I instantly know what is going on, compared to
close"; "libraries can decide. The good standard for libraries like zlib, etc, would be to be
scoped ... std (or core) of kpp would be marked unscoped, but someone can make a library which is
unscoped if they wanted."

- **A library's names are qualified by its name by default:** a program or another library writes
  `zlib::compress`, `json::Value`. Inside the library its own names are bare. The qualifier is the
  library's name (`project.library(NAME)`, the registry name), so it is unique.
- **A library may declare itself unscoped** in its build.kpp (`lib.unscoped = true`): its names are
  bare everywhere, as today. The standard library is unscoped, so `String`, `Vector` and `print`
  stay plain. An unscoped library's names share the one global scope: a clash with the program,
  another unscoped library or a C import is the compile error of "One global scope" below, at
  build time, never a silent pick.
- **Adding a scoped library never changes the meaning of existing code**, and never makes it
  ambiguous: its names are reachable only through its qualifier.
- **No per-file imports or aliases** (`using namespace zlib` does not exist for libraries): a
  snippet means the same in every file of the program, as before.
- **Unchanged:** the program's own names, imported C headers (C has no scopes) and C++ namespaces
  written in code stay as they are; `private` (section 15) still makes a name file-local; inside one
  library, two declarations of one name are the global-clash error.
- **For the registry:** scoped is the norm for published libraries; unscoped is shown on the
  library's page and is meant for a project's own libraries and foundations like the stdlib.
- **For converted code:** each converted library (zlib, ogg, ...) is scoped by its name, and the
  converter qualifies the game's calls into it (`zlib::inflate`), while its C ABI symbols keep their
  C names for C callers. Whether Factorio's own CommonUtil, Agui and Util are scoped is decided when
  they become libraries.

Owners: thread A lookup and the errors; thread E `unscoped` and the qualifier in build.kpp's
description (done: kpp passes each used library's roots as kpp's `--library-root NAME DIR` or
`--unscoped-library-root NAME DIR`, build.md "Library scopes"); thread C the stdlib marked unscoped and the converter's qualification; thread I the
registry's docs. This supersedes the "distinct names" answer below for libraries; the package tree
for browsing stays as proposed.

As built (thread A, 2026-11-02; specs `kpp/library_*`, `kpp/two_libraries_*`, `kpp/unscoped_*`,
`kpp/using_namespace_of_a_library_is_error`):
- kpp takes `--library-root NAME DIR` and `--unscoped-library-root NAME DIR`, both repeatable (one
  library may have several roots, its tests' among them); DIR may be a file, `--exclude` applies,
  the positional roots are the program. NAME must be an identifier and no keyword; one NAME given
  both scoped and unscoped is an error. Files are ordered the standard library first, then the
  libraries in the order given, then the program. A build of a library's roots alone needs no
  positional root.
- A scoped library's files are as if their top level were inside `namespace NAME { }`: their
  top-level declarations have that namespace for parent, so lookup inside the library finds its
  names bare, the program finds them as `NAME::name`, argument-dependent lookup finds a library
  class's functions (a key's `hashOf`), and the IR's symbols and types carry `NAME::`, so two
  libraries' functions, globals, classes, vtables and template instances of one name stay apart.
  An `extern "C"` function keeps its C name. `::name` in a library is the global scope's name,
  not the library's.
- `private` in a library's file (section 15) works as in the program's: its private names hide the
  library's own of the same spelling in that file.
- A bare use of a scoped library's name outside it is "'compress' is not declared; did you mean
  zlib::compress?". A declaration of the program that has a scoped library's name at the top
  level, or a namespace of the program that opens it (`namespace zlib { }`, `namespace zlib::x`),
  is "'zlib' is the name of the library zlib, which qualifies its names"; `using namespace zlib;`
  and `namespace z = zlib;`, anywhere, are "'zlib' is a library: its names are written
  zlib::name". Two declarations of one name in one scoped library are the usual clash.
- An unscoped library's names are the global scope's, as the program's are; its name is for the
  diagnostics alone (`zlib::x` does not reach an unscoped library). A clash with the program's says
  "declared here and in the library util (PATH)"; the program's declaration is the one reported.
- The compile server rebuilds in full when a scoped library gains or loses a top-level function
  (its namespace comes from a whole index); body edits stay incremental.

As converted (thread C, 2026-11-03; zstd first, then zlib, minizip, stb_image, fontstash and trio;
glad stays unscoped, its build.kpp says why; CommonUtil, Agui and Util not this round):
- A converted C library is scoped when its `c-libraries/NAME/interface.txt` names its interface
  headers (zstd's zstd.h, zstd_errors.h and zdict.h). They are converted with the library, not kept as C
  imports: their declarations are kpp in the library's scope. The library is a kpp library of the
  game's build.kpp (`e.use("zstd", local("libraries/zstd"))`, its build.kpp `root(".")`, copied
  beside it by convert.cmd), kpp's `--library-root zstd` in convert.cmd's builds. Its C functions
  keep `extern "C"` and their C names, so the C symbols are unchanged.
- **An interface header's macros are the scope's names:** a number is a constant (`const auto
  ZSTD_CONTENTSIZE_UNKNOWN = (0ULL - 1);`) by section 15's rule for a `.c` file's own constant,
  public, and also when it is a choice (`((int)(sizeof(size_t) == 4 ? ... : ...))`), another
  constant's name (`ZSTD_CHAINLOG_MIN ZSTD_HASHLOG_MIN`) or an enumerator's (`ZSTD_STRATEGY_MIN
  ZSTD_fast`, of the enumeration's type). The library's files write it by name where C's code
  names it, and as its value inside another macro's expansion, as the preprocessor rescans
  (ZSTD_VERSION_STRING stringizes the version's numbers). A function-like macro computing a value
  from its arguments is a function, each parameter its own template type, so the arithmetic is
  the macro's on the argument's type: `template<typename T1> constexpr auto
  ZSTD_COMPRESSBOUND(T1 srcSize) { return ...; }`. Uses inside the library stay expanded.
- **What is not expressed is reported, never left out silently:** each such macro is a TODO of
  the conversion report, "macro of the library's interface not expressed in kpp, its users have no
  NAME". zstd: 54 constants and 1 function, and 6 not expressed: 4 of the version's text,
  ZSTD_LIB_VERSION (`1.4.0` as tokens), ZSTD_QUOTE and ZSTD_EXPAND_AND_QUOTE (stringizing) and
  ZSTD_VERSION_STRING (made of them; ZSTD_versionString() gives it), and zdict.h's deprecation
  attribute, ZDICT_DEPRECATED and the ZDICT_GCC_VERSION it tests. Guards and linkage words
  (ZSTDLIB_API) are no value.
- **The checks:** zstd's harness (programs/factorio/harness/zstd.c) prints each constant's value,
  size and signedness, and ZSTD_COMPRESSBOUND on a size_t, an int, an unsigned char and a
  negative long long with its result's size; the C build and the converted one print the same
  bytes (2,719 lines). The harness converts a scoped library as convert.cmd does: the library on
  its own, then the driver as the program.
- **The game:** kpp `--convert-library NAME DIR` gives the conversion the converted library; its
  names are the top-level declarations that are not private of its interface files, those the
  converter marks so: what C's users see by including the headers, not an internal header's
  (zstd's mem.h declares `BYTE`, which the game takes from Windows' headers). The game's uses are
  written qualified (`zstd::ZSTD_compress`, `zstd::ZSTD_inBuffer`), except a name the program
  declares itself, and its includes of the library's headers (`zstd/zstd.h`) import nothing. The
  harness driver: 247 uses qualified.
- **zlib and minizip (2026-11-04):** zlib's interface is zlib.h and zconf.h; minizip's is unzip.h,
  zip.h and ioapi.h. minizip uses zlib (c-libraries/minizip/uses.txt: its conversion and its
  build.kpp's `use("zlib", ...)`), so zlib's names are `zlib::` in it too.
  - Counts: zlib has 38 constants and 5 functions; minizip has 29 constants and 8 functions.
  - Not expressed (TODOs of the report): zlib's `zlib_version` (`zlibVersion()`, which its users
    call instead), and minizip's fopen64, ftello64 and fseeko64 (macros naming the C runtime's
    functions). A macro beside a function of its name (gzgetc) is the function. zlib's identity
    macro OF, guards and linkage words are no value. C's standard names (SEEK_SET) stay the C
    headers'.
  - What made them convert: a local's name shadowing a library name stays unqualified (a local
    `compress`), and the program's own redeclarations of the library's names (ZipPackage's forward
    declarations) are removed and their uses qualified. Casts the converter inserts write the
    type qualified, and `__int64` in an alias is `long long`.
  - The harnesses print every constant's value and size (zlib 4,115 lines, minizip 1,015), and the
    C and converted builds print the same bytes. In the game, 75 uses of `zlib::` and 62 of
    `minizip::` (4 files each).
- **fontstash (2026-11-04):** fontstash.h and the stb_truetype.h it includes are the whole library
  (header-only), so its interface headers are its sources too. Its c-headers.txt is gone: a header
  that file lists stays a C import, and its declarations are left out of the conversion.
  - Counts: 21 constants, 11 functions and an alias in the scope. Not expressed: 19 (stb_truetype's
    configuration macros, which name the C runtime's functions, STBTT_sqrt and STBTT_malloc, and
    FONS_NOTUSED). The game uses none of them.
  - A header-only library defines macros inside its functions (stb_truetype's STBTT__CSERR): only a
    #define at the file's scope is an interface name (a header's `extern "C" {` block is the file's
    scope). The others stay the local macros they were.
  - The harness prints its 9 constants' and 13 enumerators' values and sizes (an enumerator's size
    since sizeof takes one, 7bdb93be), 3,289 lines, the same in both builds. In the game, 52 uses of
    `fontstash::`.
- **stb_image and trio (2026-11-04):** stb_image's interface is stb_image.hpp and
  stb_image_write.h; trio's is trio.h and triodef.h. With them every C library the game converts is
  scoped but ogg and glad.
  - Counts: stb_image has 6 constants and 17 functions, trio 11 functions and 2 aliases. Not
    expressed: stb_image 20 (its configuration macros naming the C runtime's functions, STBI_MALLOC,
    STBI_ASSERT, stbi_lrot), trio 12 (TRIO_CONST, TRIO_PROTO_PRINTF and the like, words of its
    declarations). The game uses none of them.
  - Only an interface header's include is removed: another header of the library's directory
    (stb_dxt.h, stb_image_resize.h) stays the C import it was.
  - A scoped header's include still gives its includer the C headers the library imports (its
    c-imports.kpp's): Lua's override_printf.h took limits.h's UCHAR_MAX (for MAXUPVAL) and
    stdio.h's BUFSIZ (LUAL_BUFFERSIZE) through trio.h.
  - A global written `::name` is `stb_image::name` (stbi_write_png_compression_level), and a name
    of the library inside a macro's expansion text is qualified too (Lua's override_printf.h
    defines fprintf as trio_fprintf, so lauxlib's `fprintf(stderr, ...)` is `trio::trio_fprintf`).
  - The harnesses: 4,236 and 2,278 lines, the same in the C and the converted builds. In the game,
    13 uses of `stb_image::` (2 files) and 20 of `trio::` (7 files, Lua's and CommonUtil's,
    TrioPieces.kpp's floating text among them).

**The language side as built (thread D, 2026-11-01; specs `language/text_*`):**

- **What a Text is:** stdlib/core/Text.kpp, which the compiler builds directly as it does
  InitializerList: a pointer to the pieces and their count, each piece the address of its
  argument and the function that appends it. The called function is compiled once; each piece
  type has one small appending function (`appendMemberPiece<T>`, `appendFreePiece<T>`,
  `appendCTextPiece`).
- **Which arguments:** a parameter of type `Text` is the last one. It takes every argument from
  its position on, zero or more, in order, evaluated left to right. A single argument that is
  already a Text passes through. Calls, member calls, calls through a lambda or a function
  pointer, constructors (`Problem("bad ", point)`, `throw`, a variable's `(...)`, `new`, a
  member's initializer), a brace list constructing a class (a variable's `{...}` and `= {...}`,
  `T{...}`, `new T{...}`, a member's or base's `{...}`, `return {...}`; 2026-11-16, until then
  codegen refused it) and an operator's right operand (`out << a`) pack. Packing ranks
  as C's `...` does, below every standard and user-defined conversion, so an overload taking the
  arguments as they are wins.
- **Lifetime:** the arguments live to the end of the caller's full expression, as a reference
  parameter's temporaries do.
- **The type's conversion (an error naming the type otherwise):**
  - a class: its own or a base's `void appendTo(String& out) const` (a class converting to
    something printable has no appendTo of its own);
  - a built-in type: its `appendTo`, which `x.appendTo(out)` calls as for a class, in a template
    too (`t.appendTo(out)` with T = u32). The standard library writes it as a free
    `void appendTo(T value, String& out)` per built-in type in stdlib/core/Text.kpp (decided
    2026-11-01, the coordinator for kovarex: option (b)). The checker rewrites the member call on a
    built-in into a call of the library's function taking exactly T, so no promotion makes a u8
    print through the i32's. An enumeration gets its enumerator's name the same way, or
    `Direction(7)` for a value that is no enumerator (Text.kpp's template, through the compiler's
    intrinsics kppEnumeratorName and kppEnumTypeName); one with its own appendTo method uses it.
    Specs: language/append_to_on_built_in_types, language/append_to_on_enumerations;
  - a free `appendTo` the program writes is an error, as it would never be called;
  - a string literal or an array of chars: C text, to its first zero;
  - a char pointer (`const char*`, `char*`): C text, to its first zero, as C++'s `out << p` (kovarex,
    2026-11-16: "the most basic thing to expect"; until then an error asking for `StringView(p)`). A
    null one stops at a release_assert (Text.kpp's appendCPointerPiece), in every build. Specs
    language/text_char_pointer_piece, language/text_null_char_pointer_piece_stops;
  - a wchar_t pointer (`const wchar_t*`, Unreal's TCHAR text): wide C text, to its first zero, written as UTF-8
    (UTF-16 on Windows, UTF-32 elsewhere), as a char pointer's (2026-11-22, thread UE; appendWideCPointerPiece). Spec
    library/text_piece_of_a_wide_char_pointer;
  - any other pointer is no piece (the error points to `address(p)`). Its error is the call's only
    one: codegen adds none for the arguments it left unpacked (spec
    language/text_constructor_pointer_piece_is_error).
- **Compile errors (the lifetime rule):**
  - a Text anywhere but a parameter or a local initialized from a Text;
  - a data member, a global or static, a function's result, a pointer to one, `new`;
  - a class template argument (`Vector<Text>`);
  - a lambda capturing a Text (or such a lambda) given to another type (a `Function`, a class
    parameter, an assignment). As its own type it may be called, kept in a local and passed to
    a function template;
  - a Text not last, defaulted, or a parameter of an `extern "C"` function.
  - Errors inside the library's code are reported at the program's line that asked for it.
- **Text in `+` and `<<`:** a string literal plus or minus an integer is C++'s pointer
  arithmetic, never text, so it is an error (`&"abc"[n]` writes the pointer). A literal plus C text
  is text (above); a literal plus another pointer is an error, and so is a literal minus a pointer. A `<<` chain into a String mixed with `&`, `|` or `^`
  without parentheses (`out << flags & mask`, which is `(out << flags) & mask`) is an error.
  Specs: language/string_literal_plus_integer_is_error,
  language/shift_chain_with_bitwise_operator_is_error.
- **`format` with a literal format:** through C++20 `consteval`, which kpp now enforces. A call
  of a consteval function outside another consteval function, including an implicit consteval
  converting constructor, is evaluated where it is written. One that is no constant (a run-time
  argument, a throw) is an error naming the function. The library's
  `consteval implicit FormatString(const char*)` makes `format(runtimeText, x)` an error, and
  its constructor can reject a malformed pattern.
- **Pieces against the format (2026-11-02):** a parameter whose class has
  `consteval void checkPieces(ContainerSize pieces) const`, right before a Text parameter, is
  checked at every call: checkPieces runs at compile time on the argument's constant value with
  the call's piece count (a pack expansion counts its elements, per instantiation), and a throw is
  an error at the call naming the class, the count and the message. So `format("{} {}", a)` never
  compiles once FormatString counts its `{}` and declares checkPieces. An argument that is no
  constant there (a FormatString parameter passed on to format) is not checked again: the call
  that built it was. Chosen over C++'s `format_string<Args...>` (a FormatString<N> parameter of a
  template format), which would make every format call a template instance (the coordinator's
  ruling). A consteval conversion to a deduced function template's parameter
  (`CountedFormat<sizeof...(A)>`) is evaluated for the call's deduced arguments.
  Specs: language/text_check_pieces, language/text_check_pieces_mismatch_is_error,
  language/consteval_conversion_to_deduced_parameter(_mismatch_is_error).

#### The standard library in `std` (kovarex, 2026-11-09; being built)

"Map was renamed to Gamemap, and Vector to Vector2 because of the clashes with std ... Lets do std::String etc for now." The
standard library becomes the scoped library `std`: `std::String`, `std::Vector`, `std::println`, `std::move`. kovarex's answers:

1. Every name of it writes `std::`, functions too: no prelude.
2. `using namespace std;` is an error, as for every library.
3. A top-level `using std::String;` or `using IntMap = std::Map<int, int>;` is allowed, and reaches the whole program; a clash is the usual error.
4. Error messages show `std::Map` everywhere.
5. The game's renames (`Vector2D`, `GameMap`, `GameOptional`, `GamePair`, `GameRuntimeError`) go back, as a step of their own.

What is not in `std`: C's names, `stdlib/clib/` (`malloc`, `sqrt`, `INT_MAX`, the C tags the platform layer shares with a program's
C import), the allocation functions (`operator new`, global as C++'s), the compiler's built-in types. `extern "C"` keeps its C name.
The compiler's built-in traits belong to `std` as the library's templates do: `std::isSame<A, B>`, `std::Conditional<c, A, B>`; and
what the language means by a library name is that name, not whatever the program calls so (`T^` is `::std::UniquePtr<T>`).

Built (2026-11-10): every tree writes `std::`, and a bare `String` is "'String' is not declared; did you mean std::String?".
A class in a message is `std::Map`. The bridge the move went through (a name the global scope lacks is std's), its recorder
(`KPP_STD_USES`) and `--no-std-scope` are gone (step 6, 2026-11-10). A branch written before the move is brought over by
compiling it and running `tools/std/rewrite.py ERRORS` on the errors, which writes std:: before each name a "did you mean
std::X?" names; again until none is left.

Argument-dependent lookup follows C++ here: a base class's namespace is associated, and with `std` scoped the global namespace is
one (a library template's `hashOf(key)` finds a program's global `hashOf(Key)`).

The converter's step (C, 2026-11-09): the converted game writes `std::` for what the library declares, the built-in traits too
(`std::isSame<T, U>`); what clib/ alone declares stays `::malloc`; `std::remove` is the algorithm (all 22 of the game's calls). C's
`NAN`, `INFINITY` and `HUGE_VAL` are in clib/, global as C has them, and C's `isnan`, `isinf`, `isfinite` and `signbit`, macros C writes
bare, are written `std::isnan`. In a C source (`--c-sources`) C's math functions stay C's, bare, with each float argument
converted to double as C converts it (2026-11-29): `std::sqrt` is C++'s overloads, a float for a float.
The game's classes keep their names: Vector, Map, Optional, Pair, RuntimeError, Clock and TimePoint.
The renames had cost more than the name: a definition starting with a renamed class lost the mark that moves its body into its class, so
those bodies now move, as all others did (`src/Graphics/TextDrawSection.kpp`'s drawSection, 182 lines).

### 17. A self-contained release (decided 2026-11-02)

kovarex, 2026-11-02, after the first installer asked for Visual Studio's clang: "I definetly want
self contained package". A kpp release compiles and links a program on a Windows machine with
nothing else installed: no Visual Studio, no Build Tools, no Windows SDK.
- The release carries its own back end: LLVM's clang and lld (Apache-2.0 WITH LLVM-exception, the
  same licence as kpp), and the C headers, import libraries and C runtime a program links against.
  The candidate for the last is MinGW-w64's UCRT variant (headers and import libraries generated
  from its .def files, linking the ucrtbase.dll every Windows 10 and 11 has), as Zig does; the
  Windows SDK's own files are not redistributable.
- An installed Visual Studio or Windows SDK stays usable, chosen explicitly; never a silent
  fallback from one to the other.
- The check: on a clean Windows (Windows Sandbox), the installer, `kpp new hello`, `kpp hello --run`
  work with nothing else installed; the game's build is the second check (D3D, COM and the
  SDK-only headers it imports), and any header the bundled set lacks is listed, not guessed.
- Staged: first clang and lld bundled (the Windows SDK still needed), then the headers, import
  libraries and runtime. Thread B owns it, with C for the stdlib's C runtime use and E for the
  installer and package.
- Any host builds any target (kovarex, 2026-11-02): the bundled lld links every format, and each
  target's headers and libraries are laid out side by side (Windows from MinGW-w64, Linux, FreeBSD's
  base, macOS later), so `--target` works from Windows and Linux alike (and from a Mac: macOS as a host,
  2026-11-13, "Targets and hosts"); tests still run on the target.
- Less Microsoft-specific tooling is preferred (kovarex: "I personally prefer needing less microsoft
  related stuff than more"): the destination leans to the GNU dialect on Windows too (the Itanium
  exception model and DWARF, which Linux and macOS need anyway), reached in steps; the game keeps an
  explicit `--toolchain msvc` until its Visual Studio-built C++ libraries are converted or rebuilt.
- Measured before deciding (kovarex: "incremental rebuild time is one of the most critical parts of
  the kpp advantage over C++"): the game's debug leaf-edit and wide-edit rebuild with lld against
  today's incremental link.exe, the release link, release run time (menu maps, unit tests) of the
  MSVC and the GNU dialect, and executable and debug-info sizes. A slower edit loop keeps the
  incremental link.exe as an explicit debug option, never a silent switch.
- The bundled lld is LLVM's own Windows release's, not llvm-mingw's (kovarex, 2026-11-27, "do the
  recommended bundling"): LLVM's release allocates with rpmalloc, llvm-mingw's build from the Windows
  heap, on which a ThinLTO link's threads wait. The game's release build took 175 s with llvm-mingw's lld
  and 69 s with an rpmalloc one (build.md, "The bundled toolchain's lld"). llvm-mingw's clang stays.

### 18. Versions (decided 2026-11-02)

kovarex: "every commit should add to the smallest version". kpp's version is MAJOR.MINOR.PATCH:
- **MAJOR.MINOR** is the file VERSION at the repository's root. It changes only by kovarex's decision.
- **PATCH** is the number of commits on master's first-parent history since the commit that last
  changed VERSION. The commit that changes VERSION is X.Y.0 and every later commit adds 1, so no
  file is edited per commit and parallel threads never conflict over it. kovarex's example: after
  0.0.158 comes 0.1.0, not 0.1.159.
- **Master is a straight line of commits** (kovarex, 2026-12-02: "the main master branch should be
  always a straight line of commits, as if PRs didn't exist, so either we squash or rebase, but not
  just merge"): a pull request lands rebased onto master or squashed, never as a merge commit. A
  merge of master into a branch that master then moved to made the branch's history master's
  first-parent history, and the number went back: 0.2.2064 after 0.2.2079, a number another
  commit's release had already (build.md, "Versions"). GitHub's ruleset "linear master" refuses a
  push to master with a merge commit. A release's tag never moves to another commit: CI's publish
  refuses it.
- The build works it out (compiler/version.cmake) and puts it in kpp, with the commit. A build
  with uncommitted changes adds "+dirty". A build outside git (a source zip) says "unknown" rather
  than guessing. A shallow clone that lacks VERSION's last change is an error, so CI fetches the
  whole history.
- `kpp --version` prints it. A release is named by it (tag v<version>): package.ps1 takes it from
  the kpp it packages and never from its command line (kovarex: "take the version from the
  versioning system always, not from command line").
- VERSION starts at 0.2: CI had already published v0.1.141 to v0.1.146 under the run-number
  scheme, and 0.2.0 sorts above them.

docs/build.md, "Versions", has the details.

### 19. Conditional declarations: `when (condition) declaration;` (decided 2026-11-03)

A declaration that exists in the current scope only when a constant condition holds:
```cpp
{
  when (config::timeMeasuring) TimeMeasurer timeMeasurer("buildPhase");
  buildPhase();
}   // when it exists, its destructor runs here, as in the C++
```
- The condition is any constant expression, as `if constexpr`'s: a `config::` value, or a property of
  a template's types (decided per instance).
- When it is false, the declaration does not exist: no storage, no constructor, and its initializer is
  neither evaluated nor checked, as a discarded branch. A false `operator=` leaves the class its implicit
  assignment, as when it is not declared at all (`#ifdef DEBUG` around it in the game's classes).
- When it is true, it is an ordinary declaration of that scope: the same lifetime and the same place
  of its destructor.
- A use of the name is checked in the configuration (and template instance) being built: where the
  declaration does not exist there, the use is a compile error in that build, never a silent fallback
  to another declaration of the same spelling (a `when` declaration that does not exist still hides
  outer names). A use inside a discarded branch (`if constexpr` on a false condition, or another
  `when` that does not exist) is not checked, as any discarded code.
  kovarex, 2026-11-03, first decided a structural check reporting a misplaced use in every
  configuration, then reversed it after the counter-example of several `when` declarations of one name
  under unrelated or platform conditions: "the conditions and logic can be complex, and we can't cover
  everything ... only report errors for this specific configuration being built right now".
- `if constexpr` keeps C++'s scoping; kpp adds no exception to it.
- It stands wherever a declaration may: in a block, at namespace scope, and as a class member
  (kovarex, 2026-11-03: "Having it for members makes 100% sense", for statistics and debug members).
  A `when` member is part of the class's layout only where its condition holds, per configuration and
  per class template instance. A constructor's member initializer for a `when` member exists exactly
  when the member does, as part of that member's declaration.
- Several `when` declarations may declare one name in one scope (kovarex, 2026-11-03), as an
  `#ifdef`/`#else` pair did: `when (config::debug) DebugTimer timer("x"); when (!config::debug)
  NullTimer timer("x");`. It is decided at compile time: where two of them exist at once, in a
  configuration or a template instance, that is a clash and a compile error there.
- `when` is a keyword. It is not one in C++, and the converted game never uses it as a name.

Why (kovarex, 2026-11-03): converting `#ifdef DEBUG` to `if constexpr (config::debug) { }` gave each
block a scope of its own, which broke a debug-only local used by a later block, a constant whose
value differs per configuration, and an RAII object such as a time measurer, whose lifetime would end
with the block. Making `if constexpr` scope-free for config conditions, or adding a separate
scope-free `if`, was rejected as a special exception ("not very elegant"). A constant that differs
per configuration converts to `constexpr i32 ROW_STEP = config::debug ? 4 : 2;`; a declaration that
exists only in some configurations is a `when`. kovarex: "it solves at least 2-3 problems we had, and
is simple."

### 20. `T^`: the library's UniquePtr<T> written short (decided 2026-11-04)
`T^` is sugar for the standard library's `UniquePtr<T>` (with its default deleter), and nothing
else: the compiler has no owner type of its own, so overloads, templates, deduction, traits, layout,
destruction and the C++ guarantees are UniquePtr's (docs/stdlib/uniqueptr.md). `Item^` and
`UniquePtr<Item>` are one type. Deleters and arrays keep their library names (`UniquePtr<T, D>`,
`UniqueArray<T>`). kovarex wants it for reading, `Vector<Item^>` over `Vector<UniquePtr<Item>>`, and
decided against a built-in after the lesson of Rust's `~T`: it was replaced by the library's
`Box<T>` because a type built into the compiler (its own deref, move and drop, no allocator
parameter, no methods or impls of its own) made library pointers second-class. That lesson is about
where the type lives, not the spelling; Swift's `[T]` and `T?` are sugar printed back as sugar.
kovarex: "lets learn from mistake of others, and make it syntactic sugar, while still being the
UniquePtr".
- **Grammar.** `^` is a declarator beside `*`, `&` and `&&`, with the same rules for `const`:
  `const Item^` owns a const Item, `Item^ const` is a const owner (`Item^ const&` for a parameter),
  `Item^*` a pointer to an owner. The parser writes it as `::UniquePtr<T>`. It is the declarator
  only where what follows cannot start an operand: not before `(`, a literal, a unary operator,
  `sizeof`, `new`, `this`, `true`, `false` or `nullptr`, so `a ^ (b)` and `x ^ 3` stay exclusive or.
  A name may follow (`Item^ item;`); where a type is only tried (a template argument, a cast's
  parentheses) `a ^ b` is then no type and is read again as an expression; as a statement, `a ^ b;`
  is a declaration, as `a * b;` is. There is no functional cast through `^` (`UniquePtr<A>(p)` keeps
  the long name, as C++ has no `T*(x)`). Imported C headers keep `^` as exclusive or.
- **Printing.** Errors and the language server's hover print `UniquePtr<T, DefaultDelete<T>>` as
  `T^` (TypeTable.cpp, toString), and so does an error's `(in ...)`, which names the function as the
  program writes it (`(in owned(Item^&))`, `(in sum<int32>(const Vector<int32>&), requested by
  main())`, `(in a lambda in main(), line 29)`; codegen's displayFunctionName, B, 2026-11-04), no
  longer by its IR name (`@"owned(UniquePtr<Item, DefaultDelete<Item>>&)"`). An error in an
  instantiation is followed by a note per step of the chain that asked for it, innermost first, at
  the requester's statement (`path(line): note: in instantiation of inner<int32>(int32) requested
  here`, as C++ compilers' "required from here"; the first 8 and the last 4 of a longer chain;
  codegen's instantiationNotes, 2026-11-22). Qualified names (the IR's, debug information's) keep
  the class's own, so the IR does not change; the debugger's display names are F's (natvis, debug
  type names).
  The debug information names the class `T^` (its identifier stays the qualified name), so Visual
  Studio's Watch and Locals show `Item^` as the type (docs/debugging.md, "Values in Visual
  Studio"); its evaluator reads `^` in an expression as C++/CLI's handle, so a cast to `Item^*`
  does not evaluate there.

### 21. Placement new over const objects (decided 2026-11-04)
A placement new ends the object in its place and starts another there. kovarex's three rules ("Ok,
to all", 2026-11-04):
- **Over an object declared const: an error.** A const local, a parameter taken by value, a const
  global or static, a member or element of one, where the place visibly names it: `new (&limit)
  int(4)`, `new (&pair.b) int(7)`, `new (&table[1]) int(10)`, `new (table) ...` for a const array.
  "a placement new over 'limit', which is declared const: a const object is never replaced". A
  const object's value may be folded where it is read, and its storage may be read-only; C++ makes
  replacing one undefined ([basic.life]/10). A reference names an object declared elsewhere and
  is not visibly const; neither is anything reached through a pointer.
- **Over an object with const or reference members: allowed, replaced transparently** (C++20's
  [basic.life]/8 without its exceptions): the old name, an old pointer and an old reference reach the
  new object, its const members' and references' new values included. kpp has no `launder`; the code
  generator never assumes a const member or a reference member unchanged across a placement new
  (no invariant loads, no folding of a member's value from its initializer).
- **Through a pointer, const_cast's included: allowed, as in C++.** The containers of const
  elements construct into their storage through a `const T*` (section "kpp v0", pointer
  conversions), and `new (const_cast<T*>(view)) T(...)` over an object not declared const is
  C++'s rule. Over one declared const it is undefined; a Debug check that the address is not in
  read-only memory is allowed by the decision and not built (a thread that adds it says so here).

Specs: language/placement_new_over_const_object_is_error, language/placement_new_replaces_transparently.

### 22. A grammar without name lookup (decided 2026-11-04)
kpp parses every file before any name is known (section 2), so where C++ needs to know whether a
name is a type or a template, kpp decides by syntax alone and the resolver rejects what does not
fit, never reading it another way. This settles the open question "Syntax must be parseable without
name lookup" (kovarex, 2026-11-04).
- **`a * b;` is a declaration.** A statement of a name, `*` (or `&`, `&&`, `^`) and a name, then `;`,
  `=`, `{`, `(`, `,` or `[`, declares the second name, a pointer to (reference to, owner of) the
  first. With `a` a variable it is an error ("'a' is a variable, not a type"), never a product whose
  value is dropped; `a b;` the same (before this a variable's name used as a type silently meant
  its type, the reading that only sizeof's operand has).
- **A variable's name is no type anywhere** (2026-11-29). Where a type is written, a name that finds a
  variable or a parameter is an error naming the place: a class's base ("a class's base is a class"),
  an alias or a typedef, a function's result, a cast's target, a new-expression's type, as a
  declaration's above. Only sizeof's and alignof's operand reads it as the variable (`sizeof(prefixes)`,
  `sizeof(nums[1])`): the parser marks that operand (NamedType::sizeofOperand), and nothing else turns a
  variable into its type. A subscript there is an element of the variable, an array's or a pointer's, or what a
  class object's operator[] returns for that index (2026-11-30, `sizeof(channels[0])`); where that has no type
  (an operator[] that is a template, deduces its result or is not const for a const object) it is an error that
  names the expression to write, `sizeof channels[...]`. Before, every type naming a variable silently meant the variable's type, as
  far as the walk of the variable's own file had got, so the answer depended on the order of the
  threads: OpenTTD's Squirrel, converted, had `const auto CHAINABLE_OBJ = SQCollectable;` and `class
  SQDelegable : public CHAINABLE_OBJ`, whose base was SQCollectable or none, and whose members' errors
  changed with the thread count. The converter writes a macro whose body is a type's name (a name the
  program declares or names as a type and never as a value) as an alias, `using CHAINABLE_OBJ =
  SQCollectable;`. The declaration's own initializer, which the parser makes of `T x(args)` and which
  shares its type, keeps the declaration's type (`Lock Lock(&x);`: the name there finds the local,
  declared before its initializer, [basic.scope.pdecl] 1). A data member's own type names what is
  around its class in the same way (`OnUpdateFunc* OnUpdateFunc = nullptr;`, `Box<Value> Value;`, as
  clang and MSVC read it; gcc refuses it, -Wchanges-meaning, as [basic.scope.class] makes it
  ill-formed, no diagnostic required; 2026-11-29, Unreal's TraceLog); anywhere else in the class the
  name is the member, in a declaration before it too. Whether a base makes a class polymorphic
  (the struct rule) is read from the bases' scopes, so a struct walked before its base's base clause is
  checked the same.
- **`T(x);` is an expression**, a temporary T made from x (C++ declares x there). Parentheses in a
  declarator only group: `int (*twice)(int)`, `int (&row)[4]`; `int (x);` is the expression
  `int(x)`.
- **No chained comparisons without parentheses.** A relational operator with a relational operand,
  or an equality operator with an equality operand, is an error: `a < b > c` (C++'s
  `(a < b) > c`, a template-id to a reader), `a < b < c`, `a == b != c`. Parenthesised, or a
  relational inside an equality (`a < b == c < d`), it is as C++. kpp's own sources only: the
  converter's C++ input keeps C++'s reading.
- **`a < b >> c` needs parentheses** (kovarex, 2026-11-05: "Yes, rule 3"). A `<` whose list a `>>`
  closes reads two ways, C++'s comparison with a shift (`x < (y >> 2)`, with x a variable) and the
  template-id below (`x<y> > 2`, `>>` split into two `>`). Like a chained comparison it is an
  error naming both, never a guess: write `x < (y >> 2)` or `x<y> > 2`. Not when the arguments can
  only be types (`v<const T*>> 1`), and `>>` still closes nested template arguments
  (`Vector<Vector<int>>`, in a type or in an expression's template arguments, and a list opened
  inside another list's argument: `EnableIf<!isSame<T, A> && !isSame<T, B>>>`, the game's
  IDWithQualityFilter). Found as Atlas.kpp's
  `x < source->width >> (mip + 1)`, read as a template-id so that a mipmap loop never ran; the
  converter writes such C++ as `x < (source->width >> (mip + 1))` (C's 675a5395), but not after a class template's
  or an alias template's name, whose `<` C++ reads as its template arguments however it is spaced (Unreal's
  AnalyticsProviderCSV.h, `using TArchives = TMap < FString, TSharedPtr<FArchive>>;`, whose last argument it wrote in
  parentheses until 2026-12-02, a parse error; cppinput spaced_template_arguments_closed_by_a_shift_token). Spec
  language/less_than_then_shift_needs_parentheses.
- **Template arguments by the token after `>`** (C#'s rule). In an expression, `name<...>` is a
  template-id when the token after its matching `>` is `(`, `::`, `{`, `)`, `,`, `>`, `;`, `]`, `.`,
  `->`, `...`, `>>`, `}`, `:` or the end, or a binary operator that cannot start an operand (`==`,
  `!=`, `&&`, `||`, `?`, `/`, `%`, `|`, `^`, `=`, `<`, `<=`, `<<`, `<=>`); so `f(a<b, c>(d))` is a
  call of the template a, and `f(a < b, c > d)` passes two comparisons. An argument that can only be
  a type (`v<const T*>`) makes it a template-id whatever follows; one with `&&` or `||` at its top
  level makes it a comparison. With the comparison chains an error, the guess can no longer pick a
  silent wrong reading: `a < b > c` is an error either way.
- **The most vexing parse, by scope** (kovarex accepted the coordinator's proposal, 2026-11-04). In a
  body `T x(...)` is always a variable, `T x();` too (value-initialized, where C++ declares a
  function); a body declares no function. At namespace and class scope `T f(...)` is always a
  function, and a variable there is written with `=` or `{}` (`Widget global{1, 2};`). Before, both
  were guessed from the parentheses' contents (a literal or an expression made a namespace-scope
  variable, empty or a builtin type a local function). kpp's own sources only: the converter's C++
  input keeps the guesses, and the converter writes the game's namespace- and class-scope objects
  `T x{args}` (`static constexpr CargoStationID EMPTY_CARGO_STATION_ID{CargoStationID(-1)};`). In
  that input a lambda first makes an object, as C++ reads it: no parameter starts with `[` but an
  attribute's `[[` (Unreal's uLangCore, `const CAllocatorInstance GSystemAllocatorInstance([](...)
  -> void * { ... }, ...)`, until 2026-12-02 a function's parameters, a parse error; cppinput
  namespace_scope_object_built_from_lambdas). A body's `extern` declares a function whatever its
  parameters, since an extern takes no initializer, and the converter removes a C++ one: it names the
  program's function, which kpp sees from every body (OpenTTD's strings.cpp, `extern void
  Win32SetCurrentLocaleName(std::string iso_code);`, until 2026-12-05 a variable and a parse error;
  cppinput block_scope_extern_function_is_the_one_defined). A
  typedef's declarator is a function type wherever it looks like one (`typedef int Local(int, int);`
  in a body). A function's parameter whose type names a variable is an error, so `Box box(four);`
  at namespace scope is "'four' is a variable, not a type", never an object. This replaces kpp v0's
  rule 2 below.
- **Parenthesised declarators** (2026-11-06). A statement's `T (*name)(...)`, with any run of `*`,
  `&`, `&&`, `C::*` and cv-qualifiers before the name, declares after any type; so a call of a call,
  `f(*p)(x);` and `f(**p)(x);`, reads as a declaration and is a compile error when f is no type
  (a grammar without lookup cannot tell them). Nested parentheses (`(*(*name))(...)`) and a
  following `[` or `=` declare only after a type no expression starts with, a keyword's, a qualified
  or a template name's: `f(*(p))(x);`, `row(*p)[0] = v;` are calls.
- **`(T)(x)` before a postfix operator.** A parenthesised name before a parenthesised operand is a call
  to the parser, which the resolver makes the cast `T(x)` when the name is a type's. Followed by `.`,
  `->`, `[`, `(`, `++` or `--` it is an error that asks for `T(x)` or `(T)((x)...)`: C++ casts the
  whole postfix expression there, `(T)((x).m)`, the parser applied the postfix to the cast. Casts one
  after another, `(u64)(u32)(x)`, read as in C++, three or more too, and so does a cast to a type written
  with a keyword, a `*` or a number type's name (`(i32)(box).value`). Before a postfix operator casts one
  after another read as in C++ when the last name is a number type's (`(Box)(i32)(item).kind`), and are
  the same error when it is another name (`(Box)(Count)(item).kind`); until 2026-12-02 the postfix
  applied to the casts, silently where Box has the member (OpenTTD's `(ScriptRoad::RoadType)(int)(...)
  ->roadtype`). `++` and `--` were read the parser's way until 2026-11-29, silently where T is a class
  with a postfix operator: `(Counter)(count)++` incremented a Counter made of count, C++ count itself.
  The converter writes C++'s reading out, `(T)((x)->m)` (Unreal's TraceLog, from lz4), after casts one
  after another too, `(T)(U)((x)->m)` (until 2026-12-02 it wrote them as they were).
  A parenthesised type with template arguments before a lambda casts the lambda,
  `(std::Function<i32(i32, i32)>)[](i32 w, i32 h) -> i32 { ... }` (Unreal's GeometryCore, a TFunctionRef), as C++
  does: there a `[` starts a lambda when its `]` is followed by the lambda's body, its template parameters, or its
  parameters and then its body, `->` or a specifier; otherwise it is a subscript, `(Table<i32>::steps)[i](4)`,
  `(Table<i32>::limits)[i] < 5` (2026-12-02).

Specs: language/statement_type_star_name_is_declaration, statement_variable_star_name_is_error,
base_naming_a_variable_is_error, type_naming_a_variable_is_error,
local_named_like_its_type_direct_initialized, functional_cast_statement_is_expression,
chained_comparison_is_error, template_arguments_by_the_token_after, most_vexing_parse_by_scope,
namespace_scope_parentheses_declare_a_function, call_of_a_call_stays_a_call,
parenthesised_type_before_a_postfix_expression_is_error, chained_casts_of_parenthesised_type_names,
casts_one_after_another_before_a_postfix_expression(_is_error);
expressions/c_cast_of_a_lambda_to_a_template_type;
classes/struct_deriving_through_a_base_declared_later_is_error; tests/cppinput
macro_naming_a_class_is_an_alias, cast_of_a_postfix_expression, casts_one_after_another_of_a_postfix_expression.

Default arguments add up over a function's declarations in one file, as in C++ ([dcl.fct.default] 4),
with a difference that order independence makes: each declaration has them all, so a call before the
declaration that adds one sees it (C++ rejects that call). A redeclaration of a template adds none,
as in C++. Declarations in two files do not add up: a call that needs both is a compile error. Spec
language/default_arguments_split_over_declarations. Once they add up, a parameter after one with a
default argument has one too or is a pack, else it is an error at that parameter, as C++'s "missing
default argument" (2026-11-10; accepted until then, the default of no use). A std::Text parameter, the
last, takes the remaining arguments and needs none; a lambda's are checked as it is parsed, its one
declaration. Spec language/default_argument_before_a_parameter_without_one_is_error.

### 23. Named return elision is guaranteed (decided 2026-11-04)
kovarex, 2026-11-04: "OK, guaranteed." C++ allows a compiler to build a returned local in the
caller's result (NRVO) and lets it copy or move instead; kpp always elides, so that what a return
costs, and whether it runs a constructor, does not depend on the optimizer or the build.
- **The rule.** When every `return` of a function returns the same local variable, that variable is
  built in the caller's result: no copy and no move, in debug and release alike, and its class need
  not be copyable or movable. "The same" is one declaration, not one name (two blocks' `T a; return
  a;` are two); the variable is automatic (not static, thread_local or extern), not volatile, not a
  reference, a structured binding, a catch parameter, a `when` declaration absent in the
  configuration or declared `alignas` (the caller's object has its class's alignment), and of the
  function's result class, cv ignored (`const T t; return t;` is elided; with `auto` the deduced
  type is compared, in each instance of a template or a generic lambda its own). The returns of a
  lambda or a local class in the body are their own functions'. A function with no return of it, or
  one that can fall off its end, has none. Every return naming the variable lies in its scope, so
  that scope covers them all.
- **Otherwise** `return name;` of a local, a by-value parameter or an rvalue reference (`M&& m`), the
  name possibly parenthesized, is C++'s implicit move ([class.copy.elision]/3): the name is an rvalue
  first, so the object is moved, never copied when it can be moved; a lambda's capture is the
  closure's member and is copied. `throw name;` moves likewise when no try block lies between the
  throw and the variable's scope. A function returning an rvalue reference given an lvalue of its
  type (`int&& f(int&& x) { return x; }`) is an error, as in C++20 (C++23's P2266 is not taken). A const local returned as another class binds the copy constructor through
  `const T&&`, as in C++ (WireAddedUndoAction::getWire's `const Wire` returned as `Optional<Wire>`).
  `--return-copy-warnings` (off by default) names each return that copies or moves, and why.
- **Lifetime.** The variable's object is the caller's: leaving its scope without returning (a loop's
  iteration) destroys it there, a throw after it is built destroys it in the result, and a return of
  it destroys every other local and leaves it built.
- **As built.** The rule is the resolver's (`GlobalScope::namedReturnVariable`, A: a function's, or
  a body's given its result type and the template arguments it is typed under, which codegen asks
  for each instance's typed copy and each lambda's operator); codegen builds the variable at the
  result's address (`sretAddr`; its debug variable there; a result that comes back in registers is a
  class copied as bits, with no constructor to skip) and skips its destructor on the return path
  alone (B); the interpreter elides too (D), so that a class that cannot be moved returns by name in
  a constant expression as well; kpp's inliner inlines no function whose result is returned in
  memory, so it never meets the variable (inlineCall refuses one, D). Specs
  language/named_return_elided, named_return_of_non_movable_type, named_return_fallback_moves,
  named_return_destroyed_in_slot_on_throw, named_return_loop_variable,
  named_return_typed_per_instance.
- **At compile time** (D) the interpreter's `return v;` of the variable is the result, as at run time:
  no copy or move constructor runs, v is destroyed once, with the result, and a template's variable
  is decided under the evaluation's arguments (language/consteval_named_return_variable_is_the_result).
  An address of v the evaluation took while it filled v (an element's through `operator[]`) names
  v's place in the callee, which ends at the return: a read through it, or a comparison of it, is
  then no constant, as C++'s constant evaluation rejects a pointer to an ended object, never an
  answer other than the program's, where that address is the result's.
- **A class argument by value** (thread "Pass unique_ptr and small types in registers in kpp", 2026-11-27): the
  caller builds the parameter object (a temporary argument is it), and it is the caller's until the call: an
  exception before the call (a later argument's evaluation, a default argument, a throw-expression among the
  arguments) destroys it there, as C++ destroys the parameter objects of a call that does not happen. From the
  call it is the callee's, which destroys it at its end or when an exception leaves it (MSVC's rule, kpp's on every
  target). Codegen: argumentText keeps each one in the statement's temporaries as destroyed only by an exception
  (unwindOnly), and the call hands them over (handOverArguments) right before its call instruction. Until then a
  later argument that threw left it alive (`f(Owned(1), boom())`). A member assigned through an `operator=` that
  takes its class by value (copy and swap) gets a copy of the source's member, never the member itself (it was
  passed, swapped into and destroyed). Specs language/class_argument_built_before_a_later_argument_throws_is_destroyed,
  member_assigned_by_an_operator_taking_its_class_by_value.

### 23a. Safe navigation `?->` and the Elvis `?:` (built 2026-11-06; Q1 to Q4 decided and built 2026-11-07)
The readme's rule, with what it left open answered by kovarex on 2026-11-07: Q2 to Q4 as built, Q1 in a
new shape ("the rest should be optional").
- **`a?->b`** runs what follows only when a is set. Everything after a `?->` in the postfix chain belongs
  to it: members, calls with their arguments, subscripts (`a?->b->c`, `a?->f(g())`: g is not called when a
  is not set). Parentheses end the chain.
- **When a is not set** (Q1): a pointer result, raw or a class with `operator->` and a bool conversion
  ("unique ptr and such": UniquePtr, `T^`, SharedPtr), is null; a bool result is false; a void call does
  nothing; any other result makes the whole expression `Optional<T>`, so `i32 s = t?->engine->power;` is a
  compile error and `i32 s = t?->engine->power ?: -1;` works: `?:` on an Optional gives its value or the
  right side. Classes too: `t?->name` is `Optional<String>`; an Optional result stays one Optional (it is
  a class with operator-> and a bool conversion).
- **The result is always a value** (Q2), of the unqualified type, never an lvalue: `a?->x = 3;` is an
  error, and a function giving `T&` gives a T, copied (inside the Optional too). `void` is fine as a
  statement. A type that cannot be copied is an error at the `?->`.
- **As a statement** (2026-11-26), its value unused, `a?->f(...);` gives nothing: f runs when a is set, no
  Optional is built and nothing is copied (a reference result was copied silently, and one that cannot be
  copied was an error); so each `?->` after it in the chain (`a?->b()?->f();`).
- **Left of `?->`**: a pointer, or a class with `operator->` and a bool conversion (`T^`, Optional).
- **`a ?: b`** is `a ? a : b` with a evaluated once, typed as that conditional is, so an lvalue when both
  are lvalues of one type. `c ?::x : y` is C++'s conditional.
- **How it is built.** The parser writes them as ConditionalExpr: `(a) ? held : b` and `(a) ? held->b : default`,
  where the parenthesis (ParenExpr::holds) evaluates a once and HeldExpr is its value, so that whatever
  walks an expression walks them with no case of its own; a chain's `?->`s nest. The walker types a `?->`
  of a value as `Optional<T>` (Walker::safeNavigationOptional), so the code generator builds the Optional
  from the taken branch and the default is the empty one; `o ?: b` of an Optional o and a b of another type
  becomes `(o) ? *held : b`, Optional's operator*. `a?->x = 3` is an error whatever x is, an Optional's
  operator= too. Both are constants when
  their operands are. kpp's own sources only: the converter's C++ and C keep the nodes they had.

Specs: language/safe_navigation* (safe_navigation_gives_an_optional for Q1, safe_navigation_statement_copies_nothing), language/elvis.

### 23b. Required `override` (an error since 2026-11-07, rules decided 2026-11-07)
Every function that overrides a virtual one says so. It landed in three steps: a warning under a flag,
counted on the game (13 functions, all cxxopts'), the converter writing the word (C, 8af8a46f), then the
error, at the in-class declaration: an out-of-line definition cannot say `override`. A class template is read per instance, each instance the program names, called or not,
as a virtual call reaches a member no walk does. Exempt: destructors (Q5, below). `final` alone says
`override` too (kovarex, 2026-11-07, Q6). The check is per instance (Q7): in a class template whose base
is its parameter, a mixin over polymorphic or plain bases, each instance overrides or not by its argument,
and the error is at the instance that overrides without saying so or says `override` of nothing, naming
it: "g says override and overrides no virtual function in Mixin<Bare>: remove `override`". An unmarked one
is "g overrides a virtual function: write `int g() const override`, not `int g() const`" (", in Over<Base>"
for an instance's). `virtual` beside `override` stays allowed (Q8). `--override-warnings` then listed only
the classes whose destructor would become virtual, and went when that rule was built (2026-11-09). Specs language/override_is_required,
classes/override_of_nothing_is_error, classes/override_of_nothing_in_an_instance_is_error.

`final` closes as in C++ (2026-11-10; both accepted before, a virtual call through the base reaching the
override). A function overriding one a base says `final` is an error, whatever it says itself, a class
template's at its instance ([class.virtual] 4): "f overrides Base's, which is final (line 9): rename it,
or remove that `final`". So is a class deriving from one said `final`, or from one whose destructor is
(its own destructor, written or not, would override that one): "FromSealed derives from Sealed, which is
final (line 7): remove that `final`, or derive from another class". Specs
classes/override_of_a_final_function_is_error, classes/deriving_from_a_final_class_is_error.

**A polymorphic class's destructor is virtual** (kovarex, 2026-11-07, Q5; built 2026-11-09). A class with
a virtual function, its own or a base's, has a virtual destructor, written or not; `virtual ~X()` stays
allowed and says nothing more. "What is the point of a non-virtual destructor": `delete` through a base
of such a class is no longer undefined behaviour, and a destructor needs no `override`. A deliberate
difference from C++. Built (D, from A's queue):
- One test, Impl::hasVirtualDestructor: written so, a base's, or the class polymorphic and not marked
  [[foreign_vtable]] (its own or a base's). The checker reads it (`~X() override` over such a base overrides,
  an override's noexcept, the traits), the evaluator's `delete`, and codegen's vtable (collectVtables).
- The slot, where no base has one: a declared destructor takes it where it is declared, as one written
  `virtual` does, so the word changes no layout; an implicit one after the class's own virtual functions.
  The functions declared before it keep their slots, so a C table of them still matches
  (interop/c_object_with_vtable, whose Counter gained the slot after its two functions).
- Such a destructor is not trivial ([class.dtor] 8: no virtual one is): isTriviallyDestructible<Shape> is
  false where C++ answers true, as for `virtual ~Shape() = default`.
- An override that may throw of such a destructor, noexcept as its class's parts make it, is an error
  ([except.spec] 4), as for one written virtual (kovarex, 2026-11-09, of three options: the check for
  written virtual destructors alone, with an exception through such a base propagating or terminating,
  were the others): the base says `noexcept(false)`, or the override does not throw. In the game, three
  test fixtures holding a TestScenario (whose destructor may throw) under GameViewControl and
  LatencyInputActionQueueInterface; the converter's edits make them comply (C). Marking those two bases
  `noexcept(false)` spreads through multiple inheritance (NetworkInputListener has InputListener's
  written virtual destructor beside LatencyInputActionQueueInterface's).
- `--override-warnings`, which listed each class the rule would change ("X has a virtual function and an
  implicit destructor, which becomes virtual (its vtable gains the slot)"), went with it.
Specs classes/polymorphic_class_destructor_is_virtual (implicit, declared without `virtual`, protected, a
second base, an instance, UniquePtr, `p->~Base()`), classes/polymorphic_class_destructor_is_not_trivial,
classes/destructor_says_override_of_a_polymorphic_base, classes/destructor_override_of_nothing_is_error,
classes/polymorphic_class_with_a_deleted_destructor (its slot null, as a pure function's, a derived class's too),
classes/destructor_that_may_throw_under_a_polymorphic_base_is_error.

The count before it was built (2026-11-07, with --override-warnings): 942 classes of the game change (243 in src, 699 in tests), 890 with
an implicit destructor, 29 a protected one and 23 a public one; 48 gain the slot, every other one deriving
from them. Ours: none. One of the 48 is interop and would break: IUnknown, in the generated
src/Graphics/DX11/ComInterfaces.kpp, the root of 112 COM interfaces the system's objects are called through
(declared with no destructor, as COM objects are released): a slot in it moves every method of the 111
derived interfaces. The other 47 are the game's own (Freezable, Targetable, ThreadListener, ...).

**`[[foreign_vtable]]`** (kovarex, 2026-11-07: an explicit mark; an exemption of pure interfaces and the
COM types imported again were rejected): on a class it says an outside ABI fixes its vtable. It gets no
destructor there, and `delete` through a pointer to it is an error ("Device has [[foreign_vtable]] (from
Unknown): its vtable has no destructor, so delete cannot destroy it: release it the way its ABI says"), so
the rule's safety holds. The mark is inherited, so generate_com.py writes it once, on IUnknown, and its 112
interfaces have it (2026-11-09, with the rule), and so does a kpp class implementing one. Such a class may
declare a virtual destructor, its slot after the interface's functions, and then be deleted through itself:
the game's WindowsWriteStream (GDIPlus.cpp, an IStream for GDI+) declares one and its Release does `delete
this`. Built 2026-11-07: the attribute, the inherited lookup (Impl::foreignVtableClass), the delete error,
and --override-warnings leaving such classes out. Specs classes/foreign_vtable_keeps_its_layout,
classes/delete_through_a_foreign_vtable_is_error, interop/c_object_with_a_foreign_vtable_keeps_its_slots
(C's table of an interface deriving from another, called both ways, and an implementation deleting itself).

The rest of the count: the 13 functions are cxxopts' (abstract_value<T> : Value, a named base); no instance
of a class template whose base is its parameter overrides without saying so or says `override` of nothing,
in the game or in ours.

The game's count (factorio-in-kpp's src, libraries and tests at Factorio 4c178a5b915, tests.cmd's build
with --override-warnings --emit-llvm): 13 functions, all in libraries\cxxopts\cxxopts.kpp, and 490
destructors if Q5 does not exempt them.

An instance's errors come from the loop over the class instances the program names (the one that checks
their static_asserts), as no walk reaches a member only a virtual call reaches. They are reported outside
any walk, as those static_asserts are, so a compile server walks a file with one again from scratch
(BodyGraft's unitlessErrorIn) rather than keep it after its fix.

Specs: language/override_is_required, classes/override_of_nothing_is_error.

### 23c. Required `this.` and `This` (warning built 2026-11-07, rules decided 2026-11-07)
A member is named through the class, so that a new local or global never changes an existing line.
kovarex, 2026-11-07:
- **`this.x`** for an instance's data members and member functions (`this.f()`). Q13: `this` is a reference
  everywhere, never a reference in one place and a pointer in another, so the readme's "required `this->`"
  was a mistake for "required `this.`" (23d).
- **`This`**, a type keyword (Q9, after Rust's and Swift's `Self` and PHP's `self::`): the class lexically
  enclosing the code. In a class template it is the current instance (`Vector<T>`, the arguments not
  repeated); in a base class it is the base, never the class deriving from it; in an enum's methods the
  enum (`This::North`), and in an enumerator's value, which is in no method, the class around the enum (`enum { Value =
  sizeof(This::test((From*)nullptr)) - 1 }`, a static member as the converter writes it; 2026-11-22, spec
  language/this_in_an_enumerator_value_names_the_class); it works in a static member function. Built 2026-11-07: the token stays an
  identifier, and the unqualified lookup binds `This` to the class around the code as its injected name
  would be (so `This::x` is a qualified member name: hover, go-to-definition and rename through it, F); in
  kpp code nothing may be named `This` ("`This` is a keyword: it names the class the code is in"), and
  outside every class it is "`This` names the class the code is in, and this code is in none". Imported C
  keeps it a name. Specs language/this_names_the_class, language/this_outside_a_class_is_error.
- **Statics** are `This::count` or `Train::count`. `this.count` of a static is an error (Rust's rule: it is no
  value of the object). A static or a friend function has no object: a data member named in one, which C++ allows in an
  unevaluated operand (`sizeof id`, Unreal's FIoChunkId's friend GetTypeHash), is named by its class too, `This::id`,
  the bare member error's fix saying so, and `this` there is an error, as in C++ ([expr.prim.this] 3). Until 2026-12-01
  the fix said `this.id`, which such a function has none of: `sizeof this.id` was the code generator's "this sizeof", or
  in a static constexpr function a silent wrong constant (FSHAHash::GetStringLen's
  `(sizeof(UEArrayCountHelper(this.Hash)) - 1) * 2` was -2, not 40). Specs
  kpp/required_this_data_member_in_a_static_or_friend_function_is_named_by_its_class,
  kpp/this_in_a_static_or_friend_function_is_error. A name of static and non-static member functions named bare is
  `this.f` where it is called, which calls either (kpp/bare_member_of_a_mixed_overload_set), and `This::f` where it is
  a value, not called (an argument, an initializer, `&f`): C++ makes no value of a non-static member function's bare
  name, so the value is a static one's, the one of the type wanted ([over.over]). Until 2026-12-02 the fix said
  `this.f` there too, the error "is a member function, not a value: call it" once written (Unreal's uLangCore,
  `: CAllocatorInstance(Allocate, Reallocate, Deallocate)` beside a member `void * Allocate(uint32_t)`). Spec
  kpp/bare_member_of_a_mixed_overload_set_as_a_value_is_error.
- **Nested types and enumerators** stay bare; `This::State` works too.
- **A bare name is a local, a parameter or a global, never a member** (Q10: "required this is the point of
  this, to make it very clear what is meant by saying just speed"). `void setX(i32 x) { this.x = x; }` is
  the form, with no warning for the parameter beside the member. A bare name that would find only a member
  is the error "write `this.speed`, not `speed`" ("write `This::count`, not `count`" for a static). A bare name with a member and a global
  of its spelling is the global, and no error (kovarex, 2026-11-07: "I would say no error"), neither for
  good nor during the conversion: its safety is --this-warnings reaching 0 on the game before required
  `this.` becomes an error, as those warnings list each such name, "(a bare x will be the one around the
  class)", the silent ones (21 in the game).
- **Where it does not apply** (Q11: "the : constructor doesn't need this as it always means this"): the
  member a member initializer names (`: speed(speed)` is the member from the parameter), `using`
  declarations, and the types in declarations. The initializer's arguments, default member initializers,
  default arguments and lambda bodies are code and need `this.` or `This::`.
  "The types in declarations" are those where `this` is no value: a parameter's type, a data member's type and a
  function's leading return type keep a bare name as the member (`char bytes[limit];`, `decltype(limit) f();`). A trailing
  return type is code, where `this` is in scope: a bare name there follows the rule, as in the body. A requires-expression
  follows the rule too, as the code around it does: the global, or the error, never a requirement silently unmet. Which
  names the rule takes is a mark the parser's last step sets (QualifiedName::requiresThis, markRequiredThis, 2026-11-09,
  D's review), because the evaluator meets a name in an array bound or a template argument before the walk has been there.
  lookupQualified applies it, for every reader of the name: the walk, the evaluator, a template argument and a constant the
  parser read as a type (`Box<limit>`, `sizeof(limit)`).
  Specs kpp/required_this_compile_time_reads_the_same_name, kpp/required_this_constant_read_as_a_type,
  kpp/required_this_types_in_declarations_keep_the_member, kpp/required_this_in_a_requires_expression,
  kpp/required_this_bare_member_in_a_requires_expression_is_error.
- **Whose code** (Q12): all kpp code, the game, the stdlib, the official libraries and the programs.
  Imported C and C++ headers are exempt, "so we can actually use C++ libraries, which we will have for a
  long time".

`This` is an identifier nowhere in the game or our kpp (comments only), so the keyword breaks nothing. The
converter writes `This::` for the statics named bare today, and cxxopts' `using Self = abstract_value<T>;`
can become `This`. (`This` itself is built, above; thread J's spec
language/this_names_the_class_in_nested_local_and_out_of_line_code covers nested and local classes, out-of-line
members, member templates, operators, hidden friends and a static's initializer, 2026-11-09.) In the class's own base
clause `This` names the class too (kovarex, 2026-11-09: CRTP, `class Widget : public Counter<This>`; a class
template's current instance, `Counter<Gadget<T>>`): the base clause is looked up outside the class, so the indexer
marks each `This` written there, under a decltype or an operand too, with the class, and the type lookup takes the mark
first: around a nested class the lookup finds the outer class, which until 2026-11-09 the walk, member lookup through the
bases and the evaluator took while codegen's layout took the nested class. `This::kind` is named through the type `This`
(the parser's QualifiedName::typeQualifier, as `decltype(e)::kind`), so it reads as the class's name would (built
2026-11-09, specs language/this_names_the_class_in_its_own_base_clause,
language/this_in_a_nested_class_base_clause_names_that_class, language/this_in_a_nested_class_base_clause_is_not_the_outer_class_is_error).
The converter writes `This` nowhere else (kovarex).

It lands as `override` does: a warning under a flag, counted, then the converter, then an error. The error is built
(thread J, 2026-11-09) under `--this-reference`, thread A's switch for `this` the kpp way (A's plan: `this` a reference beside
it, one option for both), in the program's own files (not the stdlib, isLibrary, until the option is the default, nor
imported C): a bare name whose lookup finds a data member, a member function or a static member of a class around the code
is looked up again outside every class around it (Walker::bareMemberRule); what that finds is the name, no error, and
nothing is the error with the warning's fix clause, "speed is a data member: write `this.speed`, not `speed`" (a static's
`This::count`). Specs kpp/required_this_bare_member_is_error, kpp/required_this_bare_name_is_never_a_member. The game
builds with the option once the converter has written the warnings' fixes (C) and `this.x` compiles (A's step 1).
`--this-warnings` is the first step and changes nothing else: each
unqualified name that finds a data member or a member function of a class is a warning at the name, "x is a
data member: write `this.x`, not `x`" ("a member function"), a static member's "a static member: write
`This::x`, not `x`", the editor's quick fix (F) reading the fix from that last clause. Not
warned: a name that finds a local or a parameter first (Q10), types, enumerators, nested classes, the name a
member initializer initializes (`: x(1)`, its argument is code), and a name inside a parameter's, a data
member's or a function's leading return type (Q11), where `this` is no value. A default member initializer, a
default argument, a trailing return type, a lambda in a member and an out-of-line member's body are code and
warned. Each name is listed once per line, whichever walks reached it (a class template's own and its
instances'). Until `this` is a reference and `This` exists the fixes it names do not compile: today `this->x`
and `C::x` are the spellings, and the warning counts the names either spelling needs.

**Dependent bases** (kovarex, 2026-11-07, decided and built): it follows from Q10. An unqualified name in a
class template never finds a member of a base that depends on its parameters (`template<class T> struct
D : B<T>`): it is what the scopes around the class have, the global, as in C++, which looks such a name up
where the template is written ([temp.dep] 3); `this.size` (`this->size` today) reaches the base's member,
and a base that does not depend (`B<int>`) is searched as any base. Until 2026-11-07 kpp took the primary
template's member there, ahead of the global (J's silent wrong answer); a base that is the parameter
itself (`: T`) was never searched. Specs language/unqualified_name_skips_a_dependent_base,
language/unqualified_name_only_in_a_dependent_base_is_error.

The counts (tests.cmd's whole-game build with --this-warnings --emit-llvm, places = a name on a line).
The game (factorio-in-kpp's src, libraries and tests at Factorio 4c178a5b915): 282 places for `this.` (134
data members and 148 member functions; 239 in tests, 37 in src, 6 in libraries) and 2,601 for `This::`
(2,011 in src, 392 in libraries, 198 in tests; `type` 202 times, getTypeStatic 65, addCommand 61): its code
style already writes `this->` for instance members and names statics bare. 21 places name a member that
has a global of its spelling (`eof`, `size`, `format`, `toString`, `operator==`, ...), which a missed
rewrite would turn into the global.

Ours (every library's tests, kppsite, kpplex, projectlib, each library's build.kpp): the stdlib has 69 places,
67 static members (59 `npos`, mostly default arguments) and 2 `pmf` in MemFnWrapper; projectlib has 81 data
members, 2 of them (`includes`) beside the stdlib's global includes; the libraries, kppsite, kpplex and the
build.kpp files none, as the code style already writes `this->`.

Dependent bases: no name in the game or in ours resolved through one, so the fix above changed nothing in
either: the count stays a safety check, and converted code relying on the old lookup gets `this.` anyway.

Spec: language/this_warnings_mode.

### 23d. `this` is a reference (decided 2026-11-07; built under --this-reference 2026-11-09; the only meaning 2026-11-10)
The only meaning since 2026-11-10 (step 4 of A's plan): every kpp file, the stdlib's too; C++ the converter reads and C headers
keep C++'s pointer. `--this-reference` and `lib.thisReference` are accepted and change nothing. `--this-pointer` gives the
program's own files C++'s meaning, for the warnings that convert from it (`--this-warnings`, `--this-reference-warnings`):
convert.cmd's passes over the converter's output before its this pass. `auto p = this;` copies the object, as any reference
would, with no error or warning (kovarex, 2026-11-10: "this is a reference, so it tries to do a copy").
kovarex answered Q13 to Q17 on 2026-11-07, as recommended but for Q13. `this` names the object, everywhere:
- **Member access is `this.x`** (Q13 a), the only form; `this->x` is the class's `operator->`, as on any
  object. Required `this.` (23c) is this rule's spelling. The game has 182,657 lines with `this->` for the
  converter to rewrite. Visual Studio's debug windows take `this.x` too (kovarex, 2026-11-09: "In debug
  window we need to write this. to make it consistent"; built in its extension, debugging.md, "this in
  the watch window"; VS Code's debugger loads no extension and stays C++'s).
- **`*this` is the class's `operator*`** (Q14), an error when it has none, saying "write this": `return *this;`
  is `return this;` (8,647 lines in the game), "one of the selling points of the change".
- **`&this` is the pointer** (Q15): `foo(&this)`, `return &this;`, `&this == other`, `delete &this` (5,411 lines
  pass `this`, 926 return it, 3,175 compare it, 163 `delete this`). `this == other` compares the objects through
  operator==, which is the one place a missed rewrite would compile silently (a class with an operator==
  taking a pointer): until the converter's count is 0, `this ==` and `this !=` in converted code are errors.
- **Lambdas** (kovarex, 2026-11-07, replacing Q16): `[&this]` captures the object by reference; a copy
  only as an explicit init-capture, `[copy = this]` (any name, used as `copy.x`; `this` itself is not
  captured then). `[this]` is the error "write `&this`, not `this`", as a silent copy would be a big
  gotcha and a C++ habit must fail loudly; `[*this]` is an error too. `[=]` never captures the object
  implicitly; `[&]` captures it by reference. The converter rewrites the game's 2,902 `[this]` to
  `[&this]` in this step.
- **`this` is never null** (Q17): `if (this)` and `this == nullptr` are errors, counted on the game first.

`this[7]`, `!this` and `this + 1` act on the object, as a reference's do. An enum's methods already have
`this` as the value. The order, as for `override`: warnings under a flag counted on the game, then C's
converter rewrite, then the errors.

`--this-reference-warnings` is the first step (2026-11-07) and changes nothing else: each use of `this` that
changes is a warning in the editor's fix form (23e): `this->` ("write `this.`, not `this->`"), `*this` ("write
`this`, not `*this`", saying so when the class has an operator* that `*this` will call), its address passed,
returned, stored, compared or deleted ("write `&this`, not `this`"), a `[this]` capture (the same), a `[=]`
lambda that uses the object ("write `=, &this`, not `=`"), and a null test, which has no fix to write. The
counts, lines of tests.cmd's whole-game build (factorio-in-kpp at Factorio 4c178a5b915) and of ours (every
library's tests, kppsite, kpplex, projectlib):

| | the game | ours |
|---|---|---|
| `this->` | 185,189 | 4,439 |
| `*this` | 3,655 | 230 |
| `*this` of a class with an operator* | 1,442 | 115 |
| the address (`&this`): passed, returned, stored | 8,180 | 51 |
| the address compared with another pointer | 519 | 35 |
| `delete this` | 8 | 0 |
| `[this]` | 2,191 | 7 |
| `[=]` using the object | 0 | 0 |
| a null test | 0 | 0 |

The address's two rows are one fix: a comparison through a class's operator== counts as passed. Spec
language/this_reference_warnings_mode.

`--this-reference` (the one option for `this` the kpp way, which required `this.` of 23c shares) has the second step (2026-11-09, thread A): the meaning itself, in the program's own files
(ParsedFile::thisReference). The standard library keeps C++'s pointer until the meaning becomes the default,
when it is converted with the switch, and so does what kpp generates (a test build's runner, `<tests>.kpp`);
an enum's methods keep `this` as the value. --this-reference-warnings says nothing of a `this.x` already
written the new way (required `this.`'s fix), whose `&this` fix would be wrong. All 11 libraries of libraries/
pass their tests with the option once both warning modes' fixes are applied (1,377 in 24 files, 2026-11-09).
That is step 3 of the plan, on master for libraries/: each library's build.kpp sets `thisReference` (docs/build.md),
so a library's files take the meaning whoever uses it (`--this-reference-library NAME`), and its own tests with it.
kpplex and kppsite build with the option, and every spec snippet does (the runner passes it), but those about the old
meaning or the warnings that convert from it (`// this: pointer`). projectlib, the stdlib's neighbour next to the compiler, and
the tests outside the spec (tests\run and the tools' inputs) convert with the default, step 4. The old and new
meanings collide (`return this;`, `f(this)`, `auto c = this;` and `this == other` each mean the pointer in
one and the object in the other), so a file takes one meaning whole, never both. The parser writes `this`
as an implicit `*this` around C++'s pointer (ThisExpr::form 1), so the walk, constant evaluation and codegen
see what `*this` gives them, and `&this` as the pointer itself (form 2), never a class's unary operator&.
`[&this]` is C++'s `[this]` capture. These are errors with their fix: `this->x` of a class with no
operator-> ("write `this.`, not `this->`"), `*this` of a class with no operator* ("write `this`, not
`*this`"), `[this]` ("write `&this`, not `this`"), and a `[=]` lambda that uses the object ("write `=,
&this`, not `=`"), and C++'s uses of `this` as the pointer ("write `&this`, not `this`"; 2026-11-09):
returned, stored or assigned as a pointer, passed to a pointer parameter or through C's `...` (which would
take the object itself, silently), cast to a pointer type, compared with a pointer where no operator of the
class takes it, deleted, and the place of a placement new. One converted to a template's own parameter
type is left to codegen's error. The null tests have no fix: `if (this)`, `this == nullptr` and `this &&`. `!this` acts on
the object, as said above. The plan (A-plan-this-reference in the coordinator's notes): C's converter
writes the new forms and the game builds with the option, then ours, then the default with the stdlib
converted. Specs language/this_is_a_reference, this_is_a_reference_through_bases_and_constants,
this_reference_old_forms_is_error, this_reference_address_uses_is_error,
this_reference_capture_of_this_is_error and this_reference_keeps_the_pointer_in_the_standard_library.

The converter's step (C, 2026-11-09; convert.cmd's `this` pass, last before the headline's builds): first required
`this.`'s fixes, from `--this-warnings` of each configuration and platform, applied once (apply-fixes.py --this) while
a bare name still finds the member, as under `--this-reference` one with a global of its spelling would be the global
silently; then `kpp --convert-this-reference DIR...` by each file's tokens: `this->x` as `this.x`, `this->*p` as
`this.*p`, `*this` as `this`, `(*this).x` as `this.x`, `*this.*p` as `this.*p`, a `*this` used as a condition as
`bool(this)` (`if (this)` is the error "never null"), and every other `this` as `&this` (`[this]` as `[&this]`). The
game builds with the option, build.kpp's and the scripts'. In the game (from C:\Factorio 4c178a5b915, the checkout's
files): 218,766 `this.`, 4,857 `this`, 10,896 `&this`; bare members 331 `this.x`, 4,585 `This::x` and 15 by the name of
the class around (a static of an enclosing class: a nested class's `This` is itself). The game's IR, Windows debug,
before and after: the same but for names and numbers that carry a token or a column (a local's or a local class's,
a specialization's, an assert's column, `source_location`'s), the assert texts themselves, one constant read as a
constant (`This::EXPRESSION_OFFSET`, loaded as a global before), and two adjacent startup initializers of two
files in the other order (Frame's and TabbedPane's default styles, which neither reads; across files the order is
unspecified). tests\convert_this checks each form against C++'s output.

### 23e. A fix in a message (F, 2026-11-07)
An error or warning whose fix is mechanical ends, before any " (design.md N)", with exactly one of two
clauses, which the editor's quick fix reads: "write `NEW`, not `OLD`" ("write `this.width`, not `width`",
"write `Direction::North`, not `North`", "write `int g() const override`, not `int g() const`") or "remove `OLD`".
OLD is the source's text as written, starting at the message's line and column: the server replaces it only
when that exact text starts there. Notes go before the clause. So far: --this-warnings, required `override`,
a bare enumerator of a scoped enum, `implicit` written twice or beside `explicit`, and explicit by default's
plain `explicit`, `explicit(cond)` and braced argument ("Explicit by default").

### 23f. `super`: a class's first base (decided 2026-11-10, built the same day)
kovarex, 2026-11-10: classes no longer write `using super = Base;`. Every kpp class with a base has the member
alias `super`, its first listed base, as if it declared `using super = FirstBase;` (public): `super::f()`,
`super(v)` in a constructor's initializer list, `super::Inner`, `using super::super;` for the base's
constructors, `super::super::f()` for the base's own base. Java, Kotlin, Swift, Objective-C and Dart call it
`super`, C# `base`, PHP `parent::`, MSVC `__super` (which searches every base); with several bases kpp's is
the first, as kovarex chose.
- Nothing declares `super`: a member alias, a typedef, a variable, a function or a parameter of that name is
  "`super` is built in: it names the first base of the class it is in, and nothing may declare it" (kovarex:
  a class's own super naming another class "might be a gotcha"). Another base is named by its own name.
- Being the class's own member, the built-in super hides the one its base has, so `super` is never the
  grandparent; in C++ a class without the alias inherits its base's. Adding it changed nothing in the game:
  its IR (the game and its tests, factorio-in-kpp 62f26ec55's sources) was byte-identical with and without it.
- Not for a base that is a pack's expansion (`struct overloaded : Ts...`), and not in imported C. `super` where
  no class around the code has a base is "`super` names the first base of the class it is in, and this code
  is in no class with a base".
- The converter drops `using super = X;`. Where X is the first base (the same tokens, or its last name alone,
  the injected class name) nothing else changes (1,427 of the game's 1,435); where X is another class (a
  second base, a grandparent: 8) the class's uses of `super`, in its body and its member functions defined
  outside it, are written as X (`MainGuiWindow::update()`, `using X::Name;` for `using super::super;`).
Built in the parser (Parser::implicitSuper), so a template's dependent base, instantiation, hover and
go-to-definition treat it as the alias it stands for. Specs kpp/super_names_the_first_base,
kpp/super_without_a_base_is_error, kpp/super_declared_is_error.

### 24. The compiler's own sources: laid out as Factorio's (decided 2026-11-05)
kovarex, 2026-11-05: the compiler's C++ follows Factorio's layout, "one class per file, classes with
capital letters, like LinkHelper.cpp", and refactorings that are clear wins are pushed without asking.
- **Layout.** One directory per component under compiler/src (Resolver, Codegen, Converter, Driver,
  Lsp), PascalCase file names, one class per file where there is a class (`Walker.hpp`,
  `OverloadResolution.cpp`). A class too large for one file is split by topic into files named after
  it (`WalkerCalls.cpp`, `WalkerOperators.cpp`).
- **Inside a class** (kovarex, 2026-11-05, for all of kpp's sources): member functions, nested
  types and statics first, data members last (moved without changing their order, so that the
  layout and every aggregate initialization stay as they were); a defaulted `operator==` where the
  comparison is memberwise; no constructor written that the language gives; private data where the
  class keeps an invariant.
- **How it gets there.** Each split is a pure move first, pushed alone and checked byte-identical
  (object code or the game's IR), then made into real headers and classes one push at a time, so
  that other threads' rebases stay short. The files' line endings stay as they were (resolver LF,
  codegen CRLF).
- **Decisions are made once.** What the checker decides (an operator's or constructor's callee, a
  conversion, the named return variable, a `when` member) is recorded on the typed tree, per template
  instance, and codegen and the interpreter read it instead of deciding again. The refactoring list
  and its evidence: the 2026-11-05 survey (items 1 to 14, tests T1 to T7).

### 25. move, forward and asConst are casts (decided 2026-11-09, built the same day)
kovarex approved thread D's design on 2026-11-09, with asConst and addressof besides move and forward.
clang has worked this way since version 15 for std::move, std::forward, std::as_const and std::addressof.
- **The decision.** A call of the library's `move`, `forward` or `asConst` is typed as the cast it is:
  - `move(x)` is an xvalue of x's type;
  - `forward<T>(x)` is T&& with the references collapsed, an lvalue for T = U&;
  - `asConst(x)` is a const lvalue of x.

  The type checker makes no instance for such a call: no record, no copy of the body, no walk. Code
  generation emits the operand's address (`GlobalScope::callIntrinsicOf`).
- **Keyed on declarations, never on a name.** The intrinsics are the library's own top-level function
  templates of those names, of the shape stdlib/core/Utility.kpp and UtilityExt.kpp declare: one type
  parameter, one reference parameter, a reference returned.
  - Lookup and overload resolution run as for any call. So a namespace's own `move` is its function,
    and ADL's non-template `move` beats the library's template.
  - The evaluator's value categories read the callee's declaration as well. Only in a template's own
    nodes, where the walk leaves a dependent call's callee unrecorded, do they fall back to the name.
- **What stays a function.**
  - The declarations stay in the library, for go to definition and documentation.
  - A pointer to one is a function's, though codegen does not take a template's address yet.
  - A call codegen does not inline (`--no-inline`) is a call: codegen instantiates the body then
    (`GlobalScope::instanceBody`).
  - The compile-time evaluator still runs a body through its instance. That leaves 42 instances in the
    game, a follow-up for the evaluator.
- **noexcept.** It follows the declarations, which are noexcept since thread C's 11009967, as std's are:
  `noexcept(move(x))` is true.
- **Measured.** One debug-info build of the game at -j 32, master 7bcca232 against the change:
  - instance records of move 8,478 -> 4, of forward 4,822 -> 38, of asConst 1 -> 0;
  - function template instantiations 65,200 -> 52,077;
  - instance requests 1,445,386 -> 1,361,953.

  The game's IR is byte-identical apart from its one asConst call, now the identity cast instead of an
  inlined trivial body.
- **`move` of a const object is a warning** (kovarex, 2026-11-09): its result is a const rvalue, which the
  copy constructor takes, so the object is copied. It keeps C++'s meaning and says so, except in a template's
  instance, whose argument may be what made the object const. Spec kpp/move_of_a_const_object_is_a_warning.
- **Not built.** addressof: the library declares none, and the game uses none.

### 26. `debugValue`: what the debugger shows (decided 2026-11-11)
kovarex, 2026-11-11: a type says what the debugger shows with one method the language knows, as `appendTo` (14)
is the one it knows for text: no attribute, one form, the return type saying what it is. The research and the
other options (hand-written files, a format string, calling the program's code): the 2026-11-11 proposal,
"Debugger views for kpp types" (prior art: natvis, GDB and LLDB formatters, LLDB's formatter bytecode, Swift's
`@DebugDescription`, Rust's `debugger_visualizer`, C#'s `DebuggerDisplay`).
- **The method.** `T debugValue() const`. A type that has it shows in the debugger as what it returns, with that
  value's own view: a number or a String as itself, a Span or a container as its elements, a class as its
  members. One method gives both the line in the watch window and the expansion.

  ```
  // FixedPointNumberTemplate: shows 1.5
  f64 debugValue() const { return f64(this.value) * (1.0 / This::ValuesPerOne); }
  // a container: shows {length=3}, expands to its elements
  Span<T> debugValue() const { return Span(this.data, this.size); }
  ```
- **A type without it** shows its members, each by its own view: MapPosition needs nothing, its x and y being
  FixedPointNumbers.
- **Nothing runs in the debuggee.** kpp translates the body into each debugger's own description, per template
  instance (constants such as `ValuesPerOne` folded), so a view works on a crash dump and every instance the
  program uses has its rule. The body is held to what translates: member reads, arithmetic, comparisons, `?:`,
  `if` and `return`, casts, constants, enumerators, pointer reads, and calls of const member functions without
  arguments whose bodies are held to the same (inlined: the type's own conversion, `return this.toDouble();`,
  kovarex 2026-11-12: "Why not use what we already have?"; a member's `debugValue`); no allocation, no writes,
  no calls of other functions. A body outside that is a compile error in the type's own file, so a renamed
  member never leaves a stale rule.
- **It follows the code it calls** (kovarex, 2026-11-13: "Why isn't it using getName?"; option A over views
  that call the program, which a crash dump cannot run, which would run code at every step, and which may deadlock
  a stopped program): calls of const member functions with arguments, of static and free functions and of function
  templates are inlined with their parameters bound to the arguments, `if constexpr` takes its instance's branch,
  and an assert is a case of the rule, `assert failed: TEXT` where the code reaches it and its condition does not
  hold (the game's ID: getName, getPrototype, PrototypeList::getPointer's assert). Measured on the game's
  factorio-test debug build: the whole natvis 45 ms, every debugValue's check 8 to 11 ms, of about 7 s (2026-11-13).
  Values the code makes (a construction, `T::fromIndex(i)`) are their members' expressions, and a lambda passed as
  an argument is inlined where it is called (SignalIDBase::getPrototype's applyOrAbort); a `[[noreturn]]` end after
  the cases shows `reaches abort()` where none is taken, like an assert (2026-11-13).
  The rules are short (kovarex, 2026-11-13: "make the shorter ones"): a choice's case is translated knowing its
  condition, so a switch on the same value inside takes its one case (SignalIDBase's getName in typeToStr's case
  for a type reads that type's prototype list, not a choice of eight); a condition leaves out `!(X == M)` beside
  `X == N`; parentheses only where precedence needs them. SignalIDBase's rule went from 25 KB to 7.2 KB, the
  game's factorio-test natvis from 1,522,941 to 1,503,274 bytes, every display the same.
- **A container's elements come from its own begin() and end()** (kovarex, 2026-11-13: "lets try C", over
  debugCount/debugItem and debugFirst/debugNext methods that would repeat what operator[] and the iterator say):
  every class of the program with const begin() and end() without parameters gets natvis's loop
  (CustomListItems): its iterator's members that operator++ changes are the loop's variables, its operator==
  with end() the break, its operator* the item; a pointer iterator steps by one. An assert on the way stops the
  loop where it fails. The class's data members come first, a row each (kovarex, 2026-11-13: "Yes").
- **debugItems() lists a class's children by hand** (kovarex, 2026-11-13: "We need custom debugItems"), over its
  begin() and end() (PropertyTree's begin() marks the node used and throws on a leaf: no view may do either): a
  const member function without parameters, translated as debugValue is, a case a Span (its elements) or a member
  that is a class (its expansion) under its condition. Automatic: a class kpp cannot follow shows its members as before, listed with
  KPP_NATVIS_ELEMENTS=1 (the game's factorio-test: 693 classes with elements, 107 not, 2026-11-13).
- **It reads a class's static data members** too, globals the program writes (kovarex, 2026-11-13: "Why is it so
  special for the debugValue code to read global?"; the game's ID<T> shows its prototype's name through
  `PrototypeList<T>::indexToPrototype[this.index]->name`): the rule names the global as the debug information does
  (`PrototypeList<ItemPrototype>::indexToPrototype`, the class's instance as the qualifier names it in that instance),
  and an element of the library's Vector is its `items[i]`.
- **It names any member** of its class and its bases, private ones too (kovarex, 2026-11-13, choosing this over
  leaving the asserts of the functions it calls out of the view: "it can explode into new versions of code, and some
  asserts recursively can have meaning"): the debugger sees every member, and a view reads the member itself, not the
  function that guards it (Targeter's view reads its base's `target`, not `get()` with its assert). No other function
  may.
- **Otherwise an ordinary method:** the program and its tests call it.
- **Output.** natvis first (Windows, the natvis kpp already writes into the PDB, thread F); LLDB (formatter bytecode
  in the binary, or Python where a loop is needed) and GDB (Python in `.debug_gdb_scripts`) once kpp writes DWARF
  (stage 2).
- **Open.** Loops in a body (a linked list, a tree: natvis's CustomListItems has them, LLDB's bytecode does not);
  moving the standard library's rules from compiler/src/natvis.cpp into `debugValue` methods in the library;
  the converted game's FixedPointNumber gaining one (thread C) instead of factorio.natvis's six rules; a type's
  `appendTo` that only chains `out << member` becoming its view with no `debugValue`.
- **Built (natvis, 2026-11-11, thread F):** compiler/src/natvis.cpp translates debugValue per class instance
  (docs/debugging.md, "debugValue"): `if (C) return E;` cases and a final `return E;`; members, constants
  folded under the instance's arguments (a constexpr local's too), operators, number casts, a const member
  function's call inlined (the object's own, 2026-11-12, or a member's); a number,
  enumeration or pointer, a class member (its view and expansion), a Span (pointer and length) or a text view
  (a `std::String` of literals and values joined with `+`, 2026-11-12), an enumeration, a class pointer or
  characters (`std::StringView`) returned; casts to enumerations and to class pointers and references. A
  body outside that is an error in every build and in the language server's check. Written with the type's
  own names and conversions (kovarex, 2026-11-12): comparisons of classes with a defaulted `==` against named
  constants, `switch`, a `[[noreturn]]` end, a `str()` returning text inlined with its cases, std::Text pieces,
  choices between texts, conversions to bool and to String.

### 27. `flags`: a set of named bits (decided 2026-11-12, built)
kovarex, 2026-11-12, on the game's eleven flag classes and their debugger rows ("I don't like that it is too
separate things, the enum, and the Flags definition, can we make better?"): a set of flags is a declaration
of its own, as `enum` is, so the names and the type are one thing. Prior art: C#'s `[Flags] enum`, Swift's
`OptionSet`, Rust's `bitflags!`, Qt's `QFlags`.

```
flags EntityUsage : u16
{
  TO_BE_UPGRADED,                         // bit 0
  OWNED_BY_GHOST = 2,                     // bit 1 was removed: it stays unused
  TO_BE_LOOTED,                           // bit 3
  INVENTORY_SIZE_OVERRIDE = TO_BE_LOOTED, // the same bit, a second name
  SAVED = 11,                             // bits 4 to 10 unused
};

EntityUsage usage;                        // the set, stored in a u16, empty at first
usage |= EntityUsage::TO_BE_LOOTED;
usage &= ~EntityUsage::SAVED;
if (usage & EntityUsage::OWNED_BY_GHOST) ...
```

- **The declaration** names the type, its storage (u8, u16, u32 or u64; `u32` when none is written) and
  its flags. A flag's bit is the one after the last flag's that was no second name, the first's 0; `NAME = N`
  gives it bit N by hand (kovarex: "for backwards compatibility when flag is removed and such"), the names
  after it continuing from there; `NAME = OTHER` names OTHER's bit again (OTHER a flag before it) and moves no
  count. Errors: another storage, a bit outside the storage, a bit two names have without `= OTHER`, a flag
  declared twice, a flag named as a member every set has (Storage, fromBits, bits, empty, has, hasAny, set,
  clear, appendTo).
  Spec kpp/flags_declaration, kpp/flags_errors.
- **Members** (kovarex, 2026-11-12, on EntityUsageBitMask's valueForSaving: "Couldn't we make the flags
  structure similar as enum class change in kpp, so it can have methods?"): as a kpp enum's values, the flags
  may stand in a block of their own with members after it, which are a class's (methods, operators, constants,
  constructors: a default one of its own replaces the generated empty set, CraftingMachineFlags starting with
  FULL_DIRTY; fromBits never calls it).
  A named combination is such a constant, not a flag: it has no row in the debugger and printing never names
  it. Spec kpp/flags_with_members.
  ```
  flags EntityUsage : u16
  {
    {
      TO_BE_UPGRADED,
      ...
      SAVED = 12,
      SETUP,
      NON_EMPTY_TARGETER = SAVED,
    }
    static constexpr EntityUsage ADDITIONAL_VOLATILE = This::SAVED | This::SETUP | This::FOUND_BY_ENTITY_ITERATOR;
    u16 valueForSaving() const { return (this & ~This::ADDITIONAL_VOLATILE).bits(); }
    static EntityUsage loaded(u16 value) { return This::fromBits(value) & ~This::ADDITIONAL_VOLATILE; }
  };
  ```
- **A value of the type is a set**; each name is the set of its one bit (`EntityUsage::SAVED`). `|`, `&`, `^`
  and `~` of sets give a set (`~` within the declared bits), `|=`, `&=`, `^=` change one, `==` compares; a set
  is true when it is not empty, so `if (usage & EntityUsage::X)` reads as before. `has(set)` (every flag of
  it set; kovarex's names, 2026-11-12), `hasAny(set)`, `set(set)` and `clear(set)` (`set(set, on)` either, by a bool; kovarex, 2026-11-12: "set method has
  true as default, so you can call just set to turn it on. We have also clear method for better readability"), `empty()`, `bits()`
  (the storage integer) and `fromBits(n)` complete it; no integer converts to a set, and a set to no integer
  (`(usage & X) != 0` is `usage.has(X)`, `(usage & (X | Y)) == 0` is `!usage.hasAny(X | Y)`). All of it is
  constexpr but set, clear and the compound assignments.
- **It saves as its number**: a savegame keeps its bits, whatever names change, so bits by hand keep old
  saves loading. `fromBits` keeps bits no flag names.
- **Its views come with it** (26): printing it gives the names of the set flags, `OWNED_BY_GHOST | SAVED`
  (`{}` when empty; a bit no flag names as its number, `SAVED | 32768`; a second name never). The debugger
  shows the same names, `Red | Blue | 64` (kovarex, 2026-11-12; a chain of natvis views, debugging.md), and a row
  per name, true or false, with the bits (a type's own debugValue replaces the view).
- **How**: the parser writes the class the declaration stands for (spliceFlags, as a test's code): the set in
  a private `__kpp_bits`, each flag a `static constexpr` set located at its name, the operators and appendTo
  written for it (ClassDecl::flagBits tells the debugger's view its flags). The formatter formats it as a kpp
  enum.
- **Open.** The converted game's mask classes (EntityUsageBitMask and six others, a u16 or u32 with
  `static constexpr` masks, about 188 uses for the two entity masks) become `flags` declarations, their uses
  respelt where needed (thread F with C, a game PR); the four sets indexed by an enum (SpriteFlags,
  OtherSpriteOptions, DrawingFlags, TileMaterialDataFlags over SmallBitset) after them.

### 28. Test coverage: kpp's own probes (decided 2026-11-15, collection built)
kovarex, 2026-11-15, on the options report (https://claude.ai/artifact/AaRWhcxoU62emT3c9tAo7Y): "In C++ this
usually means using 3rd party tools, usually not free ones, so this would be great to have it as native feature
of kpp, lets go with this plan." The plan: kpp's codegen writes the probes (not LLVM's source-based coverage,
not SanitizerCoverage), one byte per probe set to 1, conditions' outcomes recorded, shown in the editors.
- **The switch.** `kpp --coverage` (a configuration's `argument("--coverage")` in build.kpp) and the constant
  `config::coverage`. Without it nothing changes: no probe, no table, no runtime file, the IR as before. With it
  kpp inlines no trivial function (an inlined body would count as its caller's), a compile server generates
  the program in full each build (rebuildLLVM declines), and `--sanitize thread` is refused (the probes' stores
  are races to ThreadSanitizer).
- **What is counted.** The functions of the program's own files: not the standard library's, not a C
  header's, not a file kpp adds, not test code (a test's body, a test function or class: what the tests cover
  is the rest). Per function: its entry; each statement, by regions (a run of statements entered only at its
  first: a new one at every block and after every statement with a call, so a statement after a call that
  threw is not counted as run); each condition's true and its false, the condition of an if (its missing else
  is its false: kovarex, "the part of if not handled is also covered"), of a loop, of a ?:, and each operand of
  && and || (an operand never evaluated has neither: kovarex's `if (foo() && bar())`); a switch's missing
  default. Not counted: an assert's condition (true whenever the program is right), a global's initializer, a
  constructor's member initializers, what the compile-time interpreter runs, code a false `when` or `if
  constexpr` dropped (none in the totals). A template's instances and a function's copies count together at
  their places in the source.
- **How.** Each function's probes are a byte array of its own, `@"kpp.cov.<function>"`, and its region map
  a constant beside it, both in the shared declarations; module 0 defines `kpp_coverage_entries`, the table of
  them all, by name (Codegen/CoverageProbes.hpp has the map's format). A probe is one store; a condition's is
  a select of its two bytes and a store. The runtime is one more source file, `<coverage>.kpp`
  (compiler/src/coverage.cpp).
- **Collected.** The test runner writes it after its summary: `--coverage FILE` (- for stdout), else
  kpp-coverage.json. Under `--jobs` each worker sends what a test set, after the test, to the first process,
  which writes it all. A program without the runner writes it at its exit, to KPP_COVERAGE_FILE or
  kpp-coverage.json. One JSON line per file: its hash (64-bit FNV-1a of its bytes with the offset kpp's hashes use,
  1469598103934665603: an editor tells a source changed since the run), `lines` ([line, 1 all ran | 0 none | 2 some]),
  `statements` and `conditions` with their places (line, column, last line, the column after), `defaults`,
  `functions`; then a summary, and a line `coverage: lines 72.7% (8 of 11), conditions 54.5% (6 of 11),
  functions 100.0% (2 of 2)` (a condition's two outcomes and each default counted; never rounded up).
- **Cost on the game** (factorio-in-kpp fdbb5a0b3, a local debug-coverage configuration beside debug, kpp of this
  commit, `factorio-test.exe --jobs 16`, 9,526 tests, two rounds each, the machine not quiet: other threads
  building): debug 79.6 and 74.1 s, debug with `--no-inline` 90.3 and 89.9 s, debug-coverage 121.3 and 121.2 s:
  +55%, of which the inlining kpp gives up is about +17%. The build: kpp 25.2 s against 24.5 s, the link 10.8 s
  against 3.2 s; factorio-test.exe 267 MB against 186 MB (the region maps, as text). The probe reads its byte
  and writes it only when it is 0: a store each time made the same run 270 s (the threads wrote the lines of the
  probes of the code they all run, again and again); the body's first statements share the entry's probe. The
  coverage of the run: lines 58.4% (261,403 of 447,114), conditions 51.9%, functions 65.8% (55,245 of 83,898);
  the file 18 MB, its writing about 2.5 s.
- **The coverage configuration** (kovarex, 2026-11-16, of three ways to run tests with coverage in Visual
  Studio: "1)"): every build.kpp project has a third built-in configuration, coverage, debug's with
  `--coverage` and `--coverage-file` naming the project's kpp-coverage.json (build.md, "Targets and
  configurations"); Visual Studio's extension watches that file in the folder of a .kpp document's build.kpp
  and shows a run's coverage as it is written. `--coverage-file FILE` sets where a run writes it when
  neither the runner's `--coverage` nor KPP_COVERAGE_FILE says.
- **Which tests ran it** (kovarex, 2026-11-16: "per statement, with hovering, show number of tests, and show
  several first tests"; "some configurable limit like 10 first tests"; "there would have to be some smart
  logic so, when things are ran in parallel ... it would be decided which tests stay"). The runner's
  `--coverage-tests N` (10 by default, 0: the run as a whole): each place (a statement, a condition's true and
  its false, a missing default, a function; a template's instances share theirs, so a test counts once) says
  how many tests ran it and the N lowest-numbered of them, a test's number its place in the run's order (the
  one `--list` prints, the same in every process); a first line `{"tests":[...],"limit":N}` names them. The
  probes are read and cleared after each test. Under `--jobs` a worker sends its places after each job and
  the first process adds them up: each test runs in one process, so the counts are exact, and the lowest N
  of every worker's lowest N are the run's lowest N, whichever finished first (spec
  kpp/coverage_tests_per_place_capped). `kpp --coverage-merge` adds the counts and keeps the lowest N by the
  tests' order across the files. Visual Studio's Quick Info: "run by 37 tests, the first 10: ...", a
  condition's "true in ... / false in ...". On the game's tests (kpp branch d8e6a39, factorio-test in coverage,
  `--jobs 16`, 9,529 tests, the machine not quiet): 196 and 207 s per test against 172 and 179 s with
  `--coverage-tests 0`, the file 35 MB against 18 MB.
- **Tools.** `kpp --coverage-merge FILE... -o OUT` adds runs' coverage up (a source of another hash in two
  files is an error: two versions do not merge); `kpp --coverage-export lcov FILE... -o OUT` writes lcov's
  tracefile (FN/FNDA, DA, BRDA: a condition's true and false, "-" never evaluated; a missing default), for
  genhtml and CI services (tests\coverage.ps1).
- **Editors.** Each editor's extension reads the coverage file itself (not through the language server, as the
  report had it: VS Code's test coverage is the extension's to give, and the file is all it needs): VS Code's
  *Run Tests with Coverage* and *kpp: Show a Coverage File* (editors.md, "Coverage"), its own toggle; Visual
  Studio's Tools > kpp > Show Coverage (a check) and Load Coverage File..., colours and a Quick Info that says
  "this condition was never false" (editors.md, "Coverage in Visual Studio"). A source whose hash is not the
  file's is left out. Next: per-test
  attribution (opt-in); the game's `debug-coverage` configuration, its build and run measured.
- Spec: kpp/coverage_statements_conditions_and_missing_default, kpp/coverage_throw_ends_region,
  kpp/coverage_jobs_merges_workers, kpp/coverage_program_writes_at_exit, kpp/coverage_config_constant,
  kpp/coverage_runner_needs_coverage_build, kpp/coverage_with_sanitize_thread_is_error.

### 29. The implicit default constructor stays beside other constructors (decided 2026-11-17, built)
kovarex, 2026-11-17, option A of two (the other: C++'s rule with a clearer error), after removing
ActionData::RemoteViewSurfaceData's `RemoteViewSurfaceData() = default;` and getting codegen's "does not support default
construction": a class's implicit default constructor is not dropped by the other constructors it declares (C++
[class.default.ctor] 1 drops it once any constructor is declared). It is gone only when the class declares a default
constructor of its own (`T()`, or one whose parameters all have default arguments, which replaces it as before) or
deletes it (`T() = delete;`, how a class says it must be built from arguments). It is still deleted by a part that
cannot be default-initialized ([class.default.ctor] 2): a reference or const scalar member without an initializer, a
member or base without a default constructor. It does what the implicit one of a class without constructors does:
zeroes the object, then the bases, the default member initializers and the members' default constructors. The traits
follow (`isConstructible<T>`, `isNothrowDefaultConstructible`, `isTriviallyDefaultConstructible`), as do `T x;`,
`T()`, `T{}`, `new T`, arrays, a member or base a constructor leaves out, and compile-time evaluation. The rule for a
union enum class's creators (8.5, a member of the creator's signature replaces that one) is the same idea.

A class that cannot be default-constructed is the checker's error where it is asked for, naming why: `T x;` (a local,
a global, a static member's definition, an array of T) as `new T` was already (codegen's "does not support default
construction" before). The game builds to byte-identical IR with the rule (factorio and factorio-test, debug, kpp
0.2.1544 with and without it); its one difference is TestMapDeserialiser's static_assert that a typed union whose first
alternative has no default constructor is not default constructible, which deletes TestStruct1's (game PR,
kpp-implicit-default-constructor). Specs: classes/implicit_default_constructor_beside_others,
language/default_initialized_variable_without_default_constructor_is_error; the specs that wanted a class without a
default constructor delete it. docs/differences-from-cpp.md, "A class keeps its implicit default constructor".

### 30. A struct keeps its member-wise construction beside its constructors (decided 2026-11-18, built)
kovarex, 2026-11-18, after a study of the game's hand-written member-wise constructors ("writing these constructors is
pretty dumb", ActionData::OpenTrainsGuiData's `OpenTrainsGuiData(TrainsGuiParameters, PlaySound)` beside its Deserialiser
constructor), option B, for `struct` only ("in class it would be more dangerous, but in struct, this feels alright"):
a struct's aggregate construction is not dropped by the constructors it declares (C++ [dcl.init.aggr] 1.1 makes a class
with any user-declared constructor no aggregate). `S(a, b)`, `S{a, b}`, `S{.b = x}`, `S s = {a, b}`, `return {a, b};`,
`new S(a, b)`, a pack (`emplace_back(a, b)`, a union enum class's creator) and `isConstructible<S, A, B>` fill its
bases and members in order where no constructor it declares takes the arguments. The order of choice:

- A constructor the struct declares that takes the arguments is chosen first, as before (`Scaled(5)` with `Scaled(int)`
  beside two members runs the constructor); an ambiguous choice among them stays the error it was. One with the members'
  own signature therefore replaces the member-wise construction, as a union enum class's member replaces a creator (8.5)
  and a class's own `T()` the implicit default constructor (29).
- A deleted constructor that takes them turns it off for those arguments (`Pos(int, int) = delete;`), unless the
  members take them better, ranked as the constructor of the members' own types the construction stands for: so do
  several declared ones tied for them, where C++ would refuse the call (2026-11-22, kovarex: the game's
  `SelectSlotParameters<T>(id, index)` with `(T, i8) = delete` and `(T, u8) = delete`, both taking (T, u16) by
  narrowing, was ambiguous once its hand-written `(T, ItemStackIndex)` went). Spec
  classes/struct_memberwise_construction_beside_deleted_constructors.
- Positionally, a value for every base and member: beside constructors, fewer values are no member-wise
  construction (an aggregate's members left out take their default initializers; a struct's with constructors are
  left out only by designated names). Without that, a lone value became a conversion: the game's
  `DeserialiserHelper<MapDeserialiser>::load` of a `Pair<OptimizedSignalID, int32>` asked
  `isConstructible<Pair<...>, MapDeserialiser&>`, which was true by OptimizedSignalID's loading constructor alone, and
  built the pair from the deserialiser with its int never loaded (found by comparing the game's IR before and after).
  Since design.md 32 (2026-11-22) a struct's members are also taken by type, the members before the first default
  member initializer of exactly their types: `Payload(1)` of `{int first; int second = 7;}` takes 7 for second, and the
  Pair trap stays closed (a Deserialiser is no OptimizedSignalID).
- Designated names (`S{.b = x}`) are always the members': no constructor takes names, and members left out take their
  default initializers.
- Only `struct` (the keyword: a public value type, its members and bases public, no virtual function, "struct and
  class"). A class keeps C++'s rule, its error saying so: "no constructor of Loaded takes (int32, int32) (its members would
  take them in order, as a struct's do beside its constructors: a class's do not, design.md 30)". A typed union and a
  closure are no struct here.

The study (Claude Doc "Member-wise construction in kpp", wube/Factorio kpp 9d72b4ac): 582 constructors that take every
data member in order and only store them, 356 of them in classes with all data public, no virtual function and no base
(151 structs; the 205 classes of that shape are written `class X { public: ...`), 165 of those beside a loading
constructor. Compared with Swift's memberwise initializer (kept only when no initializer is in the struct's body),
Kotlin's and C#'s primary constructors, Rust's and Zig's struct literals (names required) and D's struct literals
(dropped by any constructor). Reordering a struct's members reorders its positional construction, as it always did for
the game's 894 structs without constructors; designated names avoid it. No new function is made: the construction is
the aggregate's, in the checker, the compile-time interpreter and codegen alike. Specs:
classes/struct_memberwise_construction_beside_constructors, classes/struct_memberwise_construction_errors_is_error.
docs/differences-from-cpp.md, "A struct keeps its member-wise construction beside its constructors".

Found with it: a braced functional cast's designators were dropped at compile time (`constexpr int x = Point{.y = 4}.x;`
was 4, run time 0, for any aggregate), spec expressions/designated_functional_cast_in_constant. Braced construction of a
class with constructors that none takes (`Loaded b{3, 4};`) is still codegen's error, not the checker's, as before.

std::isAggregate (std::is_aggregate_v, 2026-11-29) keeps C++'s answer: a struct with constructors is no aggregate, though
it keeps its member-wise construction, since the code that asks is converted C++, which means C++'s aggregate (Unreal
Engine's TIsImplicitlyConstructible, `!std::is_aggregate_v<T> || sizeof...(ArgTypes) == 0`). Spec library/is_aggregate.
A list naming members given as an argument, an element of braces (Unreal's `FProcess Process{{.Uri = path, .bDetached =
true}, ProcessId}`), converts in overload resolution to an aggregate alone, as in C++ ([over.ics.list] 2, 2026-12-01):
a struct with constructors is none there either, so that converted code chooses the constructor C++ chooses where another
takes an aggregate naming the same members. Given only such a struct, the construction is an error ("no constructor of
Takes takes (<unknown>)" for `Takes t{{.x = 2}};` and `Takes(const Built&)`), where `Built b = {.x = 2};` builds one
member by member. Spec classes/designated_list_converts_only_to_the_aggregate_naming_its_members.

### 31. A struct has an implicit `==` (decided 2026-11-21, built)
kovarex, 2026-11-21, after the study "Default == and <=> for kpp structs" (Claude Doc): "do only == implicit and not with
references or pointers". A struct (the keyword, as design.md 30: no typed union, closure or imported C struct) that
declares no `operator==` compares as if it declared `bool operator==(const S&) const = default;`: its bases, then its
members, in order, each by its own `==` (a scalar's built-in one, a class's own or free one, a struct's implicit one, a
typed union's, an array element by element, floats as IEEE). `a != b` is `!(a == b)` as always. No `<=>` is made: an
order stays opt-in (`= default`), as the game's hand-written `operator<` mostly order by something else, and the
library's synthThreeWay (Pair, Tuple, Optional) would prefer an implicit `<=>` to them.

- None where a base or member, nested structs included, is a pointer (`T*`, a member or function pointer), a reference,
  an owning pointer (`T^`, std::UniquePtr, std::SharedPtr), an anonymous union or struct, or of a type with no `==`.
  Comparing one is an error naming the member: "Node has no operator==: a struct's implicit == leaves it out, as its
  member next is a pointer (design.md 31); declare one to compare it", and a requirement `requires { a == b; }` is not
  met.
- None where the struct declares or inherits an `operator==` of any parameter (deleted ones too; the one a defaulted
  `<=>` implies), nor where it converts implicitly (`implicit operator i32()`): its `a == b` stays the conversion's, as
  before. So nothing that compiled changes meaning: the game's IR (wube/kpp-factorio kpp d75dcfd, factorio and
  factorio-test, debug) is byte-identical before and after.
- Only two of one struct: no other type converts to it for its implicit `==` (a declared one takes conversions).
- It is no function: `S::operator==` names nothing, and the checker (Walker::implicitEquality), the compile-time
  interpreter and codegen (objectsEqual, memberwiseEqual) compare member-wise where they find none declared
  (Impl::implicitEqualityOf decides, from declarations alone). A class's defaulted `==` over a struct member uses it.

The study (wube/Factorio kpp 9e349b852e): 39 of the game's 1,273 structs declared `==`, 22 `= default` and 8 written
member by member, which the implicit one replaces; 5 compare fewer members (caches, counts) and 4 other logic, and keep
theirs. Compared with Go (automatic `==` where every field compares, an error at the use otherwise), D, C# records and
Kotlin data classes (automatic equality), Swift (`Equatable` synthesised on request) and Rust (derive on request); none
makes an order automatic. Specs: kpp/struct_implicit_equality, kpp/struct_implicit_equality_excluded_is_error;
classes/defaulted_equality_defined_as_deleted_is_error's base is now a class. docs/differences-from-cpp.md, "A struct
has an implicit ==".

### 32. Arguments matched by type (decided 2026-11-22, built)
kovarex, 2026-11-22, on the original proposal's "Type based parameter resolution" (`foo(B(3), C(4))` for
`foo(A a = A(1), B b = B(2), C c = C(3))`): "A but without the bytype, it would just work automagically"; "it would be
for any function call". No marker: a call no candidate takes by position is tried by type, so every call C++ accepts
keeps its meaning.

- By position first, as C++. Only where no candidate takes the arguments so, a plain function (no template parameters
  of its own; no pack, C ellipsis or Text parameter) takes them by type: its parameters without a default the first
  arguments in order, and each argument after them the one defaulted parameter of its exact type (cv and references
  aside), else the one parameter it converts to. The parameters left take their defaults, evaluated at the call as
  C++'s. A member of a class template takes them so too, its parameters typed under the class's arguments.
- Never a guess, each an error saying why: an argument two parameters take alike ("Mode fits two of its parameters (b
  and c), so it cannot be matched by type"), a parameter given twice, an argument no parameter takes, and two
  candidates that both take the call by type (ambiguous).
- Functions, member functions and constructors alike (`T(...)`, `T{...}`, a variable's, a member initializer's,
  `new T(...)`, a brace list given to a parameter, through a function pointer too), in a constant too. What a call
  takes `isConstructible` and a requirement answer too; an implicit conversion does not (a one-value construction by
  type would be a new conversion). A call through a function pointer or `std::Function` stays by position: it has no
  defaults.
- Forwarded: a pack's elements go by type too, where the expansion only forwards, moves or names the pack
  (`T(forward<A>(a)...)`: makeUnique, emplace_back, a union enum class's creator), each element evaluated apart
  (PackElementExpr). The forwarding template is still an instance per argument types, as in C++; the function or
  constructor it reaches is one.
- A struct's member-wise construction (design.md 30) too, its members as the parameters: those before the first with a
  default member initializer take the first arguments in order, of exactly their types (no conversion: `S(input)` of
  `struct S { A a; int b = 0; }` with `A(Deserialiser&)` stays no construction, design.md 30's Pair trap), every other
  member the argument of its type or else its initializer, value-initialized without one. Not with a base, a bit-field
  or an unnamed member. kovarex's ActionData::BuildParameters is such a struct, its loadArg constructor template gone.
- Decided once: the walk that types the call rewrites it in the parameters' order (Walker::arrangeByType, on the
  instance's own copy as design.md 24's decisions), with a DefaultArgumentExpr for a default before an argument given;
  codegen and the interpreter see a call by position and evaluate that default as one left out at the end. They never
  match by type themselves (Impl::argumentsByTypeAllowed is the walk's and isConstructible's): a form the walk did not
  rewrite stays their error, never another order.
- The cost: none for a call that compiles today. Only a call no candidate takes by position, which was an error, and a
  probe that answers false (isConstructible, a requirement) try the match: one pass over the arguments against the
  defaulted parameters' types, no instantiation.

Found for the game's ActionData::BuildParameters, whose constructor template took its options in any order by a fold
over `loadArg` overloads: 1,046 calls in about 86 argument-type combinations, each an instance (study 2026-11-22, the
one such pattern in wube/kpp-factorio kpp e66c75eaf3d). Specs: language/arguments_matched_by_type,
language/arguments_matched_by_type_memberwise, language/arguments_matched_by_type_errors_is_error. docs/differences-from-cpp.md, "Arguments matched by type".

### 33. Explicit types (decided 2026-11-22, built)
kovarex, 2026-11-22, after the NamedBool/NamedInt cost study (option C): "the strong keyword variant seems to be most
optimal when it comes to compile time, and also the cleanest"; the word is `explicit` (kovarex, 2026-11-22: "it is
already a keyword" and "it explains better what it is"; it was `strong` that day). `using ItemStackIndex = explicit u16;`
and `using InventoryIndex = explicit u16;` are two types, separate though their underlying type is one, so one is never
passed for the other (the reason SelectSlotParameters had deleted `i8` and `u8` constructors), and
`using PlaySound = explicit bool;` is the built-in NamedBool.

- An explicit type is an enum class of the underlying type with no values of its own (the parser writes an EnumDecl with
  isExplicitType, for `explicit` right after `using X =`): a type of its own for overloads, deduction and `isSame`, its
  underlying type's size, ABI (a register), debug info and constant evaluation, at the cost of one declaration. No
  template instance, no function: the study measured a class template NamedInt at about 0.3 ms of build per type and an
  operator call per use in a debug build.
- Made from a number, and turned back into one, only by a cast (`ItemStackIndex(3)`, `u16(index)`); a literal too, and
  another explicit type of the same underlying type too.
- Arithmetic of its own type: `+ - * / % & | ^` between two of it, unary `- + ~`, `++`, `--` and compound assignment,
  computed as the underlying type, wrapped to it and typed the explicit type; a shift by any integer. `== != < <= > >= <=>`
  with its own type. Any other operand is an error naming both types.
- `explicit bool` has the values False and True, no arithmetic, and is a condition's bool (`if`, `?:`, `!`, `&&`, `||`),
  as a class's explicit operator bool is; `bool(x)` and `PlaySound(b)` convert.
- Its text is its value's, as every type's is through appendTo (design.md 14): the library's appendTo of an enumeration
  writes an explicit type's underlying value, so a piece, `toString`, `<<` and `println` write `9`, an explicit bool `true` or
  `false`; and it has `String str() const`, that text (the parser writes it, `std::toString(this)`). NamedBool's
  `fromBool(b)` is the cast `PlaySound(b)` (kovarex, 2026-11-22), its `str()` this one.
- Inside a class or a function too. Not a template (`template<class T> using X = explicit T;` is an error). Hover shows
  the declaration, "explicit type X". It is still an enum to the library (`isEnum`); `isExplicitType<T>` tells it.
- The game's NamedBool aliases are `explicit bool` (wube/kpp-factorio PR 21), its serialisers and Lua push taking any explicit
  type as its underlying value.
- With members (kovarex, 2026-11-23, the game's SurfaceIndex, whose class kept a space-optimized save of its own:
  "if I had class derived from u32, wouldn't it be almost the same?"): `class SurfaceIndex : explicit u32 { ... };` is
  the explicit type with the members a kpp enum may have (design.md 8.4): constructors (one taking one number stays the
  cast), methods, static functions and constants, types, conversion operators and member operators, `this` the value. All
  public (`public:` may stand there; `private:` and `protected:` are errors), no data member (an error in any enum's body
  since then: one was accepted and dropped, silently), no friend yet (an error: an enum's friends are no hidden friends a
  call finds), no template. Its own members come before the built-in rules: a constructor makes `X(args)`, `X x(args)`
  and a member initializer's `m(args)`; its `operator bool` is a condition's; an implicit conversion operator converts,
  and compares the value with another type as that conversion's value (`index < v.size()`), as a class's would; its
  member operators are found. A cast to the underlying type is always the value (`u32(this)` in its own `operator u32()`
  never calls itself). The built-in arithmetic and comparisons with itself, `++`, its text and `str()` stay. So the
  game's serialiser asks the type (`requires { target.save(output); }`, a constructor taking the deserialiser), and
  SurfaceIndex saves itself space-optimized with no case of its own there. `std::hasConstructor` and
  `std::isConstructible` see an enum's constructors since then (they were false for every enum, so a loader would have
  taken the plain value, silently; the game's RailLayer loader, `input >> this` in its own loading constructor, relied on
  it and recursed). Specs kpp/explicit_type_class, kpp/explicit_type_class_errors_is_error.

Specs: kpp/explicit_type, kpp/explicit_type_overloads, kpp/explicit_bool, kpp/explicit_type_conversions_need_a_cast.
docs/differences-from-cpp.md, "Explicit types".

### 34. A C++ back end: `--via-cpp` (decided 2026-11-23)

Nintendo's releases are built with Nintendo's own C++ compiler (a clang), "and we probably won't make them use kpp
anytime soon" (kovarex, 2026-11-23). Once the game's C++ master stops, a Nintendo build has to come from the kpp
source, so kpp writes C++ for that compiler to build. Three ways were studied; kovarex's choices:

- **C++ source is required.** Nintendo's clang compiling kpp's LLVM IR, which needs no C++ at all, was refused ("No,
  we need to generate C++ code").
- **The C++ is written after the code generator, not from the typed tree** ("Yes, do B. The generated code doesn't
  have to be nice at all, it is just an intermediate build step basically."). At that point every kpp feature is
  lowered already, so the writer translates LLVM's operations and never learns a language feature; a writer from
  the typed tree would be a second code generator, each later feature built twice, the two free to disagree
  silently.

`kpp --via-cpp` writes each module as a C++ translation unit and compiles that (compiler/src/cppwriter.cpp). The
mapping, what keeps the program the same, the exceptions (C++ exceptions carrying kpp's record, the search still
two-phase) and what it does not write are in [cpp-backend.md](cpp-backend.md). The code generator writes the
Itanium model's landing pads for every target under `--via-cpp` (`Target::seh()`), Windows included, so that one
writer serves them all and the Windows specification suite runs through it.

Still to do for a Nintendo build (the study's phase P): the Switch as a target and a platform of the game, whose
code the conversion dropped, and the SDK's C++ API behind C functions.

### 35. The libraries the game uses, on kpp.net (decided 2026-12-03)

kovarex, 2026-12-02: "I want to move into a direction of having the libraries we use to be eventually split, and
published on kpp.net, then, factorio will point to the libraries on kpp.net. I guess that we still want to have
local copies, but aligned with kpp, and with easy way to update them automatically if we need. The main point is to
start to be open to other projects using kpp infrastructure and libraries, basically, we are building not just
compiler, but an ecosystem". His answers to the proposal, and its recommendations he took (2026-12-03):

- **Releases, not repositories:** kpp.net takes released versioned packages; a library may have a repository or
  none ("it shouldn't be a requirement"). The game's converted libraries (ports) start as public repositories of
  kovarex's, one per library (`kovarex/kpp-zlib`); kpp's own stay in `libraries/`.
- **A port's input** is upstream's published release, its archive's SHA-256 pinned, not Factorio's copy; a Wube
  change stays in the game's copy.
- **Versions and names:** upstream's number as three numbers plus a package revision counting conversions of it,
  `zlib 1.3.2#1`. Registry names are identifiers (lowercase letters, digits and `_`), since a name is the
  library's scope qualifier (section 16).
- **A project's copies:** the game keeps a copy of each library in `libraries/` and changes it freely ("people might
  want to change the libraries when they need to, and it shouldn't be a problem"): no check at build time, no fork.
  build.lock records the release a copy came from; `kpp diff` shows the changes, and `kpp update` carries them over
  by a three-way merge.
- **Maintainers publish:** "In the future, libraries will have other maintainers than me, and these will be able to
  push new versions of the libraries into kpp.net". Each name has maintainers, some of them owners; they prove who
  they are with their SSH keys, and kpp.net keeps no passwords and has no sign-in with GitHub (the 2026-10-31
  hosting decision: nothing depends on GitHub). kpp.net is the service built from this design ("kpp.net isn't built
  yet, we are just designing how it should work, and build it based on that"): `registry.cgi`, a kpp CGI program,
  takes signed releases, and the store stays static files.
- **The recipes** that convert the libraries leave the unlicensed `programs/factorio/` for the ports' repositories
  and kpp's `tools/ports/`, under Apache-2.0 WITH LLVM-exception: they hold no game code.
- **A used library's build.kpp may give C include directories** inside its own directory (`cInclude`), for its
  imports and its users'; C libraries in a used library stay an error (section 12's audit).
- **The order:** phase 0 in kpp with a store in a directory, the zlib and minizip pilot, kpp.net's service (a thread
  of its own), the first release on kpp.net with kovarex's OK, then the rest of the game's libraries. Built so far
  (2026-12-03): `kpp publish --store DIR`, builds reading such a store (`--registry DIR`) with build.lock, kpp's
  cache of releases and `--locked`, a project's copies of releases (`kpp vendor`, `kpp diff`, `kpp update` with
  its three-way merge), a library's `cInclude` and licenses.txt; build.md has their forms. And the conversion the
  ports share, `tools/ports/convert.py`: a port's `src/` made again from upstream's files and its recipe, and checked
  against them (tools/ports/README.md).

Details, and the rules it changed: [library-registry.md](library-registry.md), "The libraries the game uses, on
kpp.net"; [build.md](build.md), "build.lock and the copies"; [kppnet/registry/layout.md](../kppnet/registry/layout.md).

### 36. A windowed program's runtime failure shows an error dialog (decided 2026-12-06, built)

kovarex, 2026-12-06, after OpenTTD's Windows game closed on a button without a word: "native windows should make a
native error dialog" (and of Factorio's kpp builds: "somehow the kpp often just closes without any error message").
kpp's runtime ends a program on a failed assert or another of its checks (a switch on an invalid value, an enum index
outside its array, the wrong alternative of a typed union, a function left out of a build with errors) and on an
unhandled exception by writing a report to standard error and calling abort. A Windows program of the GUI subsystem
(`--subsystem windows`) usually has no standard error, and the C runtime's abort ends it by `__fastfail`, which runs
no handler and shows nothing: the program vanished.

- **When:** the program's subsystem is the GUI one (its PE header's Subsystem, 2) and its standard error is no file
  and no pipe: GetStdHandle gives none, or a handle of another kind (a console's, NUL's). A console program, and one
  whose standard error is redirected to a file or read through a pipe, gets the report there alone, as before: the
  test runner, a script or a person's `2> file` reads it.
- **What:** a MessageBoxW: its text the report, the line standard error gets (its UTF-8 as UTF-16), its caption the
  program's file name, an error icon; task modal, topmost and in the foreground, over a full-screen game. user32.dll
  is loaded when a dialog is shown, not before: a program that never shows one does not load it.
- **Then:** the program ends by abort once the dialog is closed, as it did without one (0xC0000409). An unhandled
  exception's dialog comes before the terminate handler (std::set_terminate's), which may end the program itself.
- **Where:** the runtime's shared kpp_failure_dialog (Codegen/Constants.cpp), called by the default kpp_assert_failed,
  by kpp_missing, by kpp_eh_unhandled and, in `--via-cpp`'s Windows build, by kpp_eh_terminate. Other targets' runtime
  is unchanged. A program that defines kpp_assert_failed itself (a test runner, the game's converted hook) replaces
  the default one and its dialog. The C runtime's own assert does the same in a GUI program (_set_error_mode's
  default shows a message box).

The snippet kpp/subsystem_windows_failure_shows_an_error_dialog starts itself five times as a child that fails and
reads what each child shows.

### 37. A debug build compiles identical instances once (decided 2026-12-07, built)

A template's instances over types laid out alike often have the same machine code (`std::Vector<Meters>::push_back`
and `std::Vector<Seconds>::push_back`, a `std::UniquePtr`'s destructor for every class): about a quarter of the game's
functions. kovarex, 2026-12-07, to "Fold identical instances of the same template in debug builds?": "Yes, fold
them".

- **What folds:** an instance's own definition (not a function the program writes) whose code is another's once
  the names it uses are known: its body and its lines alike, the struct types it names by their layouts, the
  instances it calls by what they fold to (one that calls itself through others keeps its own code). Its
  debug information's lines and scopes are part of what must be the same, its names and types are not.
- **What never folds:** an instance whose address any text takes (a call through it aside: a vtable's entry, a
  function pointer, its own address), since C++ gives each function an address of its own; an optimized build,
  whose instances are each optimized on their own (Windows' link folds identical code there, `/OPT:ICF`); a release
  build not optimized, whose short definitions are placed in modules of their own; a build of one module; a coverage
  build; `--via-cpp`.
- **How:** of each set of instances that are the same, the first by its name's hash (then its name) is kept: the
  others are left out of their modules, which declare them where they call them, and the kept one's module
  defines each as an alias of it (`@other = alias i8, ptr @kept`), so the objects have every name and the link
  does nothing new. A compile server's build folds again after each edit, from what the last fold found: it keys
  again only the instances emitted since, those that call them and those that name a type whose layout changed, and
  sets again the sets they leave or join; a module's piece whose instances left out or aliases changed is assembled again,
  and a build is what one from scratch gives (`--verify-incremental`; `KPP_CHECK_FOLD=1` in the server's environment
  folds each build from scratch too and reports a difference).
- **In the debugger** a call into an instance left out shows the kept one: its name and its types, at the same
  lines. `--no-fold` compiles every instance, for a session that needs each by its own name.

Code: compiler/src/Codegen/FoldInstances.cpp (codegen::foldInstances), the module texts in Emitter::moduleText.

## Code packages (proposed 2026-10-27, decided 2026-11-04)

**Decided** (kovarex, 2026-11-04): a directory is a package, named after the directory; an optional
README.md documents it; package names never appear in code. Changed from the proposal: no
`package.kpp` and no display name other than the directory's, and the description is the README's
first paragraph. Rollout: first `kpp --packages` and the language server's package tree and symbol
search with the package path; `packageof(T)` and the standard library's split into directories
after kovarex has seen the tree on the game.

**Goal.** A big codebase needs a structure above the class, so that a reader can find
`Vector` by walking *Standard Library > Containers > Vector*, or find the inserter code in
Factorio by walking *Factorio > Entity > Inserter*, without knowing the name in advance and
without understanding the rest of the program first. The IDE is the main consumer: the tree is
how a newcomer explores the code and how anyone finds a class they do not remember by heart.

**The rule that makes it different: a package is not a namespace.** Package names never appear
in code. Every type and function is referred to by its plain name from anywhere (`Vector<int>`,
never `std::Container::Vector<int>` and never `Container.Vector<int>`), and there is no
`using namespace`, `import` or `use` that changes what a name means in a file. A snippet copied
from one file to another, from a test into the program, or from documentation into a chat means
the same thing everywhere, which is section 2's "every project symbol is visible everywhere"
extended to the library.

### Declaring the hierarchy
- **A directory is a package.** The source roots given to the compiler (the program's
  directory, `stdlib/`, each library) are the top-level packages; every subdirectory below them
  is a child package. A file belongs to the package of the directory it is in. There is no
  per-file `package` statement: the directory is the single source of truth, so the tree cannot
  drift from the files, and moving a class to another package is moving its file.
- **The package's name is its directory's name**, always: there is no other display name.
- **An optional `README.md` in the directory documents the package** (kovarex, 2026-11-04: an md
  file, "so there can be more thorough document about the workings of the package"). Its first
  paragraph is the short description tools show (the tree's hover, `kpp --packages`); the rest
  is free documentation. Pictures and diagrams sit in the same directory, next to the README, and
  are linked by their bare file name (`![belts](belts.png)`); Mermaid blocks are fine for text
  diagrams. The compiler reads only `.kpp` files, so none of these affect compilation.
  ```
  stdlib/containers/README.md
  # containers

  Owning sequences and maps: Vector, HashMap, HashSet, UniqueArray.

  ![how a HashMap's slots are laid out](hashmap.svg)
  ```
- Siblings are listed alphabetically.
- C++ `namespace` stays what it is (an ordinary qualifying scope), for the code that wants
  qualification on purpose: Factorio's `agui::`, `ActionData::` and the `config::` constants.
  Packages and namespaces are independent: a namespace may span packages and a package may hold
  several namespaces.

### One global scope, so clashes are errors
- All top-level names of all packages, the standard library and C imports included, are in one
  scope. Two declarations of the same name in different packages are a compile error that names
  both packages and both locations:
  `error: 'Pair' is declared in Program > Tests (tests/pair.kpp:3) and in Standard Library >
  Utility (stdlib/core/Utility.kpp:12); top-level names are global, rename one of them`.
  Overloads of a function are not a clash (they are one name, as in C++), and neither are two
  files' `private` names (section 15), which are local to their file.
- Checked between the program's own files too: two files declaring one name, or a variable and a
  function of one name, are the same error, at the later file (they were silently one entity: two
  files' `int total` were one variable). Two declarations that are one entity are no clash: one
  type named twice (`typedef struct Cell {...} Cell;`, an alias written in two files), one constant
  written alike in two files with no other name in it (`const auto M_1_2_PI = 0.159...;`, a macro of
  the game's and one of Lua's), a variable template's partial specialisation.
- A name local to its file in C++ is the program's in kpp unless it is written `private` (section 15): a
  name in an unnamed namespace that another declaration also claims (another file's, or the standard library's
  `empty`) is an error, "a name local to its file in C++ (static, or in an unnamed namespace) is the program's in
  kpp: write private for a name of its file (design.md 15), or rename one of them" (until 2026-12-06 "... is not
  supported yet", from before `private`; a top-level `static` is the parser's error since then, section 15). A
  build with a clash generates no code: lookup takes the name as one of the two, and what codegen made of that was
  only the clash's echo.
- This settles the open question "Library names and program names share one global scope" with
  the "distinct names" option, made into a rule the compiler checks instead of a convention. It
  also replaces the `kpp::` namespace floated in the Speed-test prototype thread: that one needs
  an implicit or explicit `using namespace kpp;` to keep `Vector` unqualified, which is exactly
  the context dependency this design avoids. The standard library becomes the top-level package
  *Standard Library*, not a namespace.
- The cost: the standard library takes its names from every program, so it should claim few and
  specific ones (`Pair` is a fair claim; `Node`, `Item` or `Data` are not), and two third-party
  libraries that both define `Logger` cannot be used together until one is renamed (or its
  author puts it in a namespace). That is the price of context-free names, and for a
  whole-program compiler with its own library it is small: Factorio's 3,872 headers contain only
  one file name twice (`MigrationHelpers.hpp`), so a codebase of that size already lives in one
  flat scope by habit.
- A later option if helpers clash too often: `internal` declarations, visible only inside their
  package and its children and exempt from the global clash check. Not proposed now.

### Tools and the IDE
- **The package tree view** is the persistent compiler's model shown as a tree: package, then
  its files, then the types and free functions each declares, with the package description on
  hover. This is how one explores an unknown codebase: open *Factorio*, see *Entity*, *Train*,
  *Gui*, *Logistics*..., open *Train*, see the classes.
- **Go to symbol** searches the one global scope, so a name is always one hit; the result shows
  its package path (`Inserter: Factorio > Entity`), and typing a package path narrows the search
  (`entity ins` finds `Inserter`). Hover and breadcrumbs show the path of the symbol under the
  cursor.
- **Moving between packages** is a file move; since names are global, no reference anywhere
  changes. A rename of a class is the only refactor that touches its users.
- `kpp --packages` prints the tree with the declarations in each package (for the command line
  and for scripts), and diagnostics name the package along with the file.
  - Done 2026-11-04 (step 1, the language server's tree and search to follow): the build's front
    end, then one line per package, its path from its root (the standard library's directory, a
    library's name, the program's directory), a `: ` and its README's first paragraph when it has
    one; under it each file with the names it declares at its top level, by kind:
    ```
    shop/orders: Orders and their lines.
      Order.kpp: types Order, OrderState, OrderId; functions orderCount; variables maxOrders
    ```
    An out-of-line member's definition is its class's, and a name declared twice (overloads) is
    listed once. A directory with no files of its own but packages under it is listed too.
    compiler/tests/packages.ps1 checks it (run_tests).
- Reflection (step 2): `packageof(T)` gives a constant descriptor (`name`, `description`,
  `parent`), so for example the test runner can run all tests of one package (`--filter
  "Factorio > Train"`).
- Cost to the compiler: the package is a field of the file, found once when the file list is
  built. Name lookup does not look at it, so it changes nothing in the front-end numbers.

### Packages for the converted Factorio and the standard library
- The converter keeps the source directory layout, so Factorio's own directories become its
  packages with no extra input: `src/Entity/Inserter.cpp` goes to *Factorio > Entity*, the 66
  directories under `src/` (AI, Belt, Blueprint, CircuitNetwork, Entity, Gui, Train...) are the
  second level, and the 340 files directly in `src/` are in *Factorio* itself until someone
  sorts them. CommonUtil and Agui are top-level packages of their own. The converter writes a
  README.md only when it has a description to give. Factorio's namespaces (`agui`,
  `ActionData`, `MTL`...) stay namespaces, because the code refers to them qualified.
- `stdlib/core` (23 files) would split into directories (step 2): *Containers* (Vector, HashMap,
  HashSet, UniqueArray, InitializerList), *Text* (String, StringView, WString, Format),
  *Memory* (Memory, UniquePtr, SharedPtr), *Functional* (Function, Algorithm, Hash, Utility,
  Optional), *Math*, *Threads* (Thread, Time) and *Language* (TypeInfo, Location). The move
  changes no code, since no name changes.

### Compared with C++ namespaces and Java packages

| | C++ nested namespaces | Java packages | kpp code packages |
|---|---|---|---|
| Part of a name | yes, `std::chrono::seconds` | yes, `java.util.List` | no, only `Vector` |
| Needs context to use a short name | `using namespace` / `using` | `import` per file | never |
| Same name in two places | allowed, disambiguated by qualification | allowed, disambiguated by import | compile error |
| Declared by | `namespace x { }` blocks, anywhere | `package a.b;` in each file, must match the directory | the directory, plus an optional README.md |
| What it is for | avoiding clashes, ADL | avoiding clashes, access control (package-private) | browsing and navigation only |
| A snippet means the same in any file | no (depends on usings and the enclosing namespace) | no (depends on imports) | yes |

C++ namespaces and Java packages solve name clashes by making names longer and then let each
file shorten them again, so the meaning of a short name depends on the file it is in. kpp
packages keep the hierarchy those systems give for browsing and drop the part that makes names
contextual; clashes are prevented by the compiler refusing them instead.

## struct and class (decided 2026-11-01: option 3, with friend)

**Decided** (kovarex, 2026-11-01): option 3, two keywords with a checked meaning ("I like 3, so we
keep struct and class, and just means more than before"), and `friend` stays ("for now lets keep
friend"). A struct deriving from a polymorphic class is no value type: it must be a class. Order:
the struct rule first (the converter turns the 31 game and test structs into classes), then access
checks as warnings over the converted game, errors once it is clean; the converter keeps the
game's 438 friend declarations. The analysis follows.

**As built (thread A, 2026-11-02): the struct rule, the default since the converter writes the game's
breaking structs as classes (C's 3e46a07c; `kpp --struct-rule` is accepted and changes nothing).** The parser records a `private:` or `protected:`
section in a struct ("a struct's members are all public"), a private or protected base ("a struct's
bases are all public") and a virtual function, pure function, override or virtual destructor ("a
struct has no virtual functions"); the resolver adds a struct deriving from a polymorphic class
directly or through a base ("struct Label derives from Widget, a polymorphic class"), each "(a struct
is a public value type, design.md "struct and class"): make it a class". They are errors
(`--access-warnings` warns of them too); a conversion's resolve of the C++ does not check them. Imported C structs,
unions and typed unions are exempt. Constructors, a destructor, methods, operators, static members,
nested types, a `public:` label, friend declarations and public bases that are not polymorphic stay
allowed, in templates and local structs too. The converted game breaks it 37 times (31 in src, 6 in
its tests: 26 + 5 sections, 1 + 1 virtual functions, 4 polymorphic bases); the standard library's
ExceptionHolderBase, ExceptionHolder, OutStream and OutFileStream are classes now. With the rule the
default, the 40 spec snippets and 8 of run_tests' programs that had such structs write them as classes
(`class X { public: ...`, their bases public); the rule's question (does a base declare a virtual
function) reads the member lists unrecorded, so that a layout edit of a class stays incremental. Specs classes/struct_private_member_is_error,
struct_virtual_function_is_error, struct_base_not_public_is_error,
struct_deriving_from_polymorphic_class_is_error and struct_is_a_public_value_type. Friend
declarations of classes and functions work (classes/friends, friend_declarations).

**isStruct (kovarex, 2026-11-18, for a generic save by inspection only of structs).** `std::isStruct<T>` is
true for a class declared `struct` (through const and a reference, a class template's instance, an
imported C struct), false for a `class`, a union, a typed union, a lambda's closure and a type that is
no class; not a constant for a class without a definition. With the rule, a struct's members can all
be read from outside it and it has no virtual function, so `for constexpr (auto m : members(T))`
over it reaches everything it holds. Spec kpp/is_struct_trait.

**isInstanceOf (kovarex, 2026-11-19, for the game's serialiser: one `if constexpr` chain in its save and load instead of
34 loadValue and 26 saveValue overloads matched by template, whose order beside the chain let a new struct case take
std::Array before its own overload).** `std::isInstanceOf<T, Template>` is true when T, through const and a reference, is
an instance of the class template Template, written without arguments (`std::isInstanceOf<T, std::Vector>`) or a
template template parameter bound to one. An instance of a partial or explicit specialization is the primary
template's, as the deduction of a template template parameter takes it; a template of several parameters, a pack or a
constant parameter counts the same. False for another template's instance, a class that is no instance and a type that
is no class; not a constant (an error where a constant is needed) when the second argument is no class template. A
compiler trait beside isStruct (TypeOfAst.cpp traitValue; traitArgs reads its second argument as the template, as a
template template argument is read). C++ has none (std::is_specialization_of is a proposal). Spec
kpp/is_instance_of_trait.

**hasConstructor (kovarex, 2026-11-20, for the game's loader: "So hasConstructor would be kpp feature, the rest factorio
logic?").** `std::hasConstructor<T, Args...>` is true when a constructor class T declares, or inherits by `using`, takes
Args (through const and a reference on T; a deleted one never), chosen among them as isConstructible chooses. Not T's
implicit default, copy or move constructor, a struct's member-wise construction, an aggregate's, nor an argument whose
class converts to T, all of which isConstructible counts; false for a type that is no class, not a constant for a
class without a definition. The game's DeserialiserHelper asks it: a struct's own `(Deserialiser&)` constructor loads
it, else it is default-constructed and loaded field by field, though the Deserialiser's struct conversion
(`targetData(input)`) makes every struct constructible from one. A compiler trait beside isStruct. Spec
kpp/has_constructor_trait.

**As converted (thread C, 2026-11-02).** The converter writes the C++'s rule-breaking structs as
classes: `class`, then `public:` first so that the members keep their access, and `public` before
each base written without an access (a class's bases start private). The breaks are A's (a private
or protected member, a base that is not public, a virtual function, a polymorphic base, followed
across files), local structs in function bodies included. The game and its tests: 37 (31 with a
private or protected member, 4 with a polymorphic base, 2 with a virtual function), 9 bases written
public; `kpp --struct-rule` passes over the converted game and tests. The converter keeps the game's
409 friend declarations (it removed them all before) and its 32 hidden friends as written (it made
21 of them member operators and moved 11 to namespace scope before; A's b4239284 finds them through a
nested enum and makes them for a class nested in a class template: NotificationData's `Flags
operator|`, RectangleUnionLogic<P>::IntervalPoint's operator<). The access warnings over the converted
game went from 2,071 to 2, both LuaBinder naming LuaDebugAdapter's private luaIndex in a requires (a
silent difference from C++, spec classes/requires_expression_checks_access, D's).

**Hidden friends (thread A, 2026-11-02), as C++ has them.** A friend function defined in its class
is a function of the class's namespace that no ordinary lookup finds: only argument-dependent lookup,
through an argument of the class, of a class deriving from it, of an instance with it as a
template argument, of an enumeration or a class nested in it (C++'s associated classes: NotificationData's
`Flags operator|` for its nested `enum class Flags`). It takes no object (the compiler treats it as a static member: its body names the
class's private and static members and member types). Names and operators alike, unary ones
included; the candidates join the namespaces' functions of the name in one overload set. A class
template's friend is its instance's, one function per instance, and so is the friend of a class nested
in one (`RectangleUnionLogic<P>::IntervalPoint`'s operator<); the friends of two instances of one
template that a call's arguments reach are two functions each, ranked each with its instance's
arguments, and the call runs the instance chosen, as C++ has it (OpenTTD's StrongType::Typedef, whose
bases Compatible<i32>::mixin and Compatible<i64>::mixin each declare `operator==(const TType&,
TCompatibleType)`; until 2026-12-01 such a call was an error, "not supported in one call"). The checker
records the instance on a call (CallExpr::calleeClass), as it does for the functions using-declarations
bring from two instances of one template (`using Base<Ts>::size...;`); for an operator, code generation
ranks the instances declaring its friend again (GlobalScope::hiddenFriendClass). A defaulted friend
comparison (`friend bool operator==(const C&, const C&) = default;`, `<=>` too) is the defaulted member
comparison. Specs classes/hidden_friend_functions, hidden_friend_lookup,
hidden_friend_without_class_argument_is_error, hidden_friends_of_two_instances_is_error,
hidden_friends_of_two_instances_of_one_template, defaulted_friend_comparison, hidden_friend_of_nested_enum,
hidden_friend_in_nested_class_of_template; templates/using_declarations_of_two_instances_of_one_template;
expressions/free_unary_operator (a free unary operator was not emitted before, namespace ones included).

**The question** (kovarex): why are the standard library's types structs (`struct String`), and
what do two keywords buy when the only difference is that a struct starts public? He uses
`struct` as a hint to the reader that a type is small, mostly data, and `class` for a real object.

**Today** the two differ only as in C++: a class's members and bases start private, a struct's
public. kpp records access but checks it nowhere (its one use is class argument deduction's
aggregate test), so today the keywords mean the same thing. The library is written with
`struct` because all its members were public anyway and `public:` would have been noise. Nobody
decided that.

**What the code does** (`python compiler/bench/struct_survey.py`, a regex survey, right in
proportion):

| | struct | class |
|---|---|---|
| The game's C++ (src, CommonUtil, Agui) | 982, median 3 members: 70% plain data (no constructor, access section or virtual), 29% with a constructor, 3% with a private or protected section, 1% with virtual functions | 5,115, median 9 members: 45% with virtual functions, 50% with public members only |
| The standard library | 231 (String, Vector, Map, HashMap, Optional, UniquePtr, FunctionImpl...): none with a private section | none |

kovarex's convention holds in the game. 96% of its structs are public data, at most with
constructors and methods. The 35 exceptions (`struct_survey.py --offenders`) are 26 with a
private or protected section (VulkanImpl, Filesystem's Path, InputState's KeyState...) and 9 with
virtual functions (DebugTools' value structs, AsyncScenarioSaver's Observer). The library breaks
the convention: its containers are objects with invariants, written as public structs.

**Options.**
1. *C++'s rule, as now.* Costs nothing. Without access checks it is no rule at all, and with them
   the keyword still says nothing about what a type is.
2. *One keyword.* Saves one choice per type. It loses the hint kovarex reads, rewrites 1,000 (or
   5,000) of the game's definitions, and gains nothing at compile time.
3. *Two keywords with a checked meaning (recommended).* `struct` is a public value type: every
   member and base is public, and a `private:` or `protected:` section or a virtual function is
   an error ("a struct has only public members and no virtual functions: make X a class").
   Constructors, a destructor, methods and operators are fine. A struct without constructors is
   initialised member by member from a brace list, an aggregate as now. `class` is everything
   else, its members private until a `public:`. For `class` to mean something, access is checked
   too, private and protected with `friend` as in C++. That is separate work in the resolver:
   member lookup must know whose code it types and the friends, 442 `friend` declarations in the
   game.

**What option 3 costs.**
- The converter turns the game's 35 rule-breaking structs into classes, mechanically, with
  `public:` first.
- The library's types with invariants become classes with their state private, about 40 of them
  (String, Vector, Map, HashMap, Set, Deque, Optional, UniquePtr, Function and the like). Traits,
  tags, Pair, Tuple and the iterators stay structs.
- Declarations imported from C headers are structs of public data already.
- Access checks run as warnings over the converted game first, to find what the conversion must
  keep (tests reaching into the classes they test, for instance), and become errors once it is
  clean.
- The struct rule can come first: it is one check in the parser, and the game breaks it in 35
  places.

**Measured with the checker (2026-10-30).** `kpp --access-warnings` runs option 3's rules as
warnings only (off by default, no other change: the game's IR is the same byte for byte; on, it
adds 0.06 s to the 1.4 s resolve of the converted game and its tests). It reports every use of a
private or protected member outside its class and the classes around the use, the classes derived
from it (protected) and its friends, and every struct with a private or protected member, a base
that is not public or a virtual function. Constructors were not checked then: the checker does not
choose them, codegen does (step 2 below). Run over the converted game with its tests (scratch conversion of
165b365) and, during a conversion, over the C++ it reads, whose friends are still declared:
- *Structs.* The game has 1,016 structs and 5,220 classes; 26 structs would become classes, all
  for a private or protected member (VulkanImpl, Filesystem's Path, InputState's KeyState,
  ControllerButtonState and ControllerAxisState, the Backup of UndoItemStack and UndoRedoStack,
  RailPlanFinder's SearchData and SupportTracker, ValueToWidget, the GUI helpers...). None has a
  base that is not public or a virtual function of its own; 3 are polymorphic through a base only,
  which the rule as written lets through (a decision: a struct deriving from a polymorphic class
  is no value type either). The tests add 57 structs and 5 to change (their 17,131 classes are
  UnitTest++'s, one per test). The standard library's 231 structs (no class) have no private
  section; 4 would become classes for a virtual function: ExceptionHolderBase, ExceptionHolder,
  OutStream and OutFileStream.
- *Friends.* In the C++, 1,501 uses in 177 classes are legal only through a friend declaration:
  250 of the 438 are used, as 259 relationships, all but 2 uses through a friend class. They are
  implementation partners: EnergyStorage's members named by ElectricSubNetwork 97 times,
  LogisticCell's by LogisticNetwork 53, TargeterBase's by Targeters 49, EditorController's by
  GunLogic 47, LinkedContainer's by LinkedInventory 39, IntrusiveList's Hook by its List 32,
  MinHeap's items by the heap 24. The converter removes every friend declaration today ("kpp has
  no friends"), so the converted program has 1,808 uses that `class` access checks would reject:
  - 1,802 that a removed friend declaration allows: 1,765 through friend classes and 7 friend
    functions in the game, 23 in the tests, which reach the privates of what they test only
    through `friend class` declarations, and 7 the converter's `Map` -> `GameMap` rename hides
    from the comparison (HeuristicCrcGenerator, StopLock);
  - 2 converter artifacts: Optional's hidden friend operators, moved out to namespace scope;
  - 4 gaps of the checker (a protected member through a friend of the class it is named in).
  Over the C++ itself, which compiles, the checker flags 93 uses: 86 are one call the C++ input
  resolves to the wrong overload (Style::propertyStatus given a member pointer; the converted code
  resolves it right), 7 protected corner cases.
- *What option 3 would make the converter rewrite:* the 31 structs (game and tests) as classes
  with `public:` first; the library's 4 structs with virtual functions; and the friends. With
  `friend` in kpp (friend classes; friend functions are used twice) the converter keeps the 438
  declarations as written and the program checks clean but for the 2 operators, which become
  members. Without it, each of the 259 relationships becomes something else (public members, an
  accessor, the partner nested in the class), in 177 classes, by hand.

**Access warnings, step 1 (thread A, 2026-11-02).** Run again over the conversion of C:\Factorio
4c178a5b915 (factorio-in-kpp e4cfd9ba, `kpp factorio-test --check --access-warnings`): 2,071 uses
(2,048 game, 23 tests; 1,866 private, 205 protected) in a program with 0 friend declarations,
since the converter still removes all of them (409). Over the C++ it reads, friends declared: 1,551
uses that 260 of its 441 friend declarations allow, and 94 warnings, all quirks of reading the C++
(none in the converted code): 86 the Style::propertyStatus overload above, 3 computeConstant named
as an overload set, 1 a UnitTest++ macro's function name, Direction::rotate and
PaintEvent::graphicsContext. Two checker gaps fixed: a protected member named through a class
whose operator-> gives it (`handle->forceID` with a Targeter<Character>, in a friend of Character),
and a class template deriving from its parameter naming the base's protected members in an
instance (DragPaneWidget, agui::Layout's); specs classes/protected_member_through_friend_of_naming_class,
protected_member_in_instance_with_parameter_base. Next: the converter keeps the friend declarations
(and, with hidden friends in kpp, Optional's operators as written), then the count over the
converted code is what is left to decide.

**Access warnings, step 2: constructors (thread A, 2026-11-02).** The checker does not choose
constructors, codegen does, so codegen checks each one it calls (`callFunction`, through
GlobalScope::checkConstructorAccess) in the code it emits it for: direct initialization, default
construction, `new`, a base or member initializer. A class's implicit construction emitted where its
object is made calls its bases' and members' constructors as the class (a protected base constructor
is the derived class's to call). A copy or move through a user copy constructor is not checked (codegen
emits those apart). Over the same conversion: 2,169 uses (98 constructors more: EditorAction's private
constructors in EditorActionTestCreator 81 times, HeatBuffer's, UnitGroup's in Commander, EnumItems'
iterator's...), each one a friend of the C++ the converter removes; none less. Spec
classes/constructor_access_warnings.

**Access checks, step 3: errors (thread A, 2026-11-02, as decided: errors once the converted game is
clean).** With the converter keeping the game's 409 friend declarations and its hidden friends as
written (C), `--access-warnings` over the game, its tests and its C libraries reports 0 uses (2,161
that 319 of the friend declarations allow). So a use of a private or protected member its code may
not name is an error by default: in a function's or variable's walk a checker error of that walk (a
compile server's walk again takes it back when it is fixed), a constructor's from codegen as its error
in the function emitting the call (its emission again takes it back). `--access-warnings` still adds
the notes of the uses friends allow and the counts. A conversion's resolve of the C++ does not check
(its friends, and the quirks of reading C++ above). Specs classes/access_violation_is_error and
constructor_access_warnings (now errors); the access test of run_tests prints them as errors.

**Bases that are not public, in requirements (2026-11-29, Unreal's CompactBinaryTest).** A requirement
(a requires-expression, so a concept and std::isAssignable, and an expression a template's signature
tests in a decltype) converts an object, reference or pointer of a derived class to its base, and names a
member of a base through the derived class, only where that base is accessible ([class.access.base] 4
to 6), else it is invalid and the requirement false, as C++ answers: through a protected base,
`std::isAssignable<FCbFieldView, const FCbObjectView&>`, `take(derived)` of a `const Base&` and
`derived.x` of Base's public x were true until then (silent wrong answers of traits the code branches
on). Accessible: through a public path (publicBaseOf); from a member or friend of the derived class, of
a class between it and the base or of a class deriving from one of them, taken as accessible without
following the accesses along the path; a member the derived class makes public by a using-declaration.
A class's assignment that a requirement's probe did not record is its class's own operator= where every
one it declares takes its class alone (an implicit one too). Plain code still accepts such a conversion
or member use (accepting what C++ refuses, as before): checking it there is a front-end change over the
whole game, left for a thread that can convert it. Spec classes/requirement_reaches_a_base_only_where_it_is_accessible.

**An operator's function, and the traits' constructors and assignments (2026-12-01).** An operator whose walk
chose a function (`a = b` of a class's operator=, `a < b`, `-a`) names that function, its access checked as a named
member's, through its left operand's class ([over.match.oper], [class.access] 4): in plain code a use its code may not
name is an error ("Locked::operator= is private, named in the function main"), in a requirement it leaves the requirement
unmet. A requirement's probe under an instance's arguments records no operator's call on its nodes, so it keeps the
functions it chose aside for the check (Impl::ProbedOperatorCalls). The library's traits answer as if asked from a
context unrelated to the class ([meta.unary.prop] 9), inside the class too: isConstructible is false where the
constructor overload resolution chooses is private or protected, isCopyAssignable, isMoveAssignable and their Nothrow
and Trivially forms where the operator= is (assignableFromSelf itself, which the evaluator and triviallyCopyable ask,
still takes the class's own whatever its access). Until then none of it was checked: `a = b` of a private operator=
compiled, and isAssignable, isCopyAssignable and isConstructible of such a class were true, an if constexpr on them
taking the branch C++ does not (silent wrong answers). Specs classes/private_operator_or_constructor_satisfies_no_trait,
classes/private_operator_called_outside_its_class_is_error.

**An object's operator[] and operator(), conversions, using-declarations between (2026-12-01).** A subscript or a
call of an object of a class (`box[1]`, `box(2)`) names the operator[] or operator() its walk chose, recorded on the
node (IndexExpr::callee, CallExpr::callOperator; a requirement's probe keeps it aside, as an operator's), its access
checked as an operator's ([over.sub], [over.call]): an error in plain code, in a template's instance too, an unmet
requirement, and in a requirement the base it is reached through must be accessible as for a named member (an
operator's function too, the probe's included). std::isInvocable is false where the chosen operator() is private or
protected or reached through a base that is not public, isConvertible where the conversion's function, a converting
constructor or a conversion operator, is private or protected ([meta.rel] 5). A using-declaration in a class between
the naming class and the member's (`class C : public M`, M's `public: using B::get;` of B's protected get) makes the
member public in that class, and so named through it, where only the naming class's own was seen (`c.get()` was "B::get
is protected", valid C++ an error), and a using-declaration of an operator (`public: using Base::operator[];`) is seen,
where none was (the name part of an operator has no symbol of its own: functionSymbol); reachesMember follows the path to
such a class as to the member's. Until then a private operator[] or operator() was called from anywhere, and a concept
requiring `t[0]` or `t(0)` of one, isInvocable and isConvertible of a private one were true, an if constexpr or a
constrained overload on them taking what C++ does not take (the template subscripting Box's private operator[]; silent
wrong answers). Not checked yet: a conversion operator or converting constructor an implicit conversion calls in plain
code (`i32 n = narrowing;` of a private one compiles), and a comparison C++ rewrites there (`a != b` as `!(a == b)` of a
private operator==; a requirement's are checked since, below). Specs
classes/private_subscript_call_or_conversion_satisfies_no_trait,
classes/private_subscript_or_call_operator_used_outside_its_class_is_error.

**The traits' conversions through bases and conversion functions (2026-12-01).** The traits that convert a value
(std::isConstructible of a reference, std::isInvocable's arguments and a member function pointer's object,
std::isInvocableR's result) take a derived class's reference or pointer to a base only through public bases, and a
user-defined conversion only by a public converting constructor or conversion operator, as isConvertible does
(convertsFromAnywhere; [meta.rel] 5, [meta.unary.prop] 9); a requirement's built-in assignment of a pointer
(std::isAssignable<Base*&, Hidden*>) converts a derived class's pointer through an accessible base alone. Until then they
asked conversionRank, which looks at no access: isInvocable<void (*)(Base*), Hidden*> of a private base,
isInvocable<void (*)(i32), Narrowing> of a private conversion operator and isInvocableR<Base*, Hidden* (*)()> were true,
an if constexpr on them taking the branch C++ does not (silent wrong answers). Spec
classes/conversion_through_a_private_base_or_private_conversion_satisfies_no_trait.

**A requirement's conversion functions and rewritten comparisons (2026-12-01).** A requirement that converts a value by
a user-defined conversion (an argument to its parameter, an operand to its operator's, the right side of an assignment)
checks the function the conversion calls, a converting constructor or a conversion operator, as a named member: the
requirement is unmet where the code the requires-expression is in may not call it, or reaches a base's conversion
operator through a base it may not (convertsOnlyAccessibly, userConversionFunction; [class.access] 4). A comparison C++
rewrites (`a != b` as `!(a == b)`, `a > b` as `(a <=> b) > 0`, `3 == id` as `id == 3`, `a == b` through the == a
defaulted <=> implies, which has that <=>'s access, [class.compare.default] 4) names the operator== or operator<=> it
calls through, as an operator's function, named through the right operand's class where reversed: the requirement's probe
keeps it (Walker::rewrittenChosen, into Impl::ProbedOperatorCalls), no walk recording it on the node, which codegen and
the debugger's views read as before (only which way it takes the operands is recorded, BinaryExpr::rewrittenReversed:
the next paragraph). Until then a requirement giving a Narrowing to an i32 parameter through its private
`implicit operator i32()`, an i32 to a Sealed one through its private `implicit Sealed(i32)`, a Hidden to an i32 one
through a private base's public conversion operator, or comparing through a private operator== or operator<=> by a
rewrite was met, an if constexpr or a constrained overload on it taking what C++ does not take (a function template
converting a Narrowing through its private conversion operator; silent wrong answers). Plain code still accepts both, as
it does a derived-to-base conversion through a private base (above). Not checked yet in a requirement either: the
conversion a cast, a braced construction, a condition or a built-in operator's operand makes (`static_cast<i32>(t)`,
`Sealed{t}`, `!t`, `t + 1` through a private conversion operator or constructor are met), and the object [class.protected]
requires of a protected member named in a member or friend of a derived class (`t.get()` of Base's protected get on a
Base, in a member of a class derived from Base, is met, and compiles in plain code; C++ requires an object of the derived
class). Spec classes/private_conversion_or_rewritten_comparison_leaves_a_requirement_unmet.

**A comparison's operators and its rewritten candidates, ranked together (2026-12-03).** `a == b`, `a != b` and the
relations rank the operators that take the operands as written beside the rewritten candidates, forward and reversed, as
C++ ranks them all ([over.match.oper] 3.4, [over.match.best]). A tie among the operators that take the operands is an
error only where the comparison calls one of them: `id == n`, with Id's operator==(const Id&) and operator==(const usize&)
both taking n by its conversions and Number's operator== taking both operands as they are, calls `n == id`. A `!=` or a
relation with no operator!= or operator< declared ranks the forward operator== (operator<=>) against the reversed one, the
forward one on a tie (2.9): `m != two` is `!(two == m)` where two's operator== takes the operands better. `==` and `!=`
say no tie among a class's operator<=>s, which they call only where one is defaulted, through the == it implies. The
checker records which way it takes the operands on the node (BinaryExpr::rewrittenReversed), which codegen and the
interpreter follow when they find the operator again. Until then the error for tied operators (1fd0f7a1, #66) was said
before the rewritten candidates were ranked (OpenTTD's 17 `PoolID == WindowNumber`), `!=` and the relations took the
forward operator wherever there was one (Id's first operator==, silently, before 1fd0f7a1), and codegen did for `!=` even
where the checker had chosen the reversed one. Specs classes/reversed_equality_beats_operators_tied_by_conversions,
classes/reversed_comparison_beats_forward_one_needing_a_conversion, classes/equality_ignores_tied_three_way_operators,
classes/comparison_operators_tied_by_conversions_is_ambiguous.

## Instantiations own their typed bodies (decided 2026-10-28: a copy per instantiation)

**Today.** A template's body exists once, in the parsed tree. Whatever types it for a set of
arguments (the checker's instantiation checks in the front end, then codegen through
GlobalScope::retypeFor before it emits each instantiation) writes the result into that one tree:
Expr::ty, NameExpr/MemberExpr::resolved, CallExpr::templateArgs, IfStmt::constexprKnown, the deduced
type of a local `auto` in its cachedType. The next instantiation overwrites it. So two threads
cannot type or emit instantiations of one template at the same time (they read each other's
types), the parallel front end already races on these writes (the headline moves by a few lines
between identical runs; `-j 1` gives about 2,000 fewer spurious overload failures than `-j 32`),
and codegen re-types every instantiation it emits although the checker typed it before.

**Proposal (kovarex, 2026-10-28): an instantiation is a thing of its own, built once.** Each
(template, arguments) gets its own typed body when it is first instantiated, and keeps it: the
checker types it, codegen reads it, nothing re-types it, and nothing writes into the template's
own tree after parsing, which becomes a read-only pattern. A non-template function is the
instantiation of itself with no arguments. Nested instantiations of the same template (variadic
recursion, `sum<int, int>` inside `sum<int, int, int>`), one node needed under two substitutions in
one function (a callee's default arguments for `f<int>()` and `f<float>()`), and a lambda body read
after its enclosing function was emitted all stop being hazards: each is a different
instantiation with a body of its own. Any thread can type or emit any instantiation. The output
no longer depends on which thread typed what last.

Two ways to hold an instantiation's types, measured on the full src (headline inputs, master of
2026-10-28 night): the front end's instantiation checks visit **6.59 M nodes** and type **3.97 M
expressions** (1.95 M of them names or member accesses, 0.45 M calls) in 15.4 k class and 46.8 k
function instantiations; codegen's re-typing visits another 3.58 M nodes and types 2.19 M
expressions in 102.7 k walks. The parsed tree is 3.58 M nodes in 322 MB (90 bytes a node); the
process peaks at 1.2 GB today.

1. **A typing table per instantiation**, keyed by node: the template's tree stays shared, the
   types live beside it. Dense tables (the template's nodes numbered once, one array per
   instantiation): about 90 MB for everything above; hash maps: about 400 MB. Every place that
   reads a type (about 60 in the resolver, 120 in codegen) reads it through the instantiation.
2. **A copy of the body per instantiation, typed in place** (the clang model): the template's
   tree is copied once per instantiation, the copy is typed and kept as that instantiation's
   body. Measured with the copier (compiler/src/instance.cpp) copying every body the front end's
   instantiation checks and codegen walk: **511 k copies (422 k from the front end, 89 k from
   codegen, mostly the same instantiations again), 12.1 M nodes, 909 MB, 1.6 s of CPU** (copies
   serialised under one lock for the measurement; spread over the threads it is a small part of a
   second). The process peaked at 2.0 GB instead of 1.2 GB. Most of the copies are member bodies
   of class instantiations (350 k, every member of every instantiated class, used or not);
   copying and typing a member only when it is first used, as C++ instantiates member
   definitions, would cut that. Readers do not change: codegen walks the instantiation's own nodes
   as it walks a plain function's today.

**What it buys, in time.** The speedup is parallel codegen, which either variant (or the
per-thread tables proposed first) makes safe; no variant is faster by itself. Codegen is 5.4 s
single-threaded on the full src; spread over 32 threads it is expected under 1 s (an estimate
until the parallel driver exists). On top of that, codegen stops re-typing what the checker
already typed: the re-typing is 17 to 24% of codegen's time in the profiles (2.19 M expressions,
102.7 k walks). The front end's instantiation checks become race-free, which makes the headline
reproducible run to run.

**Recommendation: 2**, kovarex's preference, since it fits comfortably. It removes the class of
bug at its root (there is one tree per instantiation, so nothing can read another's types), it
leaves the 180 readers alone, and the instantiations it builds are what the persistent compiler
keeps anyway. What it needs: a deep copy of a function body (every node kind, with references
inside the body to its own parameters, locals, labels and lambdas re-pointed to the copies); the
instantiation's identity stays the template's FunctionDecl plus its arguments, so lookups by
declaration (definitionOf, owningClass, qualified names) are unchanged; the checker types the
copy instead of the template; codegen emits from the copy and drops retypeFor and the per-element
re-typing of pack expansions (a pack expansion becomes one more instantiation-like copy per
element, or is typed per element in the copy). Memory can be won back by dropping an
instantiation's copy once it is emitted, if a whole-program build ever needs it; the persistent
compiler keeps them.

**Decided and under way.** kovarex chose 2 on 2026-10-28. Step 1 is done: codegen emits every
instantiation from its own copy, GlobalScope::instanceBody (built once per template, arguments and
object type by the first thread that asks, in that thread's arena, and typed there by the walk
retypeFor did); codegen no longer writes into a template's own nodes. On the headline inputs it is
at parity with master: 29,615 stderr lines against 29,567 on the same frozen tree, the difference
being one pre-existing overload bug (templates/lvalue_reference_parameter_takes_no_prvalue) whose
self-recursion goes deeper now that each copy's lambda is a closure type of its own. Codegen took
6.3 to 9.1 s against master's 5.9 to 7.8 s in those runs (the copying, until the checker types the
copies itself; the machine was shared with other builds, so the spread is wide).

Step 2 is done: the checker's instantiation checks (instantiateFunction, and every member body
instantiateClass checks) type a copy each instead of the template's nodes, under one record per
(function, arguments in any order, `this` type) that codegen's instanceBody shares, so codegen
emits what the checker typed. The template's own nodes are written by the generic pass only. A
callee's default arguments come from its instantiation's copy too. On the frozen tree: 29,196
stderr lines against master's 29,177 (noise), codegen 6.45 s against 6.89, 79.7 k of codegen's
94.9 k requests served by the checker's copies (the rest: instantiations the checker did not
reach), peak memory 1.94 GB against 1.34 (the copies of every member of every instantiated class,
as measured above). Next: per-instance member initializers and statics, pack expansions and
generic lambdas (codegen still re-types those in place), then the parallel codegen driver.

**Member bodies where they are used (2026-11-08, coordinator and D).** A class instance's member
bodies are copied and typed where they are used, as C++ instantiates a member function's definition
([temp.inst] 11): a call, an operator, range-for's begin/end, argument-dependent lookup's hidden
friend, or codegen's own request (instanceBody); with the class only its virtual member functions
and destructor (the vtable), its member specializations, and every member of an explicit
instantiation definition ([temp.explicit] 10). An error in a member nobody uses is no error, as in
C++ (most were shown only for emitted bodies already: reportCheck in an instance); the count
"static_assert: N failed in template instances' functions never emitted" counts the bodies walked,
fewer now.

**The shape it has now (2026-10-29).** Everything typed for an instantiation is a copy owned by
it, built once under a claim-once record keyed by (declaration, arguments in any order, `this`
type), by whichever thread asks first:

- GlobalScope::instanceBody: a function's body, parameters and default arguments (the checker's
  instantiation checks build most of them; codegen builds the rest).
- GlobalScope::instanceInitializer: a data member's default initializer, a class template's
  static member's initializer, a variable template's initializer. A default member initializer is
  emitted with `this` the object it initialises.
- GlobalScope::lambdaInstance: a generic lambda's call operator per set of its own arguments (its
  parameters and body copied, its captures and closure the lambda's).
- GlobalScope::privateInstance: for the one emitter that re-types a function once per pack element
  (or `for constexpr` element), a copy of the instantiation nobody else reads; its lambdas keep the
  instantiation's closure types, and its nodes the types the instantiation's walk wrote (since
  2026-12-01: walking the copy again was 6.8% of codegen's CPU time in the game's debug build). A
  copy holding what that walk made of its own (a local class or enum, a tuple-like binding's hidden
  variables, a call's arguments arranged by type) is copied again without the types and walked;
  KPP_CHECK_PRIVATE_COPY=1 compares each copy that kept them with one walked so.

retypeFor survives only for that per-element re-typing of a private copy; nothing writes into a
template's own nodes after the generic pass. With that, codegen emits on all threads (level by
level: the program's functions, then each round of the instantiations they asked for), the
emitters sharing layouts, closures, globals and the output under one lock and keeping their own
caches. Its output does not depend on the threads or on timing: struct, closure and constant names
are hashes of their contents, a lambda's mark in an instantiation is a hash of the arguments as
printed, filters and function-local statics are named by where they are written, module texts
are sorted, and every use of a failed layout or global reports the same error.

## Compile-time evaluation: one interpreter (decided 2026-10-29; steps 1 to 3 done)

**Today.** Two evaluators compute constants: the checker's (constEval, for template arguments,
`if constexpr`, requires clauses, static_assert) and the code generator's (evalConst, for the
same plus static members and variable templates as it emits them). Both compute only 64-bit
integers from expressions; a call folds when the function's body is a single `return expr;`.
Measured on the converted game (2026-10-29): 75 static_asserts the checker cannot evaluate, for
floating point (`1.0 / ValuesPerOne > 1.0e-9`), a constexpr member function called on a constexpr
object (`BoundingBox::emptyValue().isZeroSize()`), constexpr arrays and strings
(`variantNames[i].empty()`, `layerSpriteOptions.size()`), fold expressions, and function bodies
with statements. Of about 1,480 constexpr function bodies in the game, 874 are one return, about
300 are constructors with member initializers, about 210 have locals, `if` or `switch`, about 30
have loops. The library's gcd and lcm had to be rewritten as single recursive returns to fold.

**Proposal.** One interpreter, used by every place that needs a constant; "compile-time
computation is ordinary code run by an interpreter" (section 3) made true.

*What it evaluates.* Ordinary kpp, on the typed tree (an instantiation's own typed copy, so
templates need nothing special):
- Values: integers, enumerations, bool and char of every width (wrapping as their types do),
  float and double (IEEE, as the target computes them), nullptr, a function or member pointer (to
  compare and to call), class objects (a value per field, bases first; aggregates and classes with
  a constexpr constructor), fixed-size arrays, string literals (read-only char arrays), and
  references and pointers into the interpreter's own objects (a local, a field, an element; no
  arithmetic beyond an array's elements, no cast between unrelated pointers).
- Expressions: every operator on those values, conversions (implicit and the casts between
  arithmetic, enumeration and class types along bases), calls of functions with a body (free,
  member on an object value, static, constructors and destructors, templates as the call deduces
  them, lambdas as objects), `sizeof`/`alignof` and field offsets (from the layout, below),
  the built-in traits, requires-expressions, fold expressions.
- Statements: local declarations, assignment and compound assignment, `++`/`--`, `if`/`else`,
  `switch`, `for`, `while`, `do`, range-for over arrays and over objects with begin/end, `break`,
  `continue`, `return`, `if constexpr`, `for constexpr`, `static_assert`.
- Not evaluated: what has no kpp body (C functions, intrinsics, the C library's math), `new` and
  `delete`, inline assembly, reading a global that is not a constant, exceptions. The library's
  own constexpr code (Limits, Array, StringView, Span) is ordinary code under these rules, with no
  case in the compiler.

*Which functions.* Any function whose body is in the subset, marked `constexpr` or not (question
1 below); the converted C++ marks them anyway.

*Limits*, implementation limits that are compile errors when reached: 1,000,000 steps (statements
and expressions executed) per constant, calls nested 512 deep, 64 MB of interpreter objects. The
error names the constant and the limit.

*Errors.* A constant that a context needs (static_assert, a template argument, an array bound, an
enumerator's value, `if constexpr`, a requires clause, a `constexpr` variable) and that does not
evaluate is a compile error naming the first thing that stopped it: "calls printf, which has no
kpp body", "reads the global gameTick, which is not a constant", "divides by zero (Math.kpp:12)",
"indexes element 4 of an array of 4", "reads the local x before it is set", "signed overflow in
int32 (question 2)". Never a silent pass, a guessed 0 or a fallback to run time. A `const` global
that is not needed as a constant and does not evaluate keeps today's run-time initialisation.

*Two modes.* Required: the contexts above, where a failure is the error just described. Try:
where a constant is welcome but not needed (the code generator folding an initializer or an
operand, a `const` global that may become constant data), a failure answers "not a constant",
silently, and the caller emits run-time code as it does today. The same evaluation serves both;
only what happens on failure differs.

*Folding is not evaluation.* Whatever question 2 decides for required constants, ordinary
run-time expressions the code generator folds keep run-time semantics: signed arithmetic wraps,
as the emitted code does, and never takes the erroring path.

*Where it plugs in.*
- The checker: constEval becomes the interpreter's entry for an expression in a context
  (scope, locals, substitution); constOfDecl, the constant parts of requires clauses, variable
  templates, static_assert and template arguments go through it. Traits stay built-ins
  (traitValue), which the interpreter calls. Template arguments keep the `Value` kind (64-bit
  integral, enumeration and bool constants); float or class constants as template arguments
  (C++20) are a later step, none needed by the game.
- The code generator: evalConst becomes a call to the same interpreter
  (GlobalScope::evaluate(expression, context, arguments, mode)), so the two can no longer
  disagree.
- Layout (agreed with the code generator thread, 2026-10-29): class sizes, alignments, field and
  base offsets (empty base optimisation, later multiple inheritance) become a pure function of the
  type in a file of their own, owned by the code generator thread, which derives its IR struct
  types from it. The checker runs before any code is generated, so the interpreter and the checker
  call that layout, not the code generator.
- alignas (2026-10-29): on a class, a data member, a global, a static or a local, as C++. LLVM
  aligns a struct field only to its type's ABI alignment, so where alignas asks for more (on the
  class, on a member, or a member's class has it) the padding C++ puts before such a member, and at
  the end of the class, is written out as `[n x i8]` fields, and the class keeps the size and the
  alignment sizeof and alignof give; an object of such a class, and a variable with its own alignas,
  gets an explicit `align` (its alloca, its global). A union's storage is integers of its alignment
  up to i128, so a member aligned to more makes the union over-aligned the same way. The heap is
  malloc's 16 bytes; `new` of a type aligned to more (2026-11-27, C++17's aligned allocation) takes a block of its
  alignment, _aligned_malloc on Windows and aligned_alloc elsewhere, and delete, a delete through a virtual destructor
  (the class's deleter) and the unwinding of a throwing constructor give it back by _aligned_free or free; new[] of
  one too (2026-12-01), with a cookie of the element's alignment before elements that have a destructor, as clang's.
  In a program with allocation functions of its own they are the global ones taking a std::align_val_t after the
  size, the library's (allocateBytes and freeBytes) or the program's (see "Allocation functions").
  The library's containers take the blocks and nodes of such elements the same way (2026-11-30, kovarex's
  `std::Vector<Aligned>` of an alignas(64) Aligned had data() % 64 == 48): allocateBytes(bytes, alignment) and
  allocateArray<T> (its work, for any element's size and alignment, is allocateElements), given back by freeBytes
  and freeArray (stdlib/core/Sizes.kpp). Until the layout file
  exists the front end ports the code generator's layout for the constants it evaluates (template
  arguments like `AlignedBytes<sizeof(T), alignof(T)>`, array lengths, `if constexpr`, requires clauses):
  Resolver/ByteLayout.cpp, rule for rule Codegen/Layout.cpp's buildStruct, alignPadding and fieldsSize
  (the vtable pointer, polymorphic bases first, empty bases and [[no_unique_address]] members without
  storage, bit fields by MSVC's or SysV's rules, #pragma pack, alignas, `when` members, MSVC's push back
  after a vtable pointer) and a closure's fields from its captures in the code generator's order
  (closureSlots). A static_assert or a constexpr variable that needs a layout stays the code
  generator's, with its own. The code generator checks every layout a constant took against its own
  and reports a difference as a compiler bug at the class (Emitter::checkFrontLayouts), so the two
  copies of these rules never differ silently: a change to one is made in the other. (2026-11-30;
  until then the checker had a model of its own with no vtable pointer, a byte for every empty base
  and [[no_unique_address]] member, a bit field's whole type, every `when` member and no closure:
  `Holder<sizeof(Virtual)>` had 4 bytes for the program's 16, silently. Spec
  classes/size_of_a_class_in_a_template_argument_is_its_layout.)
- Constant data: a constexpr global or static member whose value evaluates is emitted as constant
  data (its value lowered to an LLVM constant) instead of by a startup function.
- A cache of (declaration, arguments) to value, thread-safe like the instantiation records, so
  that `Limits<int32>::max()` or a table is computed once per program.

*Order of work*, each step measured on the static_asserts and the headline: (1) values (floats
included), expressions, calls of single-return bodies, static constexpr members of class template
instances, replacing both evaluators; (2) statements and loops (gcd and lcm back to loops; the
game's ~240 bodies with statements); (3) objects and constructors (the ~300 constexpr
constructors, `BoundingBox::emptyValue().isZeroSize()`, constexpr arrays and strings); (4)
constant data.

*Who builds it* (settled 2026-10-29): compiler/src/consteval.cpp, owned by the templates thread,
which also does step 1's cutover; constEval and evalConst become thin calls into it, the resolver
and code generator threads reviewing. Kept from constEval (174c22e): each name's evaluation starts
its own call depth (and, since step 3, each called function's body), nesting is bounded (1024, and
a check for stack room), and static members'
values are memoised per class instance (specs templates/pack_recursion_depth and
templates/variadic_partial_specialisation).

*Nesting is counted as if nothing were cached* (2026-11-08, the coordinator for kovarex: "an answer
must never depend on which thread does the work or how deep its stack already is"). Constants nest
1024 deep, the one asked included (a name's value needing the next one's: a template recursion;
`constexpr int v = Sum<1022>::value;` nests 1024, v then Sum<1022> down to Sum<0>), and calls 512 deep,
[implimits]' recommended limits and clang's defaults. A cached answer (a static member's value, a
trait's answer, a class's layout, a partial specialisation's match) keeps how much deeper its own
computation nested, and an asker it answers nests that much deeper; past a bound the evaluation
trips: no answer, why "constants nested more than 1024 deep", and nothing computed while it tripped
is cached. Each cached computation also has its own budget of steps and values and its own const
globals' values, and the values budget is per evaluation (it was a thread's for the whole build). C++
compilers count only the instantiations not made yet, so whether a deep recursion compiles depends on
the order things are asked (clang compiles Sum<1100> after Sum<25>, Sum<50>, ... and not alone); kpp's
declarations have no order and its threads no fixed one, so the count is the one with nothing made
before ([differences][diffnest]). Every thread kpp starts has the same stack, 1 GB reserved
(host::compilerStack: /STACK on Windows, glibc's thread default and main on a thread of its own on a
POSIX host; the compile server's build thread), so the bounds come before any thread's stack ends;
running out of it anyway is a trip, never an answer. A cached computation (and a partial specialisation's match, cached or
not) is computed as if asked from the top, whoever asks it from how deep, and cached computations
nested in one another count as a third bound, 4096 (2026-11-08, second step): a class template's
partial specialisation written 20 class templates deep was silently the primary template (the
match's own depth bounds counted from where the type was written: sizeof 1 for 100), and a class's
layout was refused to an evaluation more than 32 deep, or kept failed for every asker after a deep
one. Specs templates/partial_specialisation_picked_for_a_type_written_20_deep and
expressions/constant_aggregate_member_read_30_deep. So is a declaration's type, and an alias
template's type under its arguments (2026-11-08, third step), and a written type's own parts (a
pointee, a template argument) take no step of depth, only a name leading to another declaration's
text does (the parser bounds how deep a written type nests): a type written 21 class templates deep,
an alias of an alias 8 deep, a member alias naming its class's next instance's 8 times and a type
behind 30 pointers each named a class "not declared" (each step counted the asker's depth on, cut at
40); a declaration keeps how much deeper its type's computation nested beside the type
(Decl::typeNeeded), and a type under a substitution, kept in no declaration, is computed once within
the outermost such computation (SubstTypeMemo: `using A2 = P<A1, A1>;` in a class template doubled
the time per alias). A declaration whose type is asked while it is being computed (a C struct's
member `UOW UOW;`, the name finding the member before the typedef) has no type there, at once, and
the computation takes the name's other meaning; a computation a cycle was cut through from outside
it is not kept (it holds for the way in, not for every asker). Past 4096 levels the variable whose type it is gets the error "the type of d:
... nested more than 4096 deep" (clang's bound is 1024 nested instantiations). Specs
templates/types_named_however_deep_they_are_written_or_reached and
templates/type_nested_past_4096_declarations_is_error. Before, an 8 MB thread's stack ended about 980
constants deep (a static_assert of one 1000 deep failed where a constexpr variable's passed), and
which cached values a walk found decided whether a recursion past 1024 compiled (the same program
had 10, 115 and 187 errors at -j 1, 8 and 32). Specs templates/constant_recursion_1024_constants_deep_on_every_thread
and templates/constant_recursion_past_1024_is_error_whatever_was_computed_first.

[diffnest]: differences-from-cpp.md#constants-nest-1024-deep-counted-with-nothing-made-before-built

*Step 1, done 2026-10-29.* compiler/src/consteval.cpp holds the values (ConstValue: an integer
normalised to its type's width and signedness, an enumeration with the underlying type it was
declared with, bool, char, float or double) and C++'s arithmetic on them (ConstArith: literals
with every suffix and escape, integral promotion and the usual arithmetic conversions, modular
conversions between integer types, shifts in the promoted left type, IEEE `+ - * /` and
comparisons), in two modes: *Required* for the checker, where a signed overflow, a division by
zero (a floating one too), a floating result that is a NaN, a float
out of an integer's range, or a value out of the range of values of an enumeration declared without
an underlying type ([dcl.enum]/8: `(E)2` for `enum E { A, B }`) fails the constant with
its reason (each as clang 19 refuses it; a floating overflow to an infinity stays a constant, as
there, and outside a required constant the folded value is IEEE's or the kept enumeration value,
as at run time) (static_assert reports it: `static assertion whose condition is no constant: signed
overflow in int32 (addition)`), and *Fold* for the code generator, where signed arithmetic wraps.
A static_assert that fails says its message, else its condition as written, and a comparison's operand values as a
failing `check` prints them (kovarex 2026-11-20, after `static_assert(sizeof(EditorAction) <= 128)` failed with
nothing to say why): `static assertion failed: sizeof(EditorAction) <= 128 (184 <= 128)`, `"msg" (8 == 16) (in
Wide<char>)`; none for two literals (`1 == 2`) or a value that is no number (an enumerator, a pointer), from the
checker's constants or the code generator's layouts alike (spec language/static_assert_failure_shows_operand_values).
The language server's hover shows the same (docs/ide.md).
The walk types number literals with the same function, so a literal's type and value cannot
disagree. The checker's evaluator (constValue in resolver.cpp; constEval is its integer view)
covers step 1 and the part of step 2 that changes nothing: function bodies of returns, `if`,
`if constexpr`, locals initialised once and `assert` (`Limits<T>::max()`, the library's `max`),
member functions on an object whose result its type decides (`layers.size()` of an Array),
conversions through aliases, enumerations and type parameters (`size_t(Layer::Count)`,
`U(2 * limit)`), fold expressions over template packs, `sizeof` of a variable, and `alignof`
(which was computed as `sizeof`). Long operator chains (InputAction::inputActionCount's 300 terms)
are evaluated in a loop. The code generator's evalConst computes through the same ConstArith and
runs the same statements, on the callee's own instantiation (`Limits<uint16_t>::max()` in a
static_assert on a layout); its lookup of names (variables, enumerators, parameters) is still its
own, which the GlobalScope::evaluate entry replaces next. Limits as proposed: a million steps, 512
nested calls, the stack left. Measured on the converted game: static_asserts the compiler cannot
evaluate 39 -> 22; the headline 22,776 -> 22,562 paired on 9a5ce8d. Specs:
language/consteval_*.

*One entry, and step 2, done 2026-10-29.* The code generator's constants go through the same
evaluator: GlobalScope::evaluate(expression, file, context, arguments, hooks), the hooks being
the code generator's arithmetic mode (Fold), the integer types it stores enumerations in and its
layouts for `sizeof` and `alignof`; its own evaluator is gone, so the two can no longer disagree.
Step 2 runs assignments (plain and compound, converted to the variable's type), `++` and `--`,
`for`, `while` and `do` with `break` and `continue`, and `switch` with fallthrough and `default`,
on the locals and by-value parameters of the function being run; a void function runs for what it
checks (its asserts). Writing through a reference parameter, and a local reference, are no
constant until step 3 has objects (spec language/consteval_reference_parameter): never the local
copy's value. The step limit counts statements as well as expressions. Specs
language/consteval_loops_and_assignments, language/consteval_float_variable_templates.

*Step 3, objects and constant arrays, done 2026-10-29.* A value is also an object (a class's
parts, its bases then its data members in declaration order, or an array's elements; shared, and
copied when written, so no value changes under another), a pointer into an array (a string
literal's chars, a constant array; arithmetic and comparison within it, one past the end
included), or unset (a member or local no initializer set; reading it is no constant). Objects
come from aggregate initialization (brace elision: `Array<StringView, 6> names = {"a", ...}`,
designators), constructors (their member and base initializers, delegation, default member
initializers, then the body with `this` the object), implicit conversions by a constructor marked
`implicit`, and value- and default-initialization; member functions run on an object as `this`
(a const one, or one whose changes stay in the local it was called on), member operators
(`names[i]`) too; members and elements are read and assigned through places (`point.x`,
`items[i]`, `this->count`). A string literal is an array of chars, and the interpreter knows one
function of the C library: `strlen` of a pointer into a char array, which the library's
`StringView(const char*)` counts with (decided 2026-10-29: no other C function has a body to
run). Folds also expand a function parameter pack (`(sizeof(values) + ...)`). Not yet: class
operators other than member ones (`a == b` for a class), virtual calls, addresses of locals and
references to them, objects as template arguments, and objects as the code generator's constant
data (it builds them at startup). Specs language/consteval_objects,
language/consteval_arrays_and_strings. Measured paired on ec5bcb1: 22,160 -> 22,156, the
static_asserts on `variantNames[i]` and `layerNames[i]` evaluating.

*The rest of step 3, done 2026-10-29.* Class operators run as the class declares them: member and
free operators (`a < b` by a free `operator<`), `!=` rewritten from `==` and the relational ones
from `<=>`, a defaulted `==` or `<=>` comparing bases and members in order, a class's own `+=`
and `=`, and an explicit `operator bool` in a condition. A virtual call runs the overrider of the
object's own class (`s.sides()` on a Square given as a `const Shape&`): an object given to a base
reference keeps its class, one given by value is sliced. References are aliases: a local
reference, or a reference parameter given a local, a member or an element, reads and writes what
it refers to (`int& r = a; r += 10;`, `bump(a)`), and a `const` reference to a temporary holds a
copy. Two rules made the game's `BoundingBox::emptyValue().isZeroSize()` evaluate. A called
function's body counts its own nesting from zero: how deep the calls go is bounded by the guard of
512 nested calls and the check for stack room, so a `sizeof(T)` six calls deep converts its type as
written (the type walker, which was handed the evaluator's depth, stops at 40 levels). And a member
a body names (`this->leftTop`, `width` alone) is found by name in the class of the object the
evaluation holds when no walk has typed that body yet: a constexpr member function of a class
declared further down, or in a file walked later (BoundingBox.kpp after CameraWidgetUndoRedo.kpp),
since symbols are order-independent. Not yet: addresses of locals (`&x`), objects as template
arguments, objects as the code generator's constant data. Specs language/consteval_class_operators,
language/consteval_reference_parameter, language/consteval_deep_calls,
language/consteval_members_declared_later. Measured paired on 3100f7b: 22,035 -> 22,034, static
assertions the compiler cannot evaluate 16 -> 15.

*Step 4, the interpreter's half, done 2026-10-29.* Constant data is split with the code generator
thread (agreed 2026-10-29): the interpreter computes a global's or static member's value as the
type it initializes (GlobalScope::evaluateInitializer, the declared type given, so that `Flags f =
{A, B};` is a Flags), the code generator lowers what it can to an LLVM constant
(`constantText`, in globalForOnce) and builds the rest at startup as before. The values it may
lower, and how they are laid out, are the contract written above ConstValue in consteval.hpp:
Objects' parts bases then members in declaration order, bit fields each a part already fitted to
its width, arrays one part per element, Pointers into arrays the evaluation made (string
literals, a brace list's elements), and two new kinds: an Address of a declaration or of a part of
a variable (`&origin`, `&table[1]`, a function, `thrice` decaying to a pointer: a ConstTarget of
the declaration, the class template instance it belongs to, a function template's arguments and
the path into the value), and a MemberPointer (`&Point::y`, `&Calc::mul`). What the interpreter
gained for the game's tables: brace lists as values until their type is known (an argument, an
element of another list), InitializerList (a constant array of the elements and the list's
pointer and count), a class's InitializerList constructor first in list-initialization (the
BITFIELD flags), range-for over arrays (their elements as places: `for (int& v : items)` writes
them), brace lists and objects whose begin() and end() point into one array (a range changed by
the body is no constant rather than a stale read), reads, indexing, arithmetic and comparison
through Addresses, calls through function pointers, `.*` and `->*` on data members. And fixes
that were wrong constants or failures: a bit field holds its value at its width (a 3-bit field
given 13 read 13), an unnamed bit field takes no aggregate initializer (`{1, 2, 3}` gave it the
2), a member initializer is a direct-initialization (an explicit constructor takes `bits(x)`),
explicit(cond) with cond false converts, a function template called with the running function's
parameters deduces from their values (`Math::isNaN(d)`), and a literal is read from the tokens of
the file it was parsed from (LiteralExpr::file): 1,708 literal reads in the game used another
file's tokens, failing or, where the token there was a number too, computing with it. Measured
by evaluating every emitted global of class or array type as its type (a temporary probe in
globalForOnce): 158 of 349 were objects, 212 now; of the 137 left, 95 are String, Vector, Map and
the other containers that allocate, which never become constant data. The headline is neutral
(21,826 = 21,826, paired on 6690f44): the code generator does not use objects yet. Specs
language/consteval_initializer_lists, consteval_bitfields, consteval_unnamed_bitfield,
consteval_addresses, consteval_direct_initialization, consteval_conditional_explicit,
consteval_deduction_from_values.

*More of the game's tables, 2026-10-29.* Class template argument deduction in constants (`Pair {
"mask", SpriteOptions::Mask }`, `constexpr Array names = {...}`): the class the walk deduced, the
expression's type or the variable's (cachedType), unless it depends on an instance's arguments.
Writes through a member function's reference result (`result[i] = x` by an Array's operator[],
`front().a = 7`): such a call asked for a place runs with `this` referring to the caller's object
and its `return` giving the place it designates (TypeContext::returnPlace); only where the
expression is not evaluated for its value too (an assignment's left side, `++`, a reference
bound, a range, the object of a member call), so that no call runs twice. Constructors inherited
by `using Base::Base;` (no aggregate then), constructor templates (their parameters deduced from
the arguments: GamePair's forwarding constructor), casts to a reference type (`(T&&)value` in
forward and move) keeping the object, lambdas called where they are written (capturing nothing),
`"type"sv` as the chars it spells (as the walk types it), and implicit conversions by the
constructors the walk converts with (isExplicit: all but those explicit), where the interpreter
had taken only those marked implicit. Where the values' types leave two constructors equally
good (`Pair(A&&, B&&)` and `Pair(const A&, B&&)` for a string literal), the types the walk gave
the written arguments decide. The probe: 212 -> 227 of 347 evaluate; of the 120 left, 21 do not
allocate. Headline neutral (21,682 = 21,682, paired on 062c7de). Specs
language/consteval_class_template_deduction, consteval_reference_results,
consteval_inherited_constructors, consteval_constructor_templates, consteval_called_lambdas,
consteval_converting_constructors, consteval_sv_literals.

Left: addresses of the run's own locals (no use in the game's constant contexts); the code
generator's lowering (its thread's); lambdas that capture, and a table of lambdas as function
pointers (TransportBelt's); the 21 non-allocating tables left are one of a kind (a default
constructor that is not constant, Debug tools' values); `sqrt` (the library's has no kpp body
yet); float template arguments. The library's gcd and lcm can go back to loops. A namespace-scope
`Pair<int, Mode> five(a, m);` with variables as arguments is parsed as a function declaration
(the parser's guess there; the walk and the code generator see no variable either). The game's 9
static_asserts left need: VariantAlternative over a variant
(SegmentedUnitAI, 5), `sizeof` of a member through a reference (`maskUniform.uvTransform`) and of
another class's member (`GraphicsInterface::orthoProjectionMatrix`), and `typeID > 0` in
RendererContainer's instances (2), which the code generator evaluates.

*Objects of the run, 2026-10-31 (for build.kpp, section 12).* The interpreter runs the program's
object lifetimes, so that build.kpp can compute with Vector and String. Copies and moves run the
class's own copy and move constructors with C++'s value categories: `T b = a;` copies, as do
`T b(a)`, `T b{a}`, `T(a)`, `T{a}` and an aggregate's `W b{a}` (spec
language/consteval_direct_initialization_copies_and_moves),
`static_cast<T&&>(b)`, `move(b)` and `forward<T>(x)` of an rvalue move (the source's place given to
the constructor, so a move empties it; an xvalue whose place the run does not know, `move(v[0])`,
is no constant), a by-value parameter is copied or moved from its argument, an initializer is
evaluated once (language/consteval_initializer_evaluated_once), an operand of class type that a
call gives as an lvalue (`x = v[i]` through operator[], `x == v.front()`) is the object where it
is, the call run once on its object in place (language/consteval_operand_from_call_where_it_is),
`return local;` moves (a constant evaluation elides no named object, [class.copy.elision]/1; the
program elides it where section 23's rule holds, and the interpreter is to follow, D), a prvalue
initializes its object directly, and an implicit copy or move
runs the members' and elements' own (spec language/consteval_runs_copy_and_move_constructors).
Destructors run where the program runs them: a scope's locals at its end, the last first, also on
return, break and continue; a by-value parameter's at the end of its call; a temporary's at the end
of its full expression (one a reference parameter binds, the object a member function runs on, a
value discarded; a `const T&` local extends it to its scope); members after the body, then bases;
an array's elements the last first (spec language/consteval_runs_destructors). The run takes the
address of its own locals and parameters (`&x`, an array decaying to its first element) and works
through it as through any pointer: `*p`, `p->m`, `p[i]`, member calls, arithmetic and order within
an array, comparison; an address into a local whose lifetime ended is an error naming it, never
the value it had nor what took its place (specs language/consteval_pointer_to_local,
language/consteval_dangling_pointer_is_error). The run destroys only what it knows it made: a
binding that copies an object it could not refer to (a reference given a value the run holds no
place of, `this`) is never destroyed and gives no address, and an object an operator takes by
value is not destroyed yet. An evaluation whose result points at one of its own objects is no
constant. A local default-initialized (`List<int> l;`) is made where it lives: its constructor runs
with `this` the local, and a destructor runs on its object where it is (a local, a heap block, an
explicit `p->~T()`), so that an object pointing at itself (a List's sentinel) works at compile time
(language/consteval_local_made_in_place), whatever initializes it: arguments, a brace list, a copy or
a move (`T x(a)`, `T x = T(a)`, `T x{a, b}`, `T b = a;`: language/consteval_local_made_in_place_from_arguments). A structured binding's names refer
into its hidden object (language/consteval_structured_bindings), and `c ? a : b` of two lvalues is
one, a reference to it following it (language/consteval_reference_to_conditional_lvalue). A reference member
holds the address of the object it is bound to and is read and written through it, never a copy of
its value (language/consteval_reference_member_refers_to_object), and a lambda is a value, its closure,
whose captures by copy are copies and by reference (and `this`) addresses, its body run where it is
written whoever calls it (language/consteval_lambda_captures); a generic lambda's call runs the
instance of its call operator for the arguments the call deduced, as code generation calls it
(language/consteval_generic_lambda_call). A reference bound through a cast to a
reference type, through move() or forward() or a call returning `T&&`, refers to the object too
(language/consteval_reference_through_cast); one that reads a value's bytes as another type (`(u32&)f`, a C cast to a
reference to a non-const T that no static_cast makes, [expr.cast] 4, or `reinterpret_cast<u32&>(f)`) is no constant, as
in C++ ([expr.const] 5.15), where it was f's value converted, 1 for the bits 1065353216 that code generation reads, until
2026-11-30 (language/reinterpreting_reference_cast_in_a_constant_is_error). A call whose reference result a reference is bound
to runs once: a result that refers to a constant (a global's element) is its value, one that refers
to no object the run holds a place of is no constant, never a second run for a copy
(language/consteval_reference_call_runs_once). So do `*it` and `*optional` (the class's operator* run on
the operand where it is), `s[i]` through a pointer a call gives (String's `this->data()[index]`), `++a`,
`(a = 3)` and `(x, a)`, and a const reference a call returns given as an argument
(language/consteval_reference_to_operator_result). A constructor makes its bases, then its members, in
declaration order whatever order its initializers are written in (language/consteval_initialization_order),
in the object where it is made, so that an initializer, a default member initializer included, reads
the parts made before it, `this` and their addresses; one not made yet is unset, no constant
(language/consteval_initializer_reads_earlier_member). A virtual call runs the overrider of the
most-derived object that its object is a base part of, wherever a pointer or a reference to that part
leads (an array's element, a member), and in a base's destructor the base's own
(language/consteval_virtual_call_through_base_pointer); a function named with its class (`A::f()`,
`super::bump()`, `b.A::f()`) is that function, run on the object's part of its class
(language/consteval_qualified_call_is_no_virtual_call). A constructor is chosen, and a constructor
template's parameters deduced, by the arguments as written, a class object's value category included:
an lvalue is copied, never moved (language/consteval_forwarding_constructor_copies_lvalue), through a pack
too (`forward<Args>(args)...` by its elements' value categories: language/consteval_pack_forwarding_copies_lvalue).
A lambda's captures by copy are its closure's parts where the closure is, which a `mutable` lambda's
body may change and which keep the change for the next call, as the program has them, and its
reference parameters refer to their arguments (language/consteval_sort_and_lambda_state). In a lambda
that is not `mutable` the copies are const, as C++ has them, and writing one is a compile error
(language/lambda_copy_capture_is_const_unless_mutable). A typed union's alternative (`v[V::Number]`) is
read and written where it is, the union holding it (else no constant), and a typed union is destroyed
by destroying the alternative it holds (language/consteval_typed_union_alternative). A local rvalue
reference bound to a temporary (`String&& t = String("de");`, a `long&&` given an int) holds the
temporary as an rvalue reference parameter does and may change it: `move(t)` empties it
(language/consteval_rvalue_reference_to_temporary_changes_it). A constructor's initializer may name
a base through an alias (`using Leaf = TupleLeaf<...>;`, `: Leaf(head)`), so a Tuple is a constant
(language/consteval_base_initialized_through_alias). A union's member no initializer names is not
made (a String member's block was allocated and never freed), so a union holding a String, made in
it by placement new and destroyed there, is a constant (language/consteval_union_member_not_constructed).
A constructor's parameters bind their arguments as a function's do (one rule for both): a by-value
one is copied by its class's copy constructor (moved from an xvalue) and destroyed when the
constructor returns, a reference given a prvalue refers to a temporary of the full expression, which
a move empties and that end destroys, and a `const String&` given a StringView refers to the String
made from it; copy-initialization through a converting constructor binds the initializer by its
value category (`Optional<String> o = s;` copies s, `Optional<String> o = String("x");` moves from
the temporary), so an Optional<String> made from a String is a constant
(language/consteval_constructor_parameters_bind_as_function_parameters). `o->f()` and `o->x` of an
object of a class with operator-> (an Optional, an iterator, a handle) run its operator-> where the
object is, and a class object one returns runs its own in turn, down to a pointer: the member
function runs on the object that pointer points at (language/consteval_member_call_through_operator_arrow).
`dynamic_cast` reads the complete object a base part belongs to: a pointer becomes one to it, or
to its part of the class asked for (a derived class's object, a cross-cast to a second base), else
the null pointer; a reference the same where it is, and no constant where it has no such part
(at run time it throws BadCast) (language/consteval_dynamic_cast).

*A constexpr variable needs its constant, 2026-10-31.* A `constexpr` (or `constinit`) variable,
global, static member or local, whose initializer the interpreter cannot evaluate is an error
("the constexpr variable x is no constant", with the reason when there is one), never a variable
initialized at run time (C++ [dcl.constexpr] 10; spec
language/constexpr_variable_that_is_no_constant_is_error, found by thread E for build.kpp). It is
checked where its type is known, as a static_assert is: a template's instances, not the template;
one whose value needs the code generator's exact layouts is the code generator's, which reports it
the same way ("the constexpr variable x is no constant the compiler could evaluate"; it built
such a variable at startup without a word until 2026-11-05, D: spec
language/constexpr_variable_needing_layouts_that_is_no_constant_is_error). A value the interpreter
computes that no LLVM constant expresses yet (a typed union's) is still built at startup, as step 4
of "Compile-time evaluation" has it. Pointers to data members, alone or in arrays, are constant data
(language/constexpr_member_pointer_is_constant_data: built at startup, a global initialized before them
in their file read the first member), and so is a scalar whose braced initializer (`{ID(-1)}`) the
fold did not read. The game had 21
constexpr variables the interpreter could not evaluate, all initialized at run time without a
word; each was an interpreter gap, now closed (specs language/consteval_game_constexpr_tables,
language/consteval_unions, language/consteval_memcpy_and_memset): a char array from a string
literal; a class template named without its arguments in a call (`Pair(1, "one")`); a type
parameter naming a class constructed with several arguments (a CRTP base's `V(x, y)`); unions,
holding one member alive as C++ does (writing one ends the others, reading another is no
constant), anonymous struct and union members (their fields named as the class's), and typed
unions made from a value of one alternative's type or from a tag and value; `memcpy`, `memmove`
and `memset` over the evaluation's own objects by their types (a whole object, a scalar's bits as
another scalar of its size, element runs; anything else is no constant, the evaluator having typed
values, not bytes); `*optional` and `Optional`'s construction in place, for which `this` refers to
the object where it is (the caller's local, a temporary) rather than to a copy; a range-for over
a local Array writing through `auto&`; a `using namespace` in a body. Four of the game's globals
became constant data instead of being built at startup (`BlueprintBook::ICON_SHIFT`,
`CyclicFramePosition::EMPTY` as the positive quiet NaN, `RenderLayer::sortLayer`, Lua's
`udatatypename`); no other function's IR changed. A walker bug was found on the way: a global or
member took the type deduced for the declaration walked before it. Measured paired (front end on
the converted game, 5 interleaved rounds): 1.99 s before and after.

*Allocation, 2026-10-31.* `new T(args)`, `new T[n]{...}`, placement new into the evaluation's own
objects, `delete` and `delete[]` (destructors run) allocate from memory that belongs to the
outermost evaluation (C++20's transient allocation): all of it is freed before the evaluation
ends, else "memory allocated at File.kpp:7 is never freed"; a read of freed memory, freeing twice,
and `delete` of what `new[]` allocated (or the other way) are errors naming where (specs
language/consteval_new_and_delete, language/consteval_leak_is_error,
language/consteval_use_after_free_is_error). `malloc`, `calloc`, `realloc` and `free` allocate
from the same memory as the library does (spec language/consteval_malloc_and_free): bytes, typed
by the first cast to `T*` (`(T*)malloc(n * sizeof(T))`: n objects of T, uninitialized; calloc's
zero) or by a placement new into them; objects built there by placement new and ended by an
explicit destructor call (`slots[i].~T()`); realloc moving trivially copyable elements; `free` of
what malloc did not allocate, twice or through a pointer into a block, and `delete` of malloc's
memory, are errors naming where (spec language/consteval_malloc_errors). With them the library's
Vector and a small String (up to 22 characters) work in a constant. A longer String does not: its
small-string union is read through the member that is not alive (the mark byte in `smallChars`
while the heap fields are), which C++ makes undefined and the interpreter rejects; the fix is the
library's (proposed to its owner 2026-10-31; spec language/consteval_vector_of_strings, pending).

*isConstantEvaluated, 2026-10-31 (decided by the coordinator).* `if consteval { A } else { B }` and
`if !consteval` (C++23) work: A runs in a compile-time evaluation, B in the program, and B is the
only branch the program holds (the code generator emits nothing of A, nor anything only A calls).
The library's `isConstantEvaluated()` (std::is_constant_evaluated) is built on it: true at compile
time, false in the program (spec language/if_consteval_and_is_constant_evaluated). The library's
String uses `if consteval` to keep its heap representation at compile time, since reading its
small-string union's inactive member is undefined behaviour in a constant evaluation; its run-time
code, size and speed are unchanged (the game's IR byte-identical), and with it Vector<String> works
in a constant (spec language/consteval_vector_of_strings). Whether String's run-time reading of
that member is acceptable is a language question for kovarex.

*The driver's entry, 2026-10-31 (E's interface).* `GlobalScope::runBuild(configuration, error)`
computes a build description in the interpreter, without building an executable: a `Project`
default-constructed, its `configuration` the enumerator of that name (when Project has that
member: since 2026-11-01 projectlib's has none, and `--run-build matrix` describes every
configuration at once), `build(project)` run, then
`describe(project)`, whose String's characters it returns; both are destroyed after, so memory
left allocated is an error as in any constant. When that is no constant, the error names the
innermost statement that failed and why ("build.kpp:6: a call to puts, a C function, which has no
body to run at compile time"). `kpp --run-build CONFIGURATION files...` prints it (run_tests'
runbuild case); `--run-build debug,release` prints each in turn, which is how kpp describes a
project (project.cpp, through the compile server; projectlib's `describe`), with no describe.exe.

*Its cost, measured 2026-10-31 (stage 7).* A description at Factorio's scale, written with Vector and
String as projectlib will be (15 C libraries of 20 sources, 5 include directories and 5 defines
each, two executables; 481 lines of description; `C:\kpp-sandbox\scratch\templates\rb7`), with
`C:\kpp-sandbox\scratch\templates\runbuild-time.ps1` (10 interleaved rounds, `kpp --std stdlib
--quiet [--run-build release] projectlib.kpp build.kpp`): the front end alone 37 ms, with the
evaluation 7,429 ms, then 178 ms after a write into a value no other value shares (the binding's
own array) stopped copying the array: about 145 ms of interpretation per configuration. Two
gaps the description found, closed: an assignment operator runs on both objects where they are
(spec language/consteval_assignment_operator_runs_on_both_objects), and a class prvalue converted
for a parameter of another type (`path(path(a, b), c)` with a StringView parameter) is a temporary
destroyed at the end of its full expression.

*For build.kpp's descriptions, 2026-10-31.* A StringView compares with a literal or another
StringView at compile time (`memcmp` over chars, and an object compared with a pointer or array
by its class's operator, not as pointers), and a call, a member function's too, may leave trailing
parameters to their defaults (spec language/consteval_string_view_and_default_arguments). A
constant that calls a function without a body says so: "a call to puts, a C function, which has
no body to run at compile time" (spec language/consteval_reason_names_a_call_it_cannot_run).
String::find runs too: `memchr` and `strcmp` over chars as `memcmp` (2026-11-05), and a string
literal or an array binds a reference to an array (`const char (&)[4]`, `const int (&)[3]` given an
int[3], a forwarding `T&&`), so `Map<int, String>::emplace(2, "two")` is a constant (spec
language/consteval_string_literal_binds_array_reference).

*SSE vectors (decided by kovarex, 2026-11-29).* An SSE vector value (`__m128`, `__m128d`, `__m128i`) is a
constant: an object of the vector type holding its lanes, made from a brace list or a functional cast
(`__m128{x, y, z, w}`, `__m128d{}`, `return {x, y};` in a function returning one), the list's values in
order converted to the lane's type and the rest zero, as at run time ("Smaller rules of C++"); a vector of
the type given alone is that vector. Constexpr functions and constructors pass, return and hold one, and a
`constexpr` global of one is constant data (`<4 x float> <float 1.0, ...>`), which a global built at startup
before it in its file reads, as C++'s constant initialization has it (spec interop/sse_vector_constants). No
`_mm_` operation runs at compile time: the code generator builds them by their names, and MSVC's and clang
19's intrinsics are not constexpr either; a constant that needs one is "no constant: a call to _mm_set1_ps,
an SSE operation, which has no body to run at compile time" (spec
interop/sse_operation_in_a_constant_is_error). Unreal Engine's Core has 84 such constants
(UnrealMathVectorConstants.h's GlobalVectorConstants and 3 in VectorRegister.h, made by
MakeVectorRegisterFloatConstant and its kin), which were "the constexpr variable FloatOne is no constant".
kovarex chose this over the other two ways: building them at startup as `const` globals, which a global
built earlier in another file would have read as zeros, and arithmetic on the lanes at compile time as well
(`+ - * / & | ^`, `v[i]`, which clang allows), which waits until a program needs it.

The three questions were answered with the proposals on 2026-10-29 (the go-ahead came while
kovarex was away; his to revise): any function with a body may run at compile time, `constexpr`
optional; signed overflow at compile time is an error, as in C++ (spec
language/consteval_signed_overflow), while folding keeps wrap-around; floating point is the host's
IEEE arithmetic for `+`, `-`, `*`, `/` and `sqrt`, nothing else from the C math library.

## Benchmark target

Factorio: ~1.3M lines of own C++ in ~8,000 files (~1.6M with tests). The real build, measured
2026-10-23 on this machine (Ryzen 9 9950X, 16 cores, MSVC 14.44, FASTBuild with unity builds of
about 100 files and a precompiled header), Debug x64 with the game and the test
executable together:

| scenario | wall time |
|---|---:|
| clean rebuild | 62 s (919 objects, 19 min 20 s of CPU) |
| one-line edit in an ordinary header | 16 s (5 objects; about 10 s of it is linking) |
| one-line edit in a header included by the PCH | 55 s (143 objects, nearly a full rebuild) |
| no-op rebuild | 0.1 s |
| unit tests, `factorio-test.exe --fork` | 59 s (9,012 tests) |

(The first estimate here was 2 to 4 minutes; the measurement replaced it.) A 10x win therefore
means a clean debug build in about 6 s and a one-line change, in any header, in under 2 s.
Where kpp stands: the whole front end over
Factorio's own code runs in 0.32 s on 32 threads, and for a generated program with Factorio's
number of function bodies a debug build is 1.7 s from source to executable and 1.25 s after a
one-line change, release 3.8 s of LLVM; the converter will show what the real code costs.

## kpp v0: the first runnable subset (proposed 2026-10-23, not yet reviewed by kovarex)

The smallest language that is still kpp, as the target of the first code generator:

- **Files and scope.** No `#include`; the project is the set of files given to the compiler.
  Every top-level declaration is visible in every file, in any order. Namespaces as in C++.
- **Argument-dependent lookup, as in C++** (resolver thread, 2026-10-29, for kovarex's review).
  An unqualified call `f(args)` also finds the functions named `f` that the namespaces
  associated with its arguments declare: the innermost enclosing namespace of each argument's
  class or enumeration (through pointers, references and arrays) and of a class instance's type
  arguments, the global namespace too (D, 2026-11-09: a namespace's own `hashOf` stops ordinary
  lookup, and a global Key's `hashOf(Key)` has to be found all the same; it was left out, which
  took the namespace's function for an enumeration or a class converting to its parameter, a
  silent wrong answer). There, a file's `private` functions come first, as ordinary lookup has
  them, and the library's functions are no candidates, nor is the global namespace associated
  through the library's classes: they are std's, only declared there until the library is scoped
  (language/argument_dependent_lookup_reaches_the_global_namespace). The functions found both
  ways are one overload set. It does not apply when
  ordinary lookup finds a class member, a local or something other than a function. Why: the
  converter keeps the game's unqualified calls as written (`shortNumberFormat(time,
  StringUtil::Compactness::Loose)` from namespace TimeUtil), so without the rule it would have to
  invent a qualification for each such call, a language rule hidden in the converter. Not yet:
  functions declared only as friends inside a class, associated classes, operators found
  through argument types. Spec: language/argument_dependent_lookup.
- **Class template argument deduction, as in C++** (resolver thread, 2026-10-29, for kovarex's
  review). `Box b("hi")` deduces the class's arguments from a constructor, from a deduction guide
  (`Box(const char*) -> Box<String>;`, `template<typename... Ts> Overload(Ts...) ->
  Overload<Ts...>;`), or, for an aggregate, from its bases and data members in order (C++20; a
  pack of bases, `struct Overload : Ts...`, takes the remaining elements). A guide competes with
  the constructors by its conversions and wins a tie; an explicit guide is no candidate for
  copy-initialisation (`T x = ...`). Why: guides are part of C++'s deduction, and dropping one
  (as the parser did) deduces other arguments than the code says, silently. Spec:
  templates/deduction_guide_target. A guide's constant template parameter of a named type
  (`template<typename T, Count N> Fixed(T (&)[N]) -> Fixed<T, N>;`) is a constant, as a function
  template's, and so is an out-of-line static data member definition's (2026-12-01: neither's
  parameters were classified, so such a guide took no array and the library's `std::Span s(a)` of a
  built-in array had a dynamic extent, silently;
  templates/constant_parameters_of_named_types_in_guides_and_out_of_line_members). With nothing to
  deduce from (`NP p;`, `NP()`, `new NP`) a pack is
  empty and a parameter takes its default, a class of no constructor having the guide of `C()`
  (2026-11-06, templates/class_arguments_with_no_initializer); a template's own walk leaves `NP p;` to
  its instances, as the name inside the class is the injected one, in a specialization that
  specialization (templates/class_name_inside_a_specialization). A pack of base classes (`struct Overload : Ts...`) is a base per
  element of its pack (2026-11-06, classes/pack_of_base_classes; an error from 2026-10-31 until
  something needed it, thread A's C++ feature survey), and so is the expansion of a pattern, `struct
  Many : Leaf<A>...` ([temp.variadic] 5), whose `Leaf<A>(a)...` (or `Ts(ts)...`) initializes each
  base from the pattern's element (2026-11-07, templates/pack_expansion_pattern_as_base); a lambda's closure is such a base too,
  its captures its subobject (classes/lambda_closure_as_base), converting to it as to any base
  (classes/conversion_to_closure_base). A closure converts to a pointer to function only where its lambda has no
  lambda-capture (`[=]` taking nothing has one), and only to the pointer to its own function, its call operator's parameter
  and result types, a generic lambda's instance chosen by the pointer's ([expr.prim.lambda.closure] 8): `+closure`,
  overload resolution, isConvertible and the code generator alike (2026-11-30; until then the type checker converted
  every closure to every pointer to function, and the code generator gave a `[=]` taking nothing a pointer and read a
  reference result as the number: language/lambda_converts_to_a_pointer_to_its_own_function_only,
  language/lambda_with_a_capture_list_as_a_function_pointer_is_error). That pointer is a constant, as C++17 makes the
  conversion constexpr: it initializes a constant, a constant table's element or a static constexpr member, a call through it
  in a constant expression runs the lambda's body, and the code generator writes it as the address of the lambda's thunk,
  emitting the call operator of a lambda that no function's code holds (one in a namespace-scope constant, or in a class
  template's static member under the arguments of the instance that made it) where the address is written (2026-12-04,
  OpenTTD's network_gui.cpp: `NWidgetFunction([]() -> std::unique_ptr<NWidgetBase> { ... })` in a constexpr table of
  NWidgetParts, until then "the constexpr variable _nested_network_game_widgets is no constant";
  language/lambda_as_function_pointer_in_a_constant, templates/lambda_of_an_instance_as_function_pointer_in_a_constant). A
  lambda written in a function has its call operator in that function's code, which a template's instance has only where
  something uses the instance: a static or a global holding the pointer to one written in another instance's function (the
  game's `static const FuncWrapper` locals of LuaBinder<T>::callOf<method>()) is set at run time, and a constexpr global or
  static member is an error that says so (templates/constexpr_pointer_to_a_lambda_of_an_instance, pending). A closure's
  traits and its destructor's exception specification
  come from what it holds by value as the code generator lays it out (GlobalScope::closureValueParts,
  the same capture analysis, which the layout checks against): with a lambda-capture (`[=]` taking
  nothing included) no default constructor and a deleted copy assignment ([expr.prim.lambda.closure]
  13), its copies, moves and destruction trivial, nothrow or potentially-throwing as its parts' (2026-11-07,
  library/type_traits_of_closures; until then such a closure answered no trivially-* trait and every closure
  default-constructed, J's battery), and a class holding one by value overrides a noexcept destructor by
  what it holds (templates/destructor_loosening_noexcept_through_a_closure_member_is_error). A closure type's call operator is a member function for
  lookup and overload resolution, as in C++ ([expr.prim.lambda.closure] 4): `using Ts::operator()...;`
  names the closures' call operators, one overload set with the class's own, ranked by the one rule
  (rule 24; a generic lambda as a template), and a call through the class (`Overload o{[](int)
  {...}, ...}; o(41)`, the overload-set idiom given lambdas) calls the chosen lambda on its base
  subobject (2026-11-06, templates/overload_set_of_lambdas); two that take the arguments alike are an
  ambiguous call. A lambda in a pack expansion's pattern is a closure per element, each of a type of its own, and its
  capture of the pack without `...` (`sumOf([&args] { return args * 10; }...)`) holds its own element; `[&args...]`
  holds every element, and `[&args]` outside an expansion is an error, the pack not expanded ([temp.variadic] 5;
  2026-12-02, templates/pack_expansion_of_lambdas_capturing_each_element,
  templates/capture_of_a_parameter_pack_without_ellipsis_outside_an_expansion_is_error). Until then the parser dropped a
  capture's `...`, both held every element, and the code generator built no such expansion (Unreal's TStaticArray,
  `TStaticArray{PerElement, [&Args] { ... }...}`). The type checker names the closure of element i by the instance's
  arguments and i, the same in the instance's walk and in the code generator's for that element, so that the closure
  built is the one a call deduced. Not yet: the evaluator runs no such expansion
  (templates/pack_expansion_of_lambdas_in_a_constant_expression), and the code generator builds no fold or expansion of
  the same pack in such a lambda's body (templates/pack_expansion_of_lambdas_expanding_the_pack_again): errors, both.
  A variable whose arguments are deduced keeps its declaration's const and volatile
  (`const Box b{1};` is a const Box<int>; until 2026-11-06 the const was dropped,
  templates/class_template_argument_deduction_keeps_const).
- **nullptr is the null pointer; the literal 0 is no pointer** (kovarex, 2026-11-04: "b is cleaner long
  term, and if we can convert it, I would prefer that, writing 0 instead of nullptr is not nice"; it
  replaced C++'s rule, kept from 2026-10-29 until the converter wrote nullptr, C's 6f248ebe). An integer
  0 of kpp's own sources that would become a pointer or member pointer without a cast is an error at
  the 0 itself: "the literal 0 is no pointer: write nullptr (design.md 4)" (an initializer, a member
  initializer, a brace list's element, an assignment, a comparison either way round, an argument, a
  return, a template's return; a constant that is 0 too, "an integer 0 is no pointer"). `take(0)` with
  `take(int)` and `take(Entity*)` is take(int). So of overloads C++ finds alike, one that would take a
  literal 0 as a pointer is no candidate while another remains (2026-11-06, following from this rule):
  `take(0)` with take(u64) and take(const char*) is take(u64), where C++ finds the two conversions
  alike and the call ambiguous (String's `s.replace(0, 0, "<")` beside its iterator overload,
  constructors alike). One that C++ prefers, its pointer conversion the better (`show(0)` with
  show(const char*) and show(Big), Big made from a u64), stays the choice, and its 0 is the error above
  (where the converter writes nullptr), never another overload's call. Imported C keeps C's rule (its 0
  and NULL are null pointers). Specs language/literal_zero_null_pointer,
  language/zero_literal_as_pointer_is_error, language/literal_zero_never_chooses_a_pointer_overload,
  language/literal_zero_for_a_better_pointer_overload_is_error,
  language/zero_as_pointer_in_member_initializer_or_brace_list_is_a_check_error.
- **A pointer converts without a cast only as in C++** (2026-10-31): to the same type with added
  qualifiers (at every level as [conv.qual] allows: `T* const*` to `const T* const*`), to `void*`
  from an object pointer, from a derived class to its base; a function or array to a pointer to it.
  Any other (`float*` to `int*`, `const int*` to `int*`, one function pointer type to another) is
  an error, in an initialisation, assignment, argument or return alike; imported C also converts
  to and from `void*`. Two pointers compare as their composite pointer type (a `const Derived*`
  against a `Base*` as a `const Base*`, moved to the base part). Placement new takes any object
  pointer as its place, a const one too (the library's containers of const elements construct
  into their storage so, where C++'s construct_at casts); over an object declared const, named
  visibly, it is an error (section 21). Specs:
  expressions/pointer_of_other_type_is_error, expressions/pointer_conversions_without_cast,
  expressions/function_pointer_of_other_type_is_error.
- **A C-variadic call is never format-checked** (2026-11-01, kovarex, section 14; it replaced
  "a printf-like call's format matches its arguments", decided 2026-10-31): kpp code prints through
  `print`/`toString`, the converter rewrites printf-family calls into them, and what stays variadic
  is a call at the C boundary or of a converted library's own variadic interface (trio, zlib's
  gzprintf, stb's writef), passed as written. Specs: language/variadic_with_own_format,
  language/variadic_calls_are_unchecked, language/printf_format_matching_arguments.
- **Grammar parseable without name lookup.** Three rules replace C++'s dependence on knowing
  what a name is:
  1. A statement that starts with a (qualified) name followed by `*`, `&`, `&&` chains and then
     an identifier is a declaration (`Foo* p;`); as an expression it would be useless anyway.
  2. `Type name(args)` is a declaration; `Type(args)` is an expression (no most vexing parse).
     Replaced by section 22 (2026-11-04): in a body `T x(...)` is a variable, at namespace and
     class scope a function; an object there is written `T x{args}`. (Until then, at namespace
     scope `T name(a, m);` with only names in the parentheses was an object when they were
     variables, decided by the resolver: spec language/object_declaration_from_variables, now
     written with braces.)
  3. `name<...>` is a template-id in type positions always. In expression positions it is one
     when one of its arguments can only be a type (a type keyword, `const`, a pointer, reference,
     array or function type, `decltype`, `typename`), whatever follows: `pi_v<float> * x`
     (decided 2026-10-29). Otherwise it is one when what follows the closing `>` cannot continue
     a comparison: `(`, `::`, `{`, `.`, `->`, `)`, `,`, `;`, `]`, `...`, `>`, or a binary operator
     that cannot start an operand (`==`, `!=`, `&&`, `||`, `?`, `/`, `%`, `|`, `^`, `=`, `<`,
     `<=`, `<<`, `<=>`). Anything else reads as comparisons (`a < b > c`, and `v<N> * 2` with a
     value as the argument): `(v<N>) * 2` is the template-id.
  4. `f(*p);` and `f(&x);` are calls. A parenthesised declarator is a declaration only when a
     parameter list or an array bound follows: `R (*f)(int)`, `T (&a)[3]`. Pointer and reference
     variables are written `T* p;`, never `T (*p);` (decided 2026-10-23, when `windows.h` showed
     that the C++ reading turns every `QueryPerformanceFrequency(&f);` into a declaration).
  5. `(f)(x)` is a call. `(T)(U)x` is two casts when `(U)` can only be a type (a builtin, a
     pointer, reference or const type, a template's instance): `(HANDLE)(long long)-1`, since no
     argument list is a bare type (2026-10-29). Imported C headers know their typedef names, so
     there `(HANDLE)(LONG_PTR)-1` is two casts as well. `(name) -x` (also `+x`, `*p`, `&x`) is a
     cast when the resolver finds a type of that name where it is written (finishIndex), else the
     operation. The names a function's blocks declare are known as the parser reads them, as a
     template's type parameters are, from the declaration to the end of its block (its case group,
     its statement): a local `using`, typedef, class or enumeration (or a lambda's or a for
     constexpr's type parameter) makes `(SizeType)-1` and `(uint32)(Unsigned)*p` casts, and a
     local variable, structured binding, a lambda's parameter or init-capture or a handler's
     parameter makes `(count) - 1` a subtraction, whatever names of the program are types: C++'s
     reading (2026-11-30, Unreal Engine's IndexOf; spec language/parenthesised_local_name_before_an_operator).
  No `typename` or `template` disambiguators (as in the proposal).
- **Types.** `bool`, `i8/i16/i32/i64`, `u8/u16/u32/u64`, `f32/f64`, `char` (UTF-8 code unit),
  pointers, references, arrays, `const`. The fixed-size names are what kpp code writes; each is
  one of C++'s types under another name: `i8` is `signed char` (`int8_t`), `u8` `unsigned char`
  (`uint8_t`), `i16`/`u16` `short`, `i32`/`u32` `int` (`int32_t`), `i64`/`u64` `long long`
  (`int64_t`), `f32` `float`, `f64` `double`; `size_t`/`usize` is `u64` (the integer names since
  2026-10-24, `f32`/`f64` since 2026-11-01). So a converted `f(int)` beside `f(int32_t)` is one
  function, as in C++.
- **Distinct fixed types, deprecate long** (kovarex, 2026-11-01: "Distinct fixed types, deprecate
  long"; it decides Q1 of "Targets and hosts" below). The integer types are C++'s, with C++'s
  identities and overloads:
  - `char`, `signed char` and `unsigned char` are three types (`char` stays signed on every
    target); `__int8` is `char`, as MSVC has it. `char8_t`, `char16_t`, `char32_t` and `wchar_t`
    are types of their own, each with its own template instances: `wchar_t` is as wide and as
    signed as the target's C wchar_t (Q2) but never the `char16_t` or `char32_t` of its size
    (`Ty::isWchar`; until 2026-11-06 it was `char16_t` itself on Windows and shared `char32_t`'s
    instances elsewhere, E's limits battery). `char32_t` promotes to `unsigned int`, as `int`
    cannot hold its values, the other character types to `int` (C++ [conv.prom] 2,
    `TypeTable::promoted`: the checker, codegen and overload ranking alike).
  - `int`, `long` and `long long` are three types, `unsigned long` and its siblings likewise. So
    `f(int)` beside `f(long)` is two overloads, `X<int>` and `X<long>` two instances, `1L` a
    `long`, `int` to `long` an integral conversion (no promotion: a `short` promotes to `int`
    only), and the usual arithmetic conversions rank `long` between `int` and `long long` (on
    Windows `1u + 1L` is `unsigned long`, since `long` cannot hold every `unsigned int`).
  - `long` is C's type, for C interop only: imported headers, `extern "C"` declarations and blocks
    (a binding's aliases and C struct mirrors go there too), and the standard library's overloads
    that cover it (`toString(long)`, as `std::to_string` has). Its size follows the target's C ABI:
    32 bits on Windows, 64 on LP64 targets (`TypeTable::longBits`, set from the target).
    Elsewhere it is deprecated, as all of C's integer names are (section 13: `kpp
    --c-type-warnings`). kpp code writes `i32`/`i64` and `f64` for `long double`.

  Specs language/integer_types_are_distinct (the overloads, identities, literals and conversions
  of every C++ integer type, against clang's and MSVC's output for the same program) and
  language/c_type_names_outside_extern_c_warn. In the converted game (factorio-in-kpp, 2026-11-01, IR
  compared function by function with the names normalised) one call chose another overload, a fix:
  `toStr(int8_t)` (Util/ToStr.hpp, `std::to_string` of a signed char, which C++ promotes to int)
  called `toString(char)` and wrote a character; it now writes the number. Otherwise `signed char`
  parameters, which were `char`, are `int8` in the IR's names, and `Vector<signed char>` beside
  `Vector<char>` (two instances, as in C++) are new. The game writes `long` in 86 places outside
  extern "C", 40 of them in the DX11 COM interfaces.
- **Grammar rules' specs:** rule 1 language/declaration_statement_by_first_tokens, rule 2
  language/no_most_vexing_parse and language/object_declaration_from_variables, rule 3
  templates/variable_template_id_before_operator and language/template_id_or_comparison, rule 4
  language/call_statement_with_element_address, rule 5 language/cast_of_parenthesised_cast.
- **Declarations.** Functions, `struct`/`class` with methods, bases, constructors and
  destructors, `enum class` with methods, `using` aliases, global and local variables, `auto`.
  Simple templates (type parameters, full specialisation, `if constexpr`).
- **Statements and expressions.** The C++ set, with the proposal's rules: required `this.`,
  explicit by default, no implicit fallthrough, exhaustive `switch`, `?->` and `?:`.
- **C interop.** `extern "C"` declarations of functions and structs; those are the only
  externally linked names (nothing is mangled across kpp code, since everything is one program).
- **Not in v0:** exceptions, RTTI, virtual inheritance, `both_const`/`class_const`, typed
  unions (plain C unions exist, for interop), coroutines (`co_return`, `co_yield` and
  `co_await` are compile errors in kpp source: until 2026-11-06 they parsed as `return` and as nothing).

**Backend plan.** The compiler writes textual LLVM IR for the whole program and runs the
bundled clang on it (`clang -O2 program.ll`). This needs no LLVM development libraries on the
machine (only the clang binaries exist here) and keeps every codegen decision in kpp's own
code; moving to the LLVM C++ API in-process is a later optimisation. Names in IR are the
qualified kpp names with parameter types, quoted, so there is no mangling scheme to design.

## Running and testing kpp code (proposed 2026-10-30, thread G; the open choices are kovarex's)
The goal: write some kpp and see it run, and write tests for kpp code, with no ceremony. The test
syntax is already decided (8.6: `test "name" { }`, `check`, `require`); what follows is the rest
of the mechanism, what is done, and the choices left to kovarex (marked **Q**).

### How to use it (works on master since 2026-10-30)
Run a program: `kpp --run` builds it (only what changed since the last run) and runs it with
the arguments after the file; the exit code is the program's.
```
// hello.kpp
int main(int argc, char** argv)
{
  std::println("hello, ", argc - 1, " arguments");
  return 0;
}
```
`compiler\build\kpp.exe --run hello.kpp a b` prints `hello, 2 arguments`.

Test code: write `test` blocks next to the code (or in a file of their own) and run them with
`kpp --test`, with the files or directories to build. A normal build skips the tests, and the
file's `main` is left out of a test build.
```
// square.kpp
int square(int x) { return x * x; }

test square
{
  check(square(3) == 9);
  check(square(-2) == 5);    // fails: square.kpp:7:3: check failed: expected 5, but was 4
  require(square(0) == 0);   // a failed require ends the test
}
```
`compiler\build\kpp.exe --test square.kpp` prints each failure as above, `failed: square.kpp >
square` after a test that failed, and `1 test, 1 failed`. The exit code is 0 when every test
passed and 1 otherwise. Arguments after `--` go to the runner: `kpp --test src -- --filter
square` (a part of "file > name"; `*` matches anything), `-- --list`, and `-- --report -` (a JSON
line per test, for tools). Compiler options go before `--run` or `--test`: `--release`,
`--msvc-diagnostics`, `--no-server` (build without the compile server, which both use by
default). When the build reports an error, nothing runs. A small program or test takes about
0.15-0.17 s from the edit to the result, under 0.02 s when nothing changed.

### What exists (surveyed 2026-10-30 on 7f3e55c)
- **Running a snippet** is two commands: `kpp --exe out.exe file.kpp`, then `out.exe`. The
  program is built with the whole standard library (59 files; the front end takes 0.04 s of it).
- **The spec suite** (`compiler/tests/spec.cmd`, `run_spec.py`): one program per construct,
  compiled, run, stdout compared with `.expected`; headers `// spec:`, `// pending:`, `// error:`,
  and now `// run:` / `// exit:` (built and run in one step through `kpp --run`). It checks
  output, not assertions: it is the compiler's specification, not a test framework for kpp code.
- **`compiler/tests/run_tests.cmd`**: the same shape for `tests/run/*.kpp`, plus the access,
  determinism and incremental checks.
- **The converted game's unit tests** (`programs/factorio/tests.cmd`): UnitTest++ converted to kpp
  with the game, built into one `factorio-test.exe` with `--keep-going --stub-missing`, 9006
  tests passing (2026-10-29); `suites.py` runs one suite per process because a stub or a failed
  assertion ends the process.
- **The standard library has no tests of its own**; the spec suite's `library` area exercises it.
  `programs/kpplex` is a program with a timing script, no tests.
- **8.6 was not implemented**: `test "name" { }` was a parse error, and a parse error at namespace
  scope did not fail the build, which is why `kpp/tests_in_compiler` showed as passing. Since
  2026-10-30 the build fails (ad7671d, thread A; `language/namespace_scope_parse_error_fails_build`),
  the spec suite fails any snippet whose build printed an error whatever its exit code, and so do
  `--run` and `--test`.

### Latency today (2026-10-30, PC-PRACOVNA, other threads building at the same time: noisy)
The 10-line program (`fib` into a `Vector<int>`, `println`), PowerShell `Measure-Command`, six
rounds each, median (range):

| From the edit to the output | `kpp --exe`, then the program | `kpp --run` | `kpp --server --run` |
|---|---|---|---|
| file edited | 0.33 s (0.29-0.38) + 0.07 s | 0.47 s (0.44-0.78) | 0.61 s (0.53-0.81) |
| nothing changed | 0.30 s (0.28-0.33) + 0.07 s | 0.31 s (0.25-0.63) | 0.07 s (0.03-0.16) |

Where an edited build's time goes (`kpp --exe` without `--quiet`): the front end 0.03-0.05 s over
the 59 files, codegen 0.02 s, clang -O0 of the one changed module 0.12-0.27 s, the link
0.17-0.39 s: clang and the link are 80-90% of it. Two findings for the owners of the server
(thread A) and the link (thread B): the compile server's rebuild after an edit is slower than a
new process's (0.42-0.60 s against 0.29-0.38 s for `--exe`; clang and the link both slower in the
server), and a freshly linked 10-line executable takes 0.06-0.09 s to run (likely the virus
scanner reading the new file). A small test costs the same build: until 8.6 exists a test is a
snippet with asserts, 0.3-0.5 s from the edit to the result.

### (a) `kpp --run` (done 2026-10-30)
`kpp [options] --run SOURCE [program arguments]` builds SOURCE (a file or a directory) with the
options before `--run`, runs it with the arguments after SOURCE, and returns the program's exit
code; when the build fails, the compiler's errors and exit code. The executable and its module
objects live in `%TEMP%\kpp-run\<name>-<hash of the source's path and the options>\`, so the next
run rebuilds only the changed module and nothing is written next to the source. Every thread's runs
share that cache, which came to 734 directories and 191,078 files on 2026-11-03, when the kernel's
record of each cached file filled its pool: since then a run builds with `--modules 4` unless its
options name `--modules` (some 15 files a directory, against some 385 at kpp's default), and the
cache keeps the 100 most recently used directories. A run holds its directory's `lock` file open,
deletable by no one else, from before its build until its program ends, and the time of last use is
that file's; the cleanup, at the end of each run, deletes a directory only while it holds its lock
file alone (a run that finds it held waits, then makes the directory again), and one from before the
lock file only once it has been unchanged for an hour (tests\runcache.ps1). `--no-run` among the
options builds only and names the executable (`kpp --run: built PATH (not run: --no-run)`; NAME.exe,
NAME alone for Linux and FreeBSD, as a project's build/CONFIGURATION/NAME is); a
program for another `--target`, which this machine does not run, is an error without it, before
any build (2026-11-04: CI builds the libraries' tests for FreeBSD with `kpp --target freebsd
--no-run --test` and runs them in a FreeBSD VM). The build is a
kpp process of its own (a build ends its process when done), a client of the compile server: it
starts the server when none runs, and the server stops after an hour idle (one per kpp binary,
directory and argument list; 25-48 MB each for small programs). `--no-server` among the options
builds in that process instead, which the spec suite does so that it leaves no servers behind.
At first the server lost after an edit (above); since 6812a62 (thread A: the server's tools share
one console) it wins every time, so it is the default since the same day. Paired, interleaved, 8
rounds each, the 10-line program and the small test of (b), 2026-10-30 on a quiet machine:

| From the edit to the result (median, range) | default (server) | `--no-server` |
|---|---|---|
| `--run`, file edited | 0.147 s (0.143-0.156) | 0.174 s (0.171-0.185) |
| `--run`, nothing changed | 0.018 s (0.018-0.021) | 0.173 s (0.171-0.183) |
| `--test`, file edited | 0.168 s (0.165-0.181) | 0.179 s (0.176-0.185) |
| `--test`, nothing changed | 0.018 s (0.018-0.019) | 0.178 s (0.173-0.181) |

Spec snippet: `kpp/run_command`.
**Q1, decided (kovarex, 2026-11-06): no implicit run.** `kpp --run hello.kpp` is the form for a
snippet, `kpp new` and plain `kpp` for a real program, and no build.kpp is generated for a single
file. A bare file would clash with several sources (`kpp a.kpp b.kpp` keeps compiling both), and a
file starting with `#!` run as a script is not planned. `kpp hello.kpp` stays the front end's
statistics pass. `kpp --run hello.kpp a b` means the same in a project's directory (docs/build.md,
"The commands").

### (b) Native tests: the rest of 8.6
- **Declaration** as 8.6: `test name { ... }` at namespace scope or in a class. The name is a
  string (an identifier since 8.7); two tests of one name in one program are a compile error (not yet). A test's full name
  is its file's path as the build names it (later its package, "Code packages") and its name:
  `core/Vector.kpp > push_back grows`.
- **Checks.** `check(expr)` records a failure and continues; `require(expr)` records it and ends
  the test. The message is in the compiler's error format, so editors jump to it:
  `file:line:column: check failed: v.size() < 3 (4 < 3)`: the expression text and, for a
  comparison (`==`, `!=`, `<`, `<=`, `>`, `>=`), both operands' values when `toString` or a
  `str()` method can say them (the text alone otherwise). A failed `==` whose values print says them
  alone, its right side the expected value and its left what it was: `check failed: expected 3, but
  was 2`, without the expression (kovarex, 2026-11-21 and 2026-11-22; `--report` keeps it). A value
  that is text (a string, a `StringView`, C text) is quoted, its quotes, backslashes and line breaks
  escaped: `expected "abd", but was "abc"`, among a call's values too;
  `--report` lists the values unquoted. The same values then go into `assert` messages (7.2's "operand
  values: later"). Inside a test, a failing `assert` or `release_assert` fails the test (the
  runner's `kpp_assert_failed` ends the test by throwing, section 9).
- **One command.** `kpp [options] --test ROOTS... [-- runner arguments]` builds the tests under
  ROOTS into one test executable (in `%TEMP%\kpp-run\`, as `--run` does) and runs it; `--tests`
  (8.6) stays the build-only switch, with `--exe`, for a binary to keep or debug. In a test build
  the program's `main` is left out and the runner is the entry point. The standard library's tests
  run only when a root names it. Without `--tests` or `--test`, the parser skips test declarations:
  they cost nothing.
- **The runner** (its arguments after `--`, or on the test executable): `--filter TEXT` (a
  substring of the full name, `*` matching anything; repeatable), `--list` (the tests, no run),
  `--report FILE` (below), `--jobs N` and `--durations FILE` (below; the test executable starts its processes). One line per failure and `failed: <full name>`
  after a failed test, then a summary: `12 tests, 1 failed`. The exit code is 0 when all pass, 1 when one failed, the compiler's when the
  build failed. **Q2 is settled by 8.7** (2026-11-06): `--filter` replaces 8.6's `--run-test <name or
  file>`; it matches the full name, and `--suite`, `--skip-suite` and `--tag` select beside it.
- **Isolation and parallelism.** **Q3 is settled by 8.7** (2026-11-06; its
  question 2 decides how `--exit-on-failure` acts under `--jobs`): by default the tests run in worker processes, as many as the hardware
  threads (1 to 64, then the program's `testsWorkers`, as `-i`'s a), no more than the selection's
  suites, and a selection of one suite in this process (kovarex, 2026-11-17: agents ran the game's
  9,536 tests one after another, about 15 minutes against 93 s at 32); `--jobs 0` runs them one after
  another in this process (a crash ends the run and is reported as that test's; a debugger's
  breakpoints hold); `--jobs N` schedules suites, or with `--durations` tests, over N processes of the same executable, and a crash fails only
  its test (the process is started again for the rest of its share), which is what `suites.py` does
  by hand for the converted UnitTest++. No threads inside one process: tests may use globals. A suite
  does not wait for its dependencies, as Factorio's `--fork` does not: the processes share nothing,
  and the output is said in the suites' order, so `(after failures in: A)` and the root failures
  come out the same; with `--exit-on-failure` it waits, so that a failure in a dependency stops the
  run before its dependents (2026-11-07: waiting always made the game's tests take the longest
  chain, ManualBuilding to Simulations, 203 of 234 s of one run). Without `--durations` whole suites
  go, the most tests first. With `--durations FILE`, an earlier run's `--report` (each line's
  `"test"`, `"suite"` and `"seconds"`), each test goes on its own, the longest first, as Factorio's
  `--fork` splits by its cached test times (ForkLogic::buildForkTasksFromCachedRuntimes), so a long
  suite's tests run in several processes at once; a test the file does not name counts its suite's
  seconds per test the file names, else the file's seconds per test (2026-11-07: whole suites stopped
  at Simulations, the longest; by test the floor is the longest test, Migrations.EntityRemovals).
  With `--exit-on-failure` suites stay whole, the longest first by the file's seconds for their tests
  plus their longest chain of dependents. `tests.cmd --shards N` keeps the report of the last run that
  passed as the next one's `--durations`. Measured on the game's 9,501 tests (2026-11-07, factorio-in-kpp
  5176c864e, two binaries of one tree, master's runner and per test, in a quiet window, interleaved ABCCBA,
  each run's load under 4% before it, `--durations` an earlier run's report): at 16, per test 34.3 and
  34.3 s against whole suites (`--durations`) 60.6 and 60.9 s and suites.py `--shards 16` 67.0 and 66.2 s;
  at 32, per test 28.4 and 28.3 s against 63.8 and 63.3 s and 60.5 and 60.8 s. At 16 it is the even
  share, 448 s of tests over 16 processes plus a worker's setup (simulated 33.0 s, no tail); at 32 each
  test runs on an SMT thread (655 s of tests in all, Migrations.EntityRemovals 15.5 s against 8.6 s),
  so the floor is that test. Measured before tests went on their own on the game's 9,501 tests
  (2026-11-07, factorio-in-kpp 9dae92d21, one binary, interleaved, each run after 20 s of load under
  10%): `--jobs 16 --durations` 61.5 and 61.2 s against suites.py `--shards 16` 67.8 and 69.8 s;
  at 32, 65.1 and 64.2 s against 61.6 and 64.8 s; without `--durations` (most tests first) 59.0 s at
  16. Both are at the floor: Simulations alone takes 54 s, and a worker's `testsSetup` about 5 s
  (C's 92.7 and 120.1 s at 16 waited for the dependencies). How: the first process runs
  `testsSetup` (the generators need it) and selects; then the N workers start once, with the program's
  `testsWorkerArguments()` (2026-11-17: they started before the first process's `testsSetup`, which
  left the hook nothing to read, and the game's workers needed `--write-data` given), each runs its
  own `testsSetup`, and the first process runs no test and gives
  each idle worker the first suite in that order that may start, over a pipe. The workers send back what each test said, and the first
  process says it in the order of the suites, `failed:` lines, report and summary, so the output is
  the same whichever finished first (what a test prints itself goes straight to the shared stdout).
  A crash is `failed: S.t (it crashed: exit code 3)`, `"status":"crash"` in the report; a process that
  ends between tests with a suite in hand has nothing to blame, and the rest of the suite goes on.
  `testWorker()` is the worker's number from 1, 0 in the first process and in a run in one process, for what
  processes must not share, such as a directory a hook writes to.
- **The converted UnitTest++.** Q4 is answered (kovarex, 2026-11-06): the converter (thread C)
  turns `SUITE`, `TEST`, the fixtures, `DEPENDENCY`, the generators and the check macros into
  native suites, tests and `require`, and the game's tests run under the native runner with its
  hooks (8.7). Until 2026-11-06 they stayed UnitTest++,
  converted as they are.
- **Spec snippets stay** output comparisons: they specify the compiler (the pass/pending table);
  tests check kpp code. Each test construct (declaration, check values, require, the failure
  format, filtering) gets its spec snippet first, as every feature does.

### (c) Visual Studio (thread E) and the IDE (thread F)

Find All References on a virtual function lists its own uses, those of what it overrides and those of what overrides it, so a call through the base is listed on an override; a sibling's override and an overload are not (kovarex, 2026-11-09).
Both drive the same command line and read the same machine-readable report; neither parses the
human output.
- **Discovery**: `kpp --test ROOTS -- --list --report -` writes one JSON object per line,
  `{"test":"core/Vector.kpp > push_back grows","file":"C:/.../Vector.kpp","line":120}`. Listing
  needs only the front end (no codegen, no link), so it can run on every save; today `--list`
  runs in the built test executable, and a listing from the front end alone comes later.
- **Running**: `--report FILE` (`-` for stdout) writes per test `{"test":...,"file":...,"line":...,
  "status":"pass"|"fail"|"crash","seconds":...,"failures":[{"file":...,"line":...,"column":...,
  "kind":"check"|"require"|"assert","expression":"v.size() == 3","values":["2","3"]}],
  "output":"..."}` and last `{"summary":{"tests":12,"failed":1,"notRun":0,"seconds":0.004}}`
  (notRun since --exit-on-failure; `"status"` is also `"not run"`; seconds in the summary since
  2026-11-10). Running one
  test from an editor's gutter is `--filter` with its full name. Built on 2026-10-30: everything
  above except `output` (`seconds` and the `crash` status came with --jobs); `kind` may also be `exception` (an
  exception left the test). Spec snippet kpp/test_report.
- **Visual Studio**: the Test Explorer needs a test adapter (thread E's extension) running the two
  commands above; a failure's file, line and column open the source. A project's "Start Without
  Debugging" is `kpp --run`; debugging builds with `--exe` (or `--tests --exe`) and starts the
  executable under the debugger. Compile errors already reach the Error List through
  `--msvc-diagnostics` (456eda1, docs/build.md); check failures are in the compiler's error
  format, so the same option shows them there without the adapter.
- **The IDE (thread F)**: the same JSON; with the persistent compiler, the IDE's server answers
  `--list` from the build it already holds.

### How it is built (done 2026-10-30, thread G)
1. `--run` and `--test`: `compiler/src/run.cpp`; `main.cpp` hands them over before anything else.
2. The parser (A's file, `parseTest`): with `config::tests` (set by `--tests`), `test "name" { }`
   becomes a function `void __kpp_test_<name>__<file hash>_<n>()` (static in a class; the
   debug information names it `Suite::name()`, docs/debugging.md) and a function
   `void __kpp_test_registered_<...>() { __kppRegisterTest(&__kpp_test_<...>, "name"); }` that runs
   at startup in its place among the globals' constructors (`[[__kpp_startup]]`, which the parser
   alone writes; until 2026-11-22 a variable whose initializer registered the test, which a compile
   server could not add or remove: a test added built the program from scratch). `<n>` counts the
   tests of that name in the file, so a test added leaves the others' names. Its caller location is the test's, which gives the
   file and line. So there is no table to generate, and a test in a class or a namespace needs
   no qualified name. In a test's body, `check(cond);` and `require(cond);` are assert statements
   (`AssertStmt::testKind` 1 and 2). A comparison `a OP b` becomes `__kppEqual(a, b)` (or
   `NotEqual`, `Less`, `LessEqual`, `Greater`, `GreaterEqual`); when the comparison fails, the
   call keeps the operands' text for the message. Operands no operator compares are the check's
   error, at its line (`no operator== between DragBuildInfo and const char[14]`): the checker types
   `a OP b` there (`Walker::checkTestComparison`), and neither the runner's text nor its helpers'
   names show (kovarex, 2026-11-21). The program's `main` is renamed. Without
   `config::tests`, the parser skips the declaration.
3. Codegen (B's file, a dozen lines): a failing check calls `kpp_check_failed(file, line, column,
   text, kind)` and goes on. For a require, the call may throw (an invoke), so the test's objects
   are destroyed.
4. The runner is kpp source the driver adds as one more file, `<tests>.kpp`
   (`compiler/src/tests.cpp`), as it adds `<config>`: its `main`, `kpp_check_failed`, a
   `kpp_assert_failed` that fails the running test, and the comparison templates. The standard
   library is untouched.
5. Not yet: a compile error for two tests of one name, leaving the standard library's
   tests out of a program's run (it has none yet).

Latency of a small test (one `test` with a loop and two checks, `kpp --test fib.kpp`, six rounds
on 2026-10-30, other threads building): 0.34 s median from the edit to the summary (0.32-0.69 s),
0.27 s with nothing changed (0.25-0.45 s). Again after `--test` began reading the build's output
for errors, the machine quieter: 0.22 s median after an edit (0.20-0.40 s), 0.19 s with nothing
changed (0.16-0.26 s). Cold (the cached objects deleted before each round), on a heavily loaded
machine: 2.3 s median (1.5-2.8 s); in the same rounds, warm after an edit 0.91 s (0.46-1.69 s) and
warm unchanged 0.87 s (0.31-1.36 s). The load decides more than the build does; a cold run builds
the standard library's modules once.

## Targets and hosts (decided 2026-10-31; the design proposed by thread B, Q1 to Q6 kovarex's)

**Decision (kovarex, 2026-10-31):** "kpp will have to work obviously in all reasonable platforms, so
windows/mac/linux is minimum." kpp.net, the website and library registry written in kpp, is hosted
on NearlyFreeSpeech.NET, which runs FreeBSD. That decision has two axes:

- **Targets:** what kpp emits and links for. The minimum is Windows x64 (the default), Linux x86-64
  and arm64, macOS arm64 (Apple Silicon) and x86-64, and FreeBSD x86-64 for kpp.net.
- **Hosts:** where kpp itself (C++20) builds and runs. That is Windows and Linux (done 2026-11-06,
  stage 5 below) and macOS (kovarex, 2026-11-13: "kpp running on macOS itself is still planned it was
  just postponed, we can do it now"; stage 9 below).

On both axes Windows stays the default, with its output unchanged: the game, the tests, and the IR
byte for byte unless a difference is shown to be a fix.

**This stage (kovarex, 2026-11-06; "Roadmap" has the stages):** macOS as a host moves to under
consideration, not decided. Building every target, macOS included, on Windows and Linux is enough
for this stage, so macOS as a target stays planned. macOS as a target moved to stage 2 on
2026-11-10 (kovarex; "Roadmap"). macOS as a host was taken up on 2026-11-13 (kovarex; stage 9 below),
for Factorio's Mac developers.

**Order (proposed):**
1. Linux x86-64: the most tooling, CI runners, and the closest to FreeBSD. It is also testable on
   this machine (WSL).
2. FreeBSD x86-64.
3. macOS arm64, with Linux arm64 alongside: one AArch64 lowering serves both.
4. macOS x86-64.

| Target | Triple | Object, linker | C calling convention | Exceptions | Oldest system (Q6) | Tested on |
|---|---|---|---|---|---|---|
| Windows x64 (default) | `x86_64-pc-windows-msvc` | COFF, lld-link | MS x64 | SEH (today's) | Windows 10 | this machine, CI |
| Linux x86-64 | `x86_64-unknown-linux-gnu` | ELF, ld.lld | SysV AMD64 | Itanium tables, kpp's personality | glibc 2.31 (Debian 11, Ubuntu 20.04) | WSL here, CI ubuntu |
| FreeBSD x86-64 | `x86_64-unknown-freebsd14` | ELF, ld.lld | SysV AMD64 | the same | FreeBSD 14 | NFS, or a FreeBSD VM (Q3) |
| Linux arm64 | `aarch64-unknown-linux-gnu` | ELF, ld.lld | AAPCS64 | the same | glibc 2.31 | CI ubuntu arm64, qemu-user in WSL |
| macOS arm64 | `arm64-apple-macosx11.0.0` | Mach-O, ld64 (or ld64.lld) | Apple's AAPCS64 | the same, compact unwind | macOS 11.0 | CI macOS arm64 (Q5) |
| macOS x86-64 | `x86_64-apple-macosx10.15.0` | Mach-O, ld64 | SysV AMD64 | the same | macOS 10.15 | CI macOS x86-64 (Q5) |

### What exists (surveyed 2026-10-31 on a52cb2a8)

- **Codegen is mostly target-neutral.** It writes one triple and data layout
  (`x86_64-pc-windows-msvc`, `e-m:w-...`). A hello world's IR with only those two strings changed
  to `x86_64-unknown-linux-gnu` and `e-m:e-...` compiles with VS's clang 19, links with gcc and
  prints its line under WSL (Ubuntu, glibc 2.39).
- **What is Windows-only in the emitted code:**
  - exceptions: SEH funclets, `__C_specific_handler`, `RaiseException`, a filter function per
    `try`;
  - the runtime's stderr through `__acrt_iob_func` (8 places);
  - one `dllimport`;
  - the CodeView module flag;
  - the `wmain` entry;
  - COMDATs on every shared definition (`$x = comdat any`), which ELF has and Mach-O does not;
  - the link line: lld-link's `/OPT`, `/ENTRY`, `/INCLUDE`, `legacy_stdio_definitions` and the
    Windows libraries (main.cpp `linkFlags`).
- **The front end fixes Windows' C types:** `long` is 32 bits and `wchar_t` 16
  (resolver.cpp `case Kw::wchar_t_`, "Windows LLP64"), and the printf format check assumes LLP64.
- **The C import** runs `clang -E` with clang's default target, which reads MSVC's and the UCRT's
  headers.
- **The standard library** calls Win32 through `stdlib/core/Win32.kpp` (namespace `win32`) and
  the UCRT's C functions. Thread, Time, Filesystem, Error and SharedPtr use them. Its 32-bit
  atomics are declared with `long`. Filesystem and WString are UTF-16 (wchar_t). The library has
  93 lines with a plain `long` and 120 with `wchar_t`; the game (kpp2, 4,126 files) has 232 and
  394.
- **Classes by value:** every call passes a class argument as a pointer to a copy and returns a
  class through a hidden slot, extern "C" functions included. For C functions that is MS x64's
  rule only above 8 bytes, where MS x64 passes 1, 2, 4 and 8-byte structs in a register. That gap
  exists on Windows today.
- **kpp as a host program** uses Win32 in its sources (lines matching Win32 APIs):
  - server.cpp 49: named pipes and processes;
  - codegen.cpp 22: threads with 1 GB stacks, an SEH guard against stack overflow,
    `TerminateProcess`;
  - lsp.cpp 16, convert.cpp 14, run.cpp 13, project.cpp 11, resolver.cpp 6, parser.cpp 5, main.cpp
    4 and source.cpp 4. source.cpp finds clang through vswhere.

  CMakeLists.txt has MSVC flags and `/STACK`. The test entry points are `run_tests.cmd` and
  `spec.cmd`; the other tests are PowerShell scripts and the spec runner is Python.
- **The toolchain on this machine:** VS's clang 19.1.5 ships `ld.lld` and `ld64.lld`. WSL2 runs
  Ubuntu with glibc 2.39, gcc and clang: Linux binaries can be run and tested here.

### 1. The target model

- **`--target <name or triple>`** with the short names `windows`, `linux`, `linux-arm64`,
  `freebsd`, `macos` (arm64), `macos-x64`. The default is the host's own platform, which is
  `windows` on Windows. The driver keeps one Target record:
  - triple and data layout;
  - the object format;
  - the C type sizes and plain `char`'s signedness;
  - the C calling convention and the exception model;
  - the debug-info format;
  - the linker and its flags, and the sysroot or SDK;
  - the standard library's platform directories.

  The target is part of the compile server's key, the C import cache's key and the object hashes.
- **In build.kpp:** `project.target = "linux";`, or `exe.target` for one executable, and on the
  command line `kpp --target linux`. The program sees it as `config::os` (`windows`, `linux`,
  `freebsd`, `macos`), `config::arch` (`x86_64`, `arm64`) and `config::posix`, the same way
  `config::debug` crosses over (section 12).
- **What differs, and what this proposes:**

| | Windows (today) | ELF, Mach-O, AArch64 | Proposal |
|---|---|---|---|
| Calls between kpp functions | kpp's convention: a class through a pointer to a copy, the result slot after `this` | the same | Unchanged everywhere. Scalars get the platform's convention from LLVM's `ccc` and the triple, with no codegen change. A class result keeps its slot after `this`. On AArch64, LLVM's `sret` attribute puts the slot in x8 for C functions only. |
| `extern "C"` calls with a struct by value | the pointer to a copy (wrong at 8 bytes or less) | SysV: classified into INTEGER/SSE registers up to 16 bytes, larger on the stack (`byval`). AAPCS64: up to 16 bytes in x0-x7, a homogeneous float aggregate of up to 4 members in v0-v3, larger through a pointer to a copy, a result in memory through x8. | A C ABI lowering per target in codegen (MS x64, SysV, AAPCS64), for calls to C and for kpp functions C calls back. It fixes Windows' small-struct gap too. Specs for each size class on every target. |
| Varargs | LLVM lowers the calls; `va_list` is `char*` | SysV: `__va_list_tag[1]`. Linux AArch64: a 32-byte struct. Apple arm64: every variadic argument on the stack, `va_list` is `char*`. | LLVM lowers the calls for each triple. `va_list` comes from the target's headers through the C import. kpp defines no C variadic functions. |
| `long` | 32 bits | 64 bits in C (LP64) | Q1 below (decided): C's size on each target. |
| `wchar_t` | 16 bits, UTF-16 | 32 bits | Q2 below. |
| plain `char` | signed | unsigned on Linux AArch64, signed on Apple arm64 and x86-64 | kpp's `char` stays signed on every target (kpp's meaning does not change with the target). An imported C `char` is the same type; a C function that relies on unsigned `char` sees the same bits. |
| `long double` | = double | x87 80-bit on x86-64 SysV, 128-bit on Linux AArch64, = double on Apple arm64 | kpp's stays double. An imported C function whose signature has `long double` (by value, through a pointer or a typedef) is an error where the C type differs, at each call and each use of its address (codegen's useFunction, 2026-11-05; the call was made as double(double) until then, silently). So is a C function that a kpp declaration names (`extern "C"`) and no kpp body defines (2026-11-09: such a call was silent until then, `fabsl(-2.5)` -2.5 on Linux). The library's strtold is kpp's own, strtod's value, on every target. |
| Bit fields | MSVC's rules | SysV's (Itanium): a unit straddles less, and types of different sizes may share one | The target's C rules for every class (a struct shared with C must match). Windows is unchanged. Specs on each target. Done 2026-11-05 (section 9's bit field paragraph); a polymorphic base's tail padding stays unused (Itanium reuses it for C++, which kpp does not share classes with). |
| Memory ordering | x86's: stores are seen in order | AArch64 is weakly ordered | The library's atomics are LLVM atomics with explicit orderings, so they hold. Lock-free code that relies on x86's ordering through plain loads and stores is a bug on AArch64. The library is audited for it in the AArch64 stage. |
| Symbol names | quoted IR names (`@"twice(int32)"`), C names unmangled | the same names are valid in ELF and Mach-O; Mach-O prefixes `_`, which LLVM adds through the data layout's `m:o` | Unchanged in the IR. No `dllimport` off Windows. |
| COMDAT | `linkonce_odr` with `comdat any` | ELF has COMDATs. Mach-O has none (LLVM rejects them) and coalesces weak definitions instead. | Emitted on Windows and ELF, left out on Mach-O. The shared definitions stay `linkonce_odr` or `weak_odr`. |
| TLS | `thread_local` globals, lazily built per thread | ELF TLS; Mach-O's TLV descriptors (`__tlv_bootstrap`); both through LLVM | Unchanged. |
| Global constructors | `llvm.global_ctors` | `.init_array` on ELF, `__mod_init_func` on Mach-O, from the same IR | Unchanged. Destructors at exit: kpp_atexit, on Mach-O `__cxa_atexit` as on ELF. |
| Entry | `main`, or `wmain` (the game) | `main`, with UTF-8 `argv` | `wmain` is Windows-only. Done 2026-11-06: on Windows a `main` that takes arguments is entered through a generated `wmain`, which makes the C runtime's wide `argv` UTF-8 (WideCharToMultiByte; the narrow one is the ANSI code page's), the link naming `wmainCRTStartup`; an argument holding a lone surrogate, which has no UTF-8 form, ends the program before `main` with a message naming it (as a path holding one throws: kovarex, 2026-11-06). `getenv` is UTF-8 too: on Windows it is the stdlib's, not the C runtime's (FilesWindows.kpp; an import of stdlib.h leaves it to the stdlib, as any library function of the same parameters), reading the wide environment (`_wgetenv`) into a UTF-8 copy kept until the variable changes; a value holding a lone surrogate throws SystemError, as a path does. C code linked in (`--lib`) keeps the C runtime's, and a program's own `extern "C"` declaration of getenv is a link error on Windows (the stdlib's definition takes its symbol, which the C runtime has). `kpp --run` passes the program's arguments on as UTF-8 too. A program with `main` and `wmain` is entered at `main`, as the C++ linkers choose. `main` is C++'s `int main()` or `int main(int argc, char** argv)` (`wmain`'s `wchar_t**`) and nothing else: another form (one parameter, the environment's third, a `void` result) is an error, as is an `extern "C"` main; a namespace's `main` is an ordinary function. |
| Debug info | CodeView | DWARF (on macOS, `dsymutil` collects it into a .dSYM) | One module flag per target. |
| Signing | none needed | macOS arm64 runs only signed code | ld64 and ld64.lld sign ad hoc on arm64 by default. A program shipped to others needs a Developer ID signature and notarization (packaging, thread E). |
| The runtime's stderr and errno | `__acrt_iob_func(2)`, `_errno()` | `write(2, ...)`; `__errno_location()` on glibc, `__error()` on FreeBSD and macOS | The runtime's few calls go through the platform layer (3). |

- **Q1, `long`: decided** (kovarex, 2026-11-01, "Distinct fixed types, deprecate long"; the kpp v0
  section's "Types" has the rule): `long` is a distinct type with C++'s overload behaviour, for C
  interop only, as wide as the target's C `long` (option (b) for its size), and deprecated in kpp
  code, which writes the fixed-size names. The options as they were put:

  On LP64 targets (every target but Windows), C's `long` is 64 bits:
  - **(a) kpp's `long` stays 32 bits everywhere.** C's `long` follows the target: the C import
    types an imported header's `long` as 64 bits on LP64, and hand-written bindings say `CLong` or
    `CULong` (stdlib/clib: int32 on Windows, int64 elsewhere). A kpp program means the same on
    every target, and the library's 93 lines and the game's 232 stay right. The cost is that kpp's
    `long` differs from C's off Windows, so code ported from POSIX C must use `CLong` for C's.
  - **(b) `long` follows the target's C.** This matches C and C++. Code that meant 32 bits (the
    library's atomics, MSVC code like the game's) changes meaning off Windows, so the converter
    would map MSVC's `long` to `int32_t`, and portable code must not say `long`.
  - **(c) No `long` in kpp.** It is an error, leaving int, int64_t and the rest, plus `CLong` for C.
    The converter maps it, and so must the 93 library lines.

  **Recommended: (a).** kpp's types mean one thing everywhere, and only the C boundary follows the
  platform, which is where the difference lives. It is needed before the first target's C import:
  `ssize_t`, `off_t` and `time_t` are `long` in glibc's, FreeBSD's and Apple's headers.
- **Q2, `wchar_t`: decided** (kovarex, 2026-11-01): (a), the target's C size; UTF-8 String is the portable text.
  - **(a)** `wchar_t` is the target's C `wchar_t` (16 or 32 bits), for interop only.
    The library's portable text is UTF-8 (String). The UTF-16 APIs (WString, conversions) exist on
    Windows only, and a path's native form is per platform, as in std::filesystem: UTF-16 on
    Windows, UTF-8 bytes elsewhere.
  - **(b)** `wchar_t` is 16 bits everywhere. C's `wchar_t` then differs off Windows, and kpp code
    that passes one to a C function there is wrong.

  The game's 394 lines are Windows code.

### 2. Exceptions: one front end, two lowerings

The semantics of section 9 hold on every target:
- The search is two-phase: the handler is found before anything unwinds.
- A handler matches through the thrown type's descriptor and its bases, with the base offset
  applied.
- The objects between the throw and the handler are destroyed in order.
- A destructor that throws while unwinding terminates.
- An uncaught exception prints its type and message from the search, the throw site on the stack,
  then calls the terminate handler and aborts.
- Descriptors, the record a handler owns, `throw;`, and the current-exception stack are the same.

- **Windows keeps SEH**, unchanged.
- **Every other target uses the Itanium model's zero-cost tables.** The unwind information is
  `.eh_frame` on ELF, and compact unwind with `__eh_frame` on Mach-O; LLVM writes both. A call
  that may throw is an `invoke` whose unwind edge goes to a `landingpad`. LLVM writes the LSDA from
  the landing pads' clauses: the call-site table, the action table, and a type table of pointers to
  kpp's type descriptors.
  - **The personality** is kpp's own, `__kpp_personality_v0`, a runtime function codegen emits as
    IR text (as it emits `kpp_throw` today). It works over the platform unwinder's `_Unwind_*`
    API: libgcc_s on Linux and in FreeBSD's base system, and libunwind in macOS's libSystem.
    - Phase 1 walks the LSDA. A catch clause matches when `kpp_eh_offset` (the base search SEH's
      filters use today) finds the clause's descriptor among the thrown type's bases.
    - Phase 2 installs the landing pad with the record and the clause's selector.
    - **Two phases, the types matched in phase 1** (kovarex, 2026-11-03, against a proposal to match
      in the landing pads and raise again from each one): "we need to be able to report crashes
      like that". An exception nobody catches, and one leaving a noexcept function, end the program
      through the terminate handler from the search itself, with the throw site still on the stack
      (for a crash report, and later a dump), and a debugger sees one throw. C++ leaves both to the
      implementation ([except.terminate]); kpp unwinds nothing before terminate. (Windows today
      unwinds first: its `@main` catches everything and reports in the handler. Reporting from the
      SEH filter instead, during the search, is the same change there, and changes Windows' IR.)
    - **noexcept** (2026-11-03): an exception leaving a noexcept function terminates, on every
      target. Before this, it passed through, its frames unwound and the caller's handler took it,
      Windows included (spec language/noexcept_violation_terminates_at_the_throw, pending).
  - **`throw`** allocates `{_Unwind_Exception header; object; descriptor; destructor}` and calls
    `_Unwind_RaiseException`.
  - **Not `__gxx_personality_v0`:** that would need C++ `std::type_info` objects and a C++ runtime's
    `__cxa_*` (libcxxrt, libsupc++, libc++abi). kpp's personality keeps kpp's descriptors and links
    only the unwinder. On x86-64 and AArch64 the personality is the same code.
- **The lowering is split along one interface.** codegen's EH has three parts:
  1. Which calls become invokes, and what each unwinds through (the destruction state and the
     innermost `try`). This part is model-neutral and stays as it is.
  2. The pads:
     - SEH: `catchswitch`/`catchpad`/`cleanuppad` funclets, filter functions, and destructors
       through `kpp_destroy_unwinding` (a funclet holds no invoke).
     - Itanium: one landing pad per (destruction state, `try`). It runs
       `landingpad {ptr, i32} cleanup catch ptr @desc...`, then the cleanups inline (a destructor
       that may throw is an invoke to a terminate pad), then dispatches on the selector
       (`llvm.eh.typeid.for`) to the handlers, the enclosing `try`'s dispatch, or `resume`.
  3. Entering and leaving a handler: `kpp_eh_begin`, `kpp_eh_end` and `kpp_eh_rethrow` on the
     same record, with the unwind header in front of it.

  The plan is an `EHLowering` interface in the Emitter (the pad for a state, begin and end a
  handler, rethrow, the throw call), with SEH's as today's code moved and Itanium's new. The
  Windows IR is checked byte-identical by the spec suite's IR and the game's module hashes before
  and after.

### 3. The standard library's platform layer (with thread C)

- **The portable files keep the kpp API.** Thread, Time, Filesystem, Error, the streams, and the
  new sockets call a `platform::` namespace of thin functions:
  - threads (create, join, id, sleep, yield, the processor count);
  - a mutex and a condition variable as storage of the target's size;
  - the monotonic and system clocks;
  - files: open, read, write, seek, close, stat, directory iteration, rename, remove;
  - the environment;
  - processes: spawn, wait, exit;
  - sockets: socket, bind, listen, accept, connect, send, recv, poll, close, getaddrinfo;
  - the last error and its message.
- **Implementations:**
  - `stdlib/platform/windows/` holds today's Win32 and UCRT code, moved.
  - `stdlib/platform/posix/` uses pthreads, `clock_gettime`, open/read/opendir, `environ`,
    `posix_spawn` and BSD sockets.
  - `stdlib/platform/linux/`, `freebsd/` and `macos/` hold the differences: the errno accessor,
    and the layouts and constants of `struct stat`, `dirent`, `sockaddr`, `pthread_mutex_t` (40
    bytes on glibc x86-64, 8 on FreeBSD, 64 on macOS), `O_*`, `SOCK_*` and the errno values. These
    come from the C import of the target's own headers where the importer manages, and are
    hand-written where it does not.
- **How a file picks its platform:** by directory. The driver adds `stdlib/platform/<os>` and its
  parents (`posix` for linux, freebsd and macos) for the target. There are no file-level
  conditionals. A small difference inside portable code is `if constexpr (config::os ==
  Os::windows)`, and an API that exists on one platform only (UTF-16 paths) is
  `conditional(config::os == Os::windows)`.
- **Order:** sockets and threads first, which the web server needs (thread I collects the
  website's needs). Then files, time, the environment and processes.
- **As built (thread C, 2026-11-03):** the platform files are picked by the file-level
  `requires config::platform == ...` kpp already had (stage 1's split, below), not by
  directories the driver adds: `stdlib/platform/PlatformWindows.kpp` (`== Platform::Windows`),
  `PlatformPosix.kpp` (`!= Platform::Windows`), `PlatformLinux.kpp` and `PlatformFreeBSD.kpp`.
  `platform::` so far:
  - `steadyNanoseconds`, `systemTicks` (100 ns since 1970), `fastCounter` (RandomDevice's seed),
    `sleepFor`, `yield`: QueryPerformanceCounter, GetSystemTimePreciseAsFileTime, Sleep and
    SwitchToThread on Windows; `clock_gettime`, `nanosleep` and `sched_yield` elsewhere
    (CLOCK_MONOTONIC is 1 on Linux, 4 on FreeBSD).
  - `errnoLocation`: `_errno()`, `__errno_location()`, `__error()`.
  - `setTerminate` is kpp's own on every target since 2026-11-04 (core/Error.kpp, an Atomic, one for
    the program; it was the UCRT's per-thread `set_terminate` on Windows). The exception runtime
    calls it through `kpp_terminate_handler`.
  - Threads and locks (Thread.kpp, SharedPtr.kpp): `Lock`, `SharedLock` and `Condition`, and
    `startThread`, `joinThread`, `detachThread`, `currentThreadId`, `processorCount`. On Windows
    Lock and SharedLock are one SRW lock (one pointer, as before), Condition a
    CONDITION_VARIABLE. Elsewhere they are a `pthread_mutex_t`, a `pthread_rwlock_t` and a
    `pthread_cond_t` of the C library's size (glibc 40, 56 and 48 bytes; FreeBSD a pointer each),
    zeroed, which both C libraries take for the static initializers, and destroyed with their
    owner (FreeBSD allocates them on first use). A timed wait's deadline is on the realtime clock,
    pthread_cond_t's default. A thread's id is its `pthread_t` (`pthread_self`), the processor
    count `sysconf(_SC_NPROCESSORS_ONLN)`.
  - Files (Filesystem.kpp; `stdlib/platform/FilesWindows.kpp`, `FilesPosix.kpp`): a file's
    information (`FileInfo`: type, permissions, size, write time), a directory reader, the
    absolute and canonical paths, the current and temporary directories, space, and creating,
    removing, renaming, copying and the permissions. Windows' calls are as before. Elsewhere they are
    stat and lstat, opendir and readdir (each entry lstat'ed), realpath, getcwd and chdir,
    statvfs, mkdir, rmdir and unlink, C's rename, a copy through fopen with the source's mode, and
    chmod, with the path in UTF-8. struct stat, statvfs and dirent are read at their C library's
    offsets (glibc's and FreeBSD's differ). A path stays wide text (UTF-32 there), with `/` the
    one separator and no root name.
  - Stage 4 is done: no library snippet fails to build for FreeBSD for the library's Win32 or
    UCRT calls any more.

### 4. Toolchains: what links for each target, from each host

- **Linux and FreeBSD targets.** clang with `--target` and ld.lld from any host:
  `clang --target=x86_64-unknown-freebsd14 --sysroot=<root> -fuse-ld=lld`.
  - **The sysroot** is the target's headers and libraries:
    - FreeBSD: the base system's `base.txz` for the version NFS runs (`usr/include`, `lib`, and
      `usr/lib` with crt1.o, libc, libthr, libm and libgcc_s), about 180 MB unpacked.
    - Linux: the host's own root on a Linux host. On Windows, WSL's Ubuntu
      (`\\wsl.localhost\Ubuntu`) is a glibc x86-64 sysroot, or the link runs inside WSL. For arm64,
      Ubuntu's `arm64` multiarch packages or a Debian arm64 sysroot.
  - **The C import** runs `clang -E --target=... --sysroot=...` on the target's headers. glibc's,
    FreeBSD's and Apple's headers use GNU extensions the importer must accept or drop
    (`__attribute__`, `__extension__`, `__restrict`, inline functions, `__builtin_va_list`, Apple's
    availability attributes and `__asm` renames). They are measured in the Linux stage.
    - FreeBSD's add more: clang's nullability qualifiers (`_Nonnull`, `_Nullable`), C99's
      `restrict` and C11's `_Noreturn`, which the importer drops. They also put
      `__attribute__((aligned(N)))` after a member's declarator, which the member takes.
    - glibc's are read with `_GNU_SOURCE`, as g++ and clang++ read them for C++ (libstdc++ needs
      it; 2026-11-05): the declarations C++ code on Linux is written against, GNU's own functions
      (`pthread_setname_np`, which the game's Linux code calls) and GNU's variants where POSIX has
      another (`strerror_r` returning the text, a `char*`).
    - What the importer still cannot read is never a silent wrong declaration:
      - a declaration it skips whole is not declared;
      - a struct or union whose body it could not read in full is an error where a use needs its
        layout (a pointer to it needs none);
      - an enum with an enumerator whose value it could not read is not declared, none of its
        enumerators.
    - Before this, FreeBSD 14.3's ucontext_t imported as 360 bytes, not 880 (2026-11-03).
- **macOS targets.** Built on Windows and Linux, in stage 2 since 2026-11-10 (kovarex), as "any host
  builds any target" has it (2026-11-02): ld64.lld and the SDK's headers and stubs, the SDK supplied by
  each user (Q7). Running them takes CI's macOS runners (Q5).
- **Windows target from another host:** lld-link and the Windows SDK's import libraries and UCRT
  headers. That is not needed for the minimum: Windows builds on Windows.
- **Finding the toolchain:**
  - Windows: today's vswhere search.
  - Linux and FreeBSD: `clang` and `ld.lld` on PATH, or an LLVM release directory.
  - macOS: `xcrun --find clang`.
  - Everywhere: `KPP_CLANG`, and a `--sysroot` or build.kpp's `project.sysroot`; without one, the
    sysroot beside kpp, `sysroots\freebsd-x86_64` or `linux-x86_64` (a release brings FreeBSD's:
    docs/build.md, "Installing"; 2026-11-04).

  One clang major version is supported per release (19 today).
- **Testing per target:**
  - Linux x86-64: WSL here, and CI's ubuntu runners.
  - Linux arm64: CI's ubuntu arm64 runners, or qemu-user in WSL with an arm64 sysroot.
  - macOS: CI's macOS runners, arm64 and x86-64 (Q5).
  - FreeBSD: kovarex's NFS site over SSH (a test bundle and a script that runs it and reports), a
    local FreeBSD VM (Hyper-V is in Windows 10 Pro), or a FreeBSD VM in CI (cross-platform-actions
    runs one on Linux runners) (Q3).

  The spec runner takes `--target` and a runner command (`wsl`, `qemu-aarch64`, `ssh host`) for
  targets that do not run on the host. The Windows-only snippets (Win32, UTF-16, SEH-specific) are
  marked.

### 5. The host: kpp on Linux and macOS

kpp is C++20, built with clang. Its Win32 uses come in four kinds:
- threads with large stacks and a guard against stack overflow;
- processes and pipes;
- the compile server's channel;
- paths and finding tools.

The proposal is a small host layer, `compiler/src/host.hpp/.cpp`, with one implementation for
Win32 and one for POSIX (Linux, macOS; FreeBSD for free):
- `runWithStack(size, fn)`:
  - Win32: CreateThread with a reserved stack.
  - POSIX: `pthread_attr_setstacksize`.
- `guardStackOverflow(fn)`, the codegen's guard:
  - Win32: `__try` on `EXCEPTION_STACK_OVERFLOW`.
  - POSIX: a SIGSEGV handler on `sigaltstack` that checks the fault against the thread's guard
    page, reports, and `_exit`s, as the Windows guard does.
- `spawn(command, arguments, stdout and stderr files or pipes)`, `wait`, `kill`:
  - Win32: CreateProcess.
  - POSIX: `posix_spawn`.

  This replaces `system()` and `_popen` with argument vectors, so quoting stops being per-shell.
- `executablePath()`:
  - Win32: GetModuleFileName.
  - Linux and FreeBSD: `/proc/self/exe`, or sysctl `KERN_PROC_PATHNAME` on FreeBSD.
  - macOS: `_NSGetExecutablePath`.
- `processId()`, `temporaryDirectory()`, `environment(name)`, `cpuCount()`.
- The server's channel:
  - Win32: a named pipe.
  - POSIX: a Unix domain socket in the user's runtime directory.

  Both carry the same protocol (server.cpp).

Builds and tests:
- CMakeLists.txt gets non-MSVC flags (`-Wall`, an 8 MB main stack through `ulimit` or a thread of
  its own). It is configured with clang and Ninja on every host.
- The test entry points become cross-platform: `run_tests` and `spec` as PowerShell 7 (`pwsh`,
  which runs on all three) or Python scripts, keeping the `.cmd` files as one-line wrappers on
  Windows.
- CI adds ubuntu and macOS jobs that build kpp and run the portable tests.

**Who does what (proposed):**
- **Thread B (this thread):** the targets, the driver and the toolchain (main.cpp's link lines and
  target record, source.cpp's tool discovery), codegen including its host uses (threads with big
  stacks, the stack guard), and `host.hpp` itself, which codegen and the driver need first.
- **Thread A:** the server's channel and processes (server.cpp) on host.hpp.
- **Thread E:** build.kpp's target settings, `kpp`, run.cpp, project.cpp and generate.cpp, the test
  scripts, CI, and packaging (signing and notarization on macOS).
- **Thread F:** lsp.cpp's processes and pipes.
- **Thread C:** the standard library's platform layer, with B for the runtime's few calls.
- **The converter (convert.cpp)** reads the Factorio sources and can stay Windows-only until
  needed.

All of this goes through the coordinator.

### Stages (each landed with specs, the Windows IR checked unchanged)

1. **The target model and Linux x86-64 hello world:**
   - `--target`, the triple and data layout, no `dllimport`, the entry, the runtime's stderr,
     DWARF;
   - the ELF link (clang and ld.lld with a sysroot, or WSL's).

   A spec builds, links and runs hello world under WSL.
2. **The portable subset of the spec suite on Linux x86-64:**
   - the runner's `--target` and runner command, and the Windows-only snippets marked;
   - the C ABI lowering for structs by value (SysV, and MS x64's small structs);
   - `long` and `wchar_t` as Q1 and Q2 decide;
   - the C import with `--target` and a sysroot.
3. **Exceptions on Itanium tables:** the personality and the lowering. Every exception spec runs
   on Linux, and the Windows IR is unchanged.
4. **The platform layer on POSIX:** the Win32 code moves behind `platform::`. POSIX threads,
   mutexes, condition variables, time and sockets come first, then files, the environment and
   processes.
5. **The host layer:** kpp builds and runs on Linux (WSL here, CI ubuntu), with A, E and F.
6. **FreeBSD x86-64:** its sysroot, its headers' constants and structs, its errno, and a test
   bundle run on FreeBSD. kpp.net's server can be built from here on.
7. **AArch64:** the AAPCS64 and Apple C lowerings, Linux arm64 (CI or qemu), and the memory
   ordering audit.
8. **macOS arm64, then x86-64:** Mach-O (no COMDATs, ld64.lld, ad-hoc signing, compact unwind), built
   on Windows and Linux, and CI macOS jobs that run the result. kpp hosted on macOS is not part of
   it (under consideration, 2026-11-06).

### Stage 1 as built (2026-11-01)

- **The target model.**
  - `--target windows|linux|freebsd`, or a triple (target.hpp). The other names say which stage
    brings them.
  - `--sysroot DIR`.
  - The program sees the target through the `config::platform` that already existed (`Platform`
    gained `FreeBSD`), not a new `config::os`. `--config platform=` must agree with the target.
- **What codegen emits for the target:**
  - its triple and data layout;
  - DWARF instead of CodeView;
  - the runtime's stderr: glibc's `stderr`, FreeBSD's `__stderrp`;
  - no `wmain` entry (a program with only `wmain` is an error off Windows).

  The driver compiles with `--target` and links with ld.lld, the sysroot, `--gc-sections`, `-lm`
  and `-pthread`. A release build is ThinLTO through ld.lld (`--thinlto-jobs`,
  `--thinlto-cache-dir`).
- **Until stage 3:** off Windows no call unwinds, so a `try`'s handlers are never reached. A
  `throw` writes out the program's output, then `exception of type T thrown: message (exceptions
  do not unwind on this target yet ...)`, then aborts.
- **Refused loudly, until stage 2:**
  - an `extern "C"` function with a struct by value;
  - a C header import.
- **The standard library's first platform split:**
  - `clib/CStdioWindows.kpp`, `CStdioLinux.kpp` and `CStdioFreeBSD.kpp` define stdin, stdout and
    stderr. Each is chosen by the file-level `requires config::platform == ...` kpp already had,
    which may serve the platform layer instead of directories.
  - Library functions that call Win32 or the UCRT (`_errno` in `stod`, Filesystem, Thread) link
    only while unused: a program for Linux that calls one fails to link, by name.
- **A sysroot for Linux** came from WSL's Ubuntu (`tools/sysroot/linux-from-wsl.sh`, glibc
  2.39); since 2026-11-04 it is Debian 11's, glibc 2.31 (`tools/sysroot/linux.ps1`, Q6), which
  targets.ps1 makes, or makes again over a copy of WSL's, with no WSL needed. Its link takes 0.03 s. The WSL root itself is no sysroot: ld.lld cannot follow
  `\\wsl.localhost`'s symbolic links, and the attempt took 16 s.
- **Test:** `tests/targets.ps1` in run_tests:
  - Windows: hello world, and an uncaught exception's report;
  - FreeBSD: the IR, and an ELF object for FreeBSD (OS ABI 9);
  - Linux: debug, release and `--debug-info` builds run under WSL, and the uncaught throw.

  The Linux part is skipped without WSL.
- **Windows' IR** over the 906 spec snippets, with one standard library on both sides: 29
  snippets are byte-identical. The other 869 differ only in the uncaught-exception report, a fix
  found on the way:
  - It read Exception's message (a String) as a heap pointer. A message of up to 22 characters is
    stored in the object itself, so it crashed (0xC0000005 after the type).
  - It now flushes the program's output first (abort wrote no buffer out, so a line printed before
    the throw was lost when stdout was a file).

  The new standard library files renumber the lambdas after them (`__lambda_<file>_<n>`), which
  changes names only.
- **Seen on the way, Q1's:** `clib/CStdio.kpp` declares `fseek` and `ftell` with `long`, which is
  64 bits in glibc's C.
- **The spec suite on Linux** (`spec.cmd --target linux`, built here and run under WSL, 2026-11-01):
  819 pass, 3 pending, 72 failing, 14 skipped.
  - Skipped: the `run:` and `test:` snippets (kpp runs those on this machine), and 4 marked
    `// target: windows`:
    - MSVC's `%I64u` and LLP64's `%ld` (glibc reads `%I64u` as its `I` flag and a width of 64);
    - a file that requires the Windows platform;
    - the UCRT's declarations;
    - `__ImageBase`.
  - Two snippets print the platform and have a `.linux.expected`.
  - Every failure is a later stage's:
    - 39 import C headers (stage 2);
    - 16 link library functions that call Win32 (stage 4);
    - 17 throw, which aborts (stage 3).

### Stage 2, the C calling convention for structs by value (2026-11-01)

- **Calls of C functions** (`extern "C"`, or an imported header's) pass and return a struct by value
  as the target's C does (codegen's `cPassing`):
  - **MS x64:** a struct of 1, 2, 4 or 8 bytes is one integer, both ways. Others are a pointer to a
    copy and a result slot, as before.
  - **SysV x86-64:** a struct of up to 16 bytes goes in one or two registers by its eightbytes,
    INTEGER where an integer or pointer lies, SSE where only floats do (`float`, `<2 x float>`,
    `double`). That holds while enough registers are left; otherwise the whole struct goes on the
    stack (`byval`), as clang does. Larger, packed or unaligned ones go on the stack, and their
    results through the slot.

  The `declare` lines carry the same types. A kpp *definition* of a C-callable function that takes
  or returns a struct where C passes it differently is an error until it is needed.
- **Spec:** interop/c_structs_by_value, against clang's C for every size class both ways,
  including registers running out. It passes on Windows and on Linux.
- **Before, on Windows**, every struct went as a pointer to a copy, which is MS x64's rule only
  above 8 bytes:
  - Windows IR over 908 spec snippets: only the new one differs.
  - The game: one call differs, `SetConsoleCursorPosition(HANDLE, COORD)`. COORD is 4 bytes, so
    the console cursor went to a pointer's bits; it is now passed in a register.

- **Narrow integers (2026-11-07, thread I; a silent wrong answer until then):** where the target's C
  reads a char, short or bool from its whole 32-bit register (SysV x86-64 as clang reads it, and
  Apple's arm64 as its ABI says; not MS x64, not Linux's AAPCS64), the caller extends such an argument
  and the callee such a result (LLVM's `signext`/`zeroext`, by the type's sign; bool `zeroext`):
  - a C function's `declare` line has them on its narrow parameters and result, so every direct call
    extends;
  - a call through a function pointer extends its narrow arguments at the call (the callee may be C's;
    a kpp callee ignores the upper bits);
  - every definition extends its narrow result, so that a C caller of a kpp function, through a
    pointer too, reads it right; no definition counts on its narrow parameters being extended.

  Before, kpp passed them with garbage in the upper bits: on Linux a clang-compiled
  `widen(short, signed char, unsigned char)` gave 655355400 in a debug build and -4600 in a release
  one, not -30200. Spec interop/c_narrow_integers_extended (direct, through a pointer, and kpp's
  functions' results that C reads through pointers). The Windows IR is unchanged.

### Stage 2, the target's C headers (2026-11-01)

Done before Q1 and Q2 were decided; what changed with them is in the next section.
- **The C import** preprocesses with `--target` and `--sysroot` (both in the cache's key), and
  reads glibc's own `stdio.h`, `stdlib.h` and `string.h`. They give 20 parse errors (GNU
  extensions), ignored as Windows' are.
  - **`long`:** on an LP64 target each C `long` became `long long` in the imported text (`widenCLong`,
    gone with the next section: kpp's `long` is C's now).
  - **`va_list`:** clang's `__builtin_va_list` becomes SysV's `__va_list_tag[1]`, 24 bytes of
    register save area (`vaListForSysV`). Codegen's `va_start`, `va_copy` and `va_end` take its
    address, or the pointer a parameter holds, and `va_arg` is LLVM's `va_arg` there.
  - **`intrin.h`:** MSVC's header becomes clang's `immintrin.h` and `x86intrin.h` off Windows: the
    same SSE intrinsics.
- **`CLong` and `CULong`** (gone with the next section): C's long and unsigned long, int32 on Windows and int64
  elsewhere, in `clib/CWindows.kpp`, `CLinux.kpp` and `CFreeBSD.kpp` (the files once named
  `CStdio<platform>`, which also hold the standard streams). The library's C declarations with
  `long` now say `CLong`: `fseek`, `ftell`, `strtol`, `strtoul`, `lround`.
  - The import found the need itself: glibc's real declarations clashed with the library's
    32-bit ones ("the C function strtol is declared with two types").
  - Still `long`, which is Q1's: Win32's declarations (Windows-only, where long is 32 bits) and the
    library's own 32-bit atomics (`kpp_atomic_*32`).
- **printf's format check follows the target** (resolver.cpp's `setLP64`). On LP64, `%ld` takes
  64 bits, and MSVC's lengths (`%I64d`, `%I32d`, `%Id`, `%w`) are errors: glibc reads `I` as a
  flag and the digits as a width. A 32-bit `long` given to `%ld` printed garbage silently on Linux
  before.
- **Test:** `tests/targets.ps1` gained `imports.kpp`: `strtol("9000000000")` into a `CLong`,
  printed with `%ld`. It gives `2147483647 4` on Windows (32 bits, saturated) and `9000000000 8` on
  Linux. An `int` given to `%ld` is refused for Linux.
- **The spec suite on Linux:** 850 pass, 4 pending, 36 failing, 23 skipped.
  - Every failure is a later stage's: 16 links of library functions that call Win32 (stage 4),
    and 20 throws (stage 3).
  - Skipped as Windows' own: 9 more. Six import `windows.h`; the others use MSVC's
    `_byteswap_*`, `_BitScanForward`, `__cpuid` and `_alloca`.

### Stage 2, `long` and `wchar_t` as the target's C has them (2026-11-01, after Q1 and Q2)

- **Sizes:** `long` (D's distinct type) is as wide as the target's C long: `TypeTable::longBits`,
  64 on LP64 targets. `wchar_t` (the type, the keyword, `L'x'` and `L"..."`, in the resolver,
  the constant evaluator and codegen's literals) is the target's C wchar_t: `TypeTable::wcharBits`,
  a signed 32-bit int (UTF-32) off Windows, as glibc, FreeBSD and macOS have it; unsigned 16 bits on
  Windows. `GlobalScope::setLP64` sets both, and printf's `%ld`, for the target.
- **What follows from it:**
  - An imported header's `long` is kpp's `long` again (no `widenCLong`).
  - The library's C declarations say `long` again (`fseek`, `ftell`, `strtol`, `strtoul`,
    `lround`).
  - `CLong` and `CULong` are gone.
  - The library's `kpp_atomic_*32` are declared with `long`, but codegen sizes them by their
    names, so they stay 32 bits. Their declarations go with D's deprecation of `long`.
- **Test:** `imports.kpp` in tests/targets.ps1 prints `%ld` of `strtol("9000000000")`,
  `sizeof(long)`, `sizeof(wchar_t)`, and the C library's `wcslen` of `L"h\u00e9llo"` and of an
  emoji. Windows gives `2147483647 4 2 5 2` (the emoji is a UTF-16 surrogate pair); Linux gives
  `9000000000 8 4 5 1`.
- **Specs on Linux:** C++'s LP64 answers have a `.linux.expected`:
  - `integer_types_are_distinct`: 2147483648 is a `long`, `0xFFFFFFFFL` and `1u + 1L` are `long`,
    `1UL + 1LL` is `unsigned long long`, and `sizeof(long)` is 8.
  - `numeric_limits`: `Limits<wchar_t>::max()` is 2147483647.

  `pointer_bitwise_operator_is_an_error`'s expected error no longer names wchar_t's type. The suite
  on Linux: 855 pass, 3 pending, 23 skipped, and 37 failing, every one stage 3's (20 throws) or
  stage 4's (17 Win32 links).
- **Seen on the way:** `sizeof(L"ab")` was a pointer's 8 on every target; since 77aaaa1a it is C++'s
  array size, its code units and the null (spec language/sizeof_string_literal).
- **An imported typedef of a name kpp builds in is kpp's type (thread B, 2026-11-05):** glibc and
  FreeBSD declare `int64_t`, `ptrdiff_t`, `intptr_t` and `ssize_t` as `long` and `uint64_t`,
  `size_t` and `uintptr_t` as `unsigned long` on LP64 targets (MSVC as `long long`). With `long` a
  type of its own, a C function taking `int64_t*` or `size_t*` refused kpp's `i64*` and `usize*`
  ("a pointer (int64*) does not convert to long*"), and kpp's own `int64_t` meant `long` wherever
  `stdint.h` was imported. Found building the game for Linux: SDL_StepUTF8's `size_t*`,
  glGetQueryObjecti64v's `GLint64*` (khrplatform's `int64_t`), 13 of Lua's calls. Now an imported
  header's typedef whose name kpp builds in (resolver's builtin names) is kpp's type when the two
  agree in width and signedness: the same C type on the target, so no call changes. One that
  differs in width stays the header's (glibc's 64-bit `int_fast32_t`), and C's `long` itself stays
  `long`. Windows' typedefs were kpp's types already. Spec
  interop/c_import_fixed_width_typedefs_are_kpps (the same output on every target).
- **GCC's builtins and cpuid.h (thread B, 2026-11-05):** clang declares GCC's builtins itself, so
  no header does, and C code calls them (29 calls in the game's `#ifdef __GNUC__` branches, glibc's
  inline functions). The import declares the ones C code calls: `__builtin_clz`, `__builtin_ctz` and
  `__builtin_popcount` with their `l` (the target's C long) and `ll` forms, `__builtin_bswap16`,
  `32` and `64`, `__builtin_expect`, `__builtin_prefetch` and `__builtin_alloca`, and clang's rotations
  `__builtin_rotateleft8` to `64` and `__builtin_rotateright8` to `64` (2026-11-30: clang's ia32intrin.h's
  `__rolb` to `__rorq` call them, MinGW-w64's `_rotl64`); the code generator emits each as clang does,
  beside MSVC's intrinsics (gccBuiltin). cpuid.h's `__get_cpuid_max`,
  `__get_cpuid` and `__get_cpuid_count`, inline functions whose bodies are inline asm (which codegen
  refused then, and builds since 2026-12-01: "GCC's asm statement" below), are its cpuid instruction, as
  MSVC's `__cpuid` is: the game's SystemUtil on Linux; kpp's C++ back end writes that instruction and
  no asm statement of a program's. Specs interop/c_gcc_builtins,
  interop/c_gcc_rotate_builtins and interop/c_cpuid_header. `__builtin_constant_p(x)` (2026-12-05: macOS's
  libkern/_OSByteOrder.h writes OSSwapInt16(x) as `__builtin_constant_p(x) ? the constant's swap : _OSSwapInt16(x)`,
  which CoreFoundation's inline CFSwapInt16BigToHost calls: OpenTTD's font_osx.cpp, "codegen does not support a call
  that did not resolve yet") is 1 where x is a constant expression kpp folds, an integer's or a floating value's, and
  0 for any other value, x not evaluated, as clang decides it without optimizing (an optimizer may make clang's 1
  where inlining gave x a constant value: code that asks chooses between two ways to one value). Spec
  interop/c_builtin_constant_p.
- **GCC's atomic and memory builtins (2026-12-01, SDL3 on Linux):** SDL3's SDL_atomic.c and
  SDL_spinlock.c call GCC's `__sync_` and `__atomic_` builtins (`__sync_bool_compare_and_swap`,
  `__atomic_load_n`, ...), which clang declares itself, generic over the integer or pointer their
  first argument points to, as no C declaration could be; its SDL_memcpy, SDL_memmove and SDL_memset
  call `__builtin_memcpy`, `__builtin_memmove` and `__builtin_memset`. The import declares the memory
  ones beside the others, the C library's functions (llvm.memcpy, llvm.memmove, llvm.memset). The
  atomic ones are names the walker leaves undeclared without an error, as the SSE macros, and types
  a call to by what it gives (gcc_atomics.hpp: the type the first argument points to, bool or void);
  the code generator builds each as clang does (atomicBuiltin: cmpxchg, atomicrmw, an atomic load or
  store, a fence) on an integer or a pointer of 1, 2, 4 or 8 bytes. The __sync_ forms are
  sequentially consistent, but lock_test_and_set (acquire) and lock_release (release); the __atomic_
  ones take their memory order, one that is no constant as __ATOMIC_SEQ_CST, and an order the
  operation has none of (a load's release) is an error, where GCC warns and takes another. The
  generic forms that pass values through pointers (`__atomic_load`, `__atomic_compare_exchange`) and
  arithmetic on a pointer are "codegen does not support ... yet". Specs interop/gcc_atomic_builtins
  (each prints what clang 19 builds of the same code prints, at -O0 and -O2),
  interop/gcc_atomic_order_refused_is_error and interop/gcc_memory_builtins.
- **GCC's overflow builtins (2026-12-01, SDL3 on Linux):** SDL_stdinc.h's size checks, which
  SDL_calloc's callers reach, call `__builtin_mul_overflow` and `__builtin_add_overflow`; with
  `__builtin_sub_overflow` they are generic too, over their two operands' integer types and the one
  the third argument points to. Each gives whether the result, as if computed with integers of no
  bounds, does not fit there, and stores it there wrapped, whatever the types: the values decide.
  The walker types a call as bool (gcc_atomics.hpp's gccOverflow); the code generator builds it as
  clang does (overflowBuiltin): the operands, evaluated in order, extended to an integer that holds
  every value of the three types (clang's width rounded up to 8, 16, 32, 64 or 128 bits, which holds
  them as well), LLVM's operation with overflow on it, the result truncated to the third argument's
  integer, and the overflow of either. An operand that is no integer, a result through a pointer to
  const or to bool, are errors, as clang's; a product of more than 64 bits (`u64` times `i64`) is an
  error until it is built: clang multiplies mixed signs otherwise, where LLVM's 128-bit operation may
  call compiler-rt's __muloti4, which GCC's runtime has not. The fixed forms (`__builtin_sadd_overflow`
  and their kin) stay undeclared. Specs interop/gcc_overflow_builtins (each prints what clang 19
  builds of the same code prints, at -O0 and -O2) and interop/gcc_overflow_builtin_of_no_integer_is_error.
- **GCC's asm statement (2026-12-01, SDL3 on Linux):** SDL_cpuinfo.c reads the processor with GCC's
  asm statements (`pushfq` and `popfq` around the ID bit into an `=m` output, `cpuid` into `=a`, `=S`,
  `=c` and `=d`, xgetbv as `.byte 0x0f, 0x01, 0xd0`), and SDL_spinlock.c and SDL_timer.c pause with
  one; the parser skipped every asm statement and code generation refused it. Now the parser reads
  GCC's form after asm, __asm or __asm__: the qualifiers volatile, inline and goto, then in
  parentheses the template and after colons the outputs, inputs, clobbers and an asm goto's labels,
  each operand `[name] "constraint" (expression)`; a string of it is string literals alone (adjacent
  ones joined, as C joins them). The code generator builds it as clang 19 does (asmStatement), on
  x86-64 and on arm64: one call of LLVM's inline asm, with clang's template (`%N`, `%[name]` and a
  modifier's `%k1` as `$N`, `${1:k}`; `%%`, `%{`, `%}` and `%=`; `$` doubled; on x86-64 the dialects'
  `{ | }`), clang's constraints (simplified as SimplifyConstraint does, x86's a to D as `{ax}` to
  `{di}`, an output that allows memory by its address, a `+` output an input tied to it), the
  clobbers (each register checked against the target's names, none an operand's register) after the
  target's own (x86-64's `~{dirflag},~{fpsr},~{flags}`), and clang's attributes (a side effect where
  the statement is volatile or has no outputs, else memory(none) or memory(read) by what it reads);
  the register outputs stored after it, an input tied to an output of another size extended or the
  result truncated, and an integer constant input in its type. What clang refuses is an error with
  clang's message (an invalid constraint or lvalue, an unknown register, a template's bad `%`, an
  immediate out of range, an input tied to a smaller output the template names); an `i` or `n` input
  that is no integer constant is an error too, which clang leaves to LLVM (refused unless
  optimization made it one). What clang builds and kpp does not yet is "codegen does not support ...
  yet": asm goto, MSVC's `__asm` (which the parser skips), x86's flag outputs and its k, Y, W, s, C and
  G, arm64's z, U, Y, Z and S, the constraints E, F, p, V, < and >, a class or a bit-field in a
  register, an input tied to an output in memory, a float tied to an integer, the clobber "unwind".
  A template is an IR string with `@`, `%` and `!` written as `\XX`, as the module's text is scanned
  for globals', types' and metadata's names. kpp's C++ back end writes no asm statement of a
  program's (a known failure of the snippet there). Specs interop/gcc_asm_statements (each prints
  what clang 19 builds of the same code prints, at -O0 and -O2; its 51 asm calls are clang's IR, and
  arm64's forms were compared the same way), interop/gcc_asm_statement_clang_refuses_is_error,
  interop/gcc_asm_statement_forms_are_not_supported_yet and interop/gcc_asm_statement_malformed_is_error.
- **Function types of C's calling convention (thread B, 2026-11-05, after thread D's 088b6d2e).** A
  kpp function passes a struct by value as a pointer to a copy; a C function as its target's C does
  (MS x64: 1, 2, 4 and 8 bytes in a register; SysV: up to 16 bytes in registers by class, larger on
  the stack). A direct call knows which the callee is; a call through a function pointer did not, and
  passed the struct kpp's way to a C function: a silent wrong value (`-627068060` for 45 on
  Windows). Now a function type that takes or returns a class by value is of C's convention when it
  is a C function's (an imported header's, or extern "C" in kpp), or a C header spells it (a
  typedef's, a field's, a parameter's function pointer): TypeTable::function's cConvention,
  GlobalScope::Impl::withCConvention in declaredTypeOf. A call through a pointer to one is lowered as
  a direct C call is (codegen's callIndirectC), and it is another type than the function pointer type
  kpp code writes with the same signature: no conversion between the two, either way ("a pointer
  (extern C int32(S8)*) does not convert to int32(S8)*"), where the call would pass the struct as
  the function does not take it. kpp code holds such a pointer by `auto`, `decltype` or the header's
  typedef, and passes it to its own functions and templates (spec interop/c_function_pointer_parameter).
  A signature that passes no struct by value is one type for both conventions, so nothing else
  changes. No syntax is added: the type prints as `extern C int32(S8)`, without quotes, since a type's
  printed form is part of codegen's quoted LLVM names (with them, `@"callIt(extern "C" ...)"` was
  invalid IR). Specs
  interop/c_function_pointer_struct_by_value (8, 16 and 24 bytes, a header's typedef, pointers C
  filled in, on Windows and Linux), interop/c_callable_struct_by_value_through_pointer (D's, now
  passing) and interop/c_function_pointer_conventions_differ_is_error.
- **A kpp function's result slot and argument copies are `noalias` (2026-11-27, thread "Try vectorcall-style
  calling convention in kpp", the study's recommended step).** kpp's own convention stays a pointer to a copy and a
  result slot, but a definition's slot and each class argument's copy now carry `noalias` (a copy also `nocapture`),
  `dereferenceable` and the class's `align`, as clang's `sret` and `-fpass-by-value-is-noalias` give C++'s: both are
  objects no one else reaches during the call (the slot an object being initialized, a temporary or the caller's own
  slot; the copy made by argumentText). Only for trivially copyable classes (no destructor, no copy or move constructor
  of their own): a class whose copy constructor keeps `this` somewhere (IDConnector) may be reached another way.
  LLVM may then keep the fields in registers across the callee's other stores, drop the slot's dead zeroing, and
  in full LTO promote such an argument to values (ArgumentPromotion), which it never did while the callee wrote its
  result before reading its arguments. The declarations carry the same attributes (Signature::attributes:
  declarationText, the barrier's declarations). The calls written by hand with an object's address pass a copy to a
  by-value parameter (argumentCopy, language/by_value_operand_of_a_comparison_is_a_copy). Specs
  language/result_slot_is_an_object_of_its_own_release and argument_copy_is_an_object_of_its_own_release fail if a slot
  or a copy is ever the caller's own object.

### Stage 6, FreeBSD: the sysroot, the static link and the C import (2026-11-03)

kovarex: "for 4, we first need to support freebsd compilation, so the web can be in kpp" (4 being
kpp.net's deploy). Taken by the registry thread, B reviewing B's files.
- **The version (Q3, Q4):** NearlyFreeSpeech.NET runs FreeBSD 14.3-RELEASE (kovarex's
  `freebsd-version` there, 2026-11-03). The triple stays `x86_64-unknown-freebsd14`; the sysroot is
  14.3's.
- **The sysroot:** `tools/sysroot/freebsd.ps1` downloads 14.3's `base.txz` (kovarex's OK,
  2026-11-03: "it is ok to download the FreeBSD's official base system"; 210,362,720 bytes, from
  FreeBSD's archive, since download.freebsd.org no longer has 14.3, over http, its archive's https
  certificate naming another host). Its SHA-256 is pinned from the release's MANIFEST. The script unpacks `lib`, `usr/include` and
  `usr/lib` into `compiler/build/sysroots/freebsd-x86_64` (265 MB), replaces every link with a copy
  of its target, and strips the objects' and archives' debug sections: FreeBSD compresses them
  with zlib, and neither Visual Studio's lld nor llvm-mingw's is built with zlib. Windows' tar has
  no xz, so Git for Windows' `xz` decompresses. It takes 47 s.
- **Static by default:** a FreeBSD program links with `-static`. kpp.net's programs then need none
  of the host's shared libraries, and survive NFS's realm upgrades. The GENERIC kernel runs older
  releases' programs (COMPAT_FREEBSD*), so a 14.3 program keeps running on 15.
- **Test:** `tests/targets.ps1` links hello world for FreeBSD (debug, release, `--debug-info`,
  about 0.8 MB each) when the sysroot is there, and checks the ELF itself, since nothing runs it
  here: a 64-bit x86-64 executable (ET_EXEC), OS ABI 9, no interpreter and no dynamic section, and
  FreeBSD's ABI note (NT_FREEBSD_ABI_TAG, from the sysroot's crt1.o) saying 1403000. It also
  links `targets/cgi.kpp`, a CGI program on the http and mariadb libraries (net and url under
  them), 1.4 MB, checked the same way.
- **The C import** reads FreeBSD's own headers through `--sysroot`: stdio, stdlib, string, errno,
  unistd, fcntl, sys/types, sys/socket, sys/time, netinet/in, netdb, pthread, time, signal and
  wchar give 5365 declarations and 21 parse errors (ignored, as glibc's 20). FreeBSD's values come
  through, not Linux's: EAGAIN 35, AF_INET6 28, SOL_SOCKET 0xffff, SO_REUSEADDR 4, O_NONBLOCK 4,
  `sizeof(sockaddr_in6)` 28, `sizeof(pthread_mutex_t)` 8.
  The 21 are not harmless:
  - Five constructs give them: `_Nullable` and `_Nonnull` (struct __sFILE's function pointers,
    `sigset`, `sigwait`), `_Noreturn` (`abort`, `exit`, `_Exit`), `restrict` in a parameter
    (`pthread_mutex_init`, `pthread_rwlock_init` and others), `__attribute__((__aligned__(16)))`
    after a member (`mc_fpstate`, `sc_fpstate`), and `_Thread_local`. A dropped function or
    variable is an error where it is used.
  - A struct with such a member is laid out smaller than C's, silently: against clang, mcontext_t
    is 288 bytes and 8-aligned instead of 800 and 16, ucontext_t 360 instead of 880, and struct
    sigcontext 304 instead of 816. The same constructs do it on Windows: pending spec
    interop/c_struct_member_attributes. glibc's mcontext_t and ucontext_t match C.
  - FILE is the standard library's own opaque `_iobuf` (8 bytes) on every target, not the C
    library's struct (312 bytes on FreeBSD, 216 with glibc).
- **Found on the way:** an `extern "C"` variable declared in a scoped library had the library's
  scope in its name (http's `environ` linked as `http::environ`, on every target). A variable of C
  linkage now has C's name (kpp/extern_c_variable_in_library).
- **Found running the libraries' tests on Linux:** an uncaught exception whose message is longer
  than a small String printed the heap pointer's bytes instead of the message, on every target.
  The report read String's mark at byte 23, where the 24-byte String had it; String is 32 bytes
  since container sizes became 64-bit (85e03a9b), its mark at byte 31. The byte now comes from
  String's laid-out size (targets.ps1's uncaught, with a long message, on Windows and Linux).
- **The libraries' tests for FreeBSD** (2026-11-03): base64, bcrypt, html, json, markdown, net,
  sha256 and url build and link. http's and mariadb's do not link (the standard library's Win32
  calls, stage 4), and httpclient has no client off Windows yet. Run on Linux under WSL as the
  nearest POSIX, all of them pass since stage 3 (below); before it, each stopped at its first throw.
- **The spec suite for FreeBSD** (`spec.cmd --target freebsd`, 2026-11-03): every snippet built and
  linked for FreeBSD into `build\spec-freebsd`, a bundle with each program's expected output and a
  `run.sh` that runs them on FreeBSD and compares. Nothing runs FreeBSD here, so a snippet that
  links is "built": 916 built, 95 pass (the snippets that must not compile), 9 pending (the
  Windows suite's), 23 skipped, 19 failing (389 s):
  - 18 are stage 4's: the standard library's Win32 and UCRT calls (threads, time, filesystem,
    `_errno` in `stod`, `set_terminate`) do not link.
  - `interop/c_math_classification_macros`: FreeBSD's math.h makes `fpclassify`, `isnan` and
    `signbit` type-generic through C11's `_Generic` (`__fp_type_select`), which the C import does
    not turn into a call ("'fpclassify' is not declared"). On Linux the same snippet stops on the
    standard library's own `isnan` and `isinf` against glibc's declarations.
- **Not yet:** running anything on FreeBSD (a VM in CI, then one run on NFS), stage 3's exceptions
  (a throw aborts there as on Linux) and stage 4's platform layer.

### Stage 3, exceptions on the Itanium model (2026-11-03)

Linux and FreeBSD, as decided above (two phases, the types matched in phase 1). Windows is unchanged:
its IR for every spec snippet (1073) is byte-identical before and after.
- **The personality**, `__kpp_personality_v0`, is C in main.cpp (`itaniumRuntime`), compiled once
  per target into the import cache and linked into every program off Windows, as windows-gnu's
  `kpp_long_double` is. In C rather than IR text: it reads the LSDA (uleb128 and sleb128, the
  call-site, action and type tables), which is about 150 lines of C and would be about 300 of IR.
  - **Phase 1** matches each catch clause's descriptor with `kpp_eh_offset`. `null` is catch (...),
    and a zero entry is null in every encoding, pc-relative too.
  - **The empty exception specification** of a noexcept function ends the program in phase 1
    through `kpp_eh_terminate`, with the throw site on the stack.
  - **A call its function's table does not list** ends the program in phase 1 too, as C++ does:
    continuing would skip that frame's cleanups, silently (B's review).
  - **Phase 2** installs the handler's landing pad with the clause's index, and the other frames'
    pads for their cleanups with 0.
  - **Encodings:** the type table is udata4 in FreeBSD's static non-PIC link and indirect pcrel
    sdata4 with glibc, and the call sites are uleb128. Anything else aborts with a message.
  - **Exception class:** only kpp's exceptions ("KPP\0KPP\0") are caught. Another language's pass
    through the cleanups.
  - **Linking:** `kpp_eh_offset` and `kpp_eh_terminate` are weak there, and a program without
    exceptions drops the object (--gc-sections). Without `kpp_eh_terminate` (no throw of its own:
    another language's exception at a noexcept frame), the personality writes a line and aborts.
- **codegen** (`itaniumUnwindDestination`, `itaniumTry`, `finishExceptionRuntime`):
  - **Landing pads:** a call that may throw is an invoke whose landing pad has `cleanup`, the catch
    clauses of every try around it in the function (innermost first), and in a noexcept function's
    own body the empty filter. A lambda written there is not noexcept itself (B's review:
    language/lambda_in_noexcept_function_may_throw), nor is a helper emitted while it is. The pad keeps the exception and the selector in two slots and goes on to a
    chain of plain blocks destroying what the call leaves, shared as SEH's cleanup pads are.
  - **Try:** its dispatch compares the selector with each handler's `llvm.eh.typeid.for` in order.
    The handler it finds takes the exception into its record (`kpp_eh_enter`); with none, the
    chain goes on outward, to the enclosing try or to `resume`.
  - **Handlers** are plain code: `kpp_eh_end` frees the unwinder's header too, and leaving a
    handler is a branch.
  - **A destructor that throws** during a cleanup is invoked with a landing pad of the empty filter,
    so the program terminates in phase 1.
  - **Throw:** `kpp_throw` puts the object, its descriptor and its destructor after the unwinder's
    32-byte header and calls `_Unwind_RaiseException`. When that returns (no handler),
    `kpp_eh_terminate` prints "unhandled exception of type T: message" from the throw site, then
    calls the terminate handler `setTerminate` installed, if any, and aborts if it returns
    (2026-11-04). The handler is read through the standard library's `extern "C"
    kpp_terminate_handler` (core/Error.kpp), as the runtime is IR text and names no kpp
    function; without the standard library (--no-std) there is none. With no memory for the
    header, it says so and aborts.
- **The unwinder:** FreeBSD's static link takes it from libgcc_eh (LLVM's libunwind in 14.3), and
  glibc's from libgcc_s. kpp's functions have unwind tables by default (they are not `nounwind`).
- **Found on the way:** the first personality took a pc-relative zero, catch (...)'s, for an
  offset. So catch (...) never matched with glibc: the inner `throw;` specs aborted.
- **Spec** (`spec.cmd --target linux`, under WSL): every exception snippet passes in debug,
  release and debug-info. The 21 failing are the known ones: stage 4's Win32 links, the long double
  and `_Generic` math headers, and LLVM's -O0 va_arg. The two release-only failures,
  `kpp/asserts_and_config` and `config_values`, are the runner's: its `.linux.expected` wins over
  `.release.expected`.
  - FreeBSD: every snippet builds (928, 19 known not to), and the 25 stage-3 lines of
    freebsd-known-failures.txt are gone. CI's VM confirmed it (run 41835608420, at 44e4f1f9):
    `spec freebsd: ALL PASSED (956 pass, 3 known)`.
  - A snippet's `// pending on windows: why` is a gap of the targets it names alone (run_spec.py,
    2026-11-04).
  - On Windows, an exception nobody catches ends the program from the search too (2026-11-04, B's
    review): `@main`'s filter (`kpp.eh.filter.any`), which the search reaches only when no handler
    of the program takes a kpp exception, calls `kpp_eh_unhandled`: the report, the terminate
    handler, abort. Nothing unwinds first, as off Windows, so a handler that logs the stack sees the
    throw site. Before, `@main`'s handler reported after the frames had unwound
    (language/uncaught_exception_calls_the_terminate_handler).
  - noexcept on Windows (2026-11-05): a noexcept function's body unwinds, through its cleanups and
    its trys' handlers, to an outermost catchpad of its own whose filter (`kpp.eh.filter.noexcept`)
    ends the program in the search with the throw site on the stack ("exception of type T thrown
    through a noexcept function", the terminate handler, abort), as the empty filter does off
    Windows. Every call of such a body that may throw is an invoke now. Another exception (an access
    violation) passes the filter. language/noexcept_violation_terminates_at_the_throw passes on
    every target.
  - A thread's function (Thread's start, ThreadCall::start) is noexcept, as C++'s std::thread
    calls std::terminate for an exception that leaves it: on Windows that exception met no kpp
    filter and the system ended the process with 0xE0000001, no report and no terminate handler
    (language/exception_leaving_a_thread_terminates, every target).
- **The libraries' tests on Linux**: base64 (3), bcrypt (5), html (6), json (13), markdown (10),
  net (3), sha256 (6) and url (6) all pass. Each stopped at its first throw before.
- **A noexcept function's pad in a release build (2026-11-07, thread I; a silent wrong answer until
  then):** its landing pad with nothing to destroy was `landingpad cleanup filter [0 x ptr]` and a
  resume, which LLVM's optimizer deletes as a pad that only resumes, the filter with it: inlined into a
  caller's try, the caller's catch took the exception and noexcept said nothing (10 spec snippets,
  release builds for Linux and FreeBSD, x86-64 and arm64). The pad now goes to abort on the filter's
  selector, as clang's goes to `__cxa_call_unexpected`: the personality still ends the program in the
  search, and the pad stays.
- **Not yet:**
  - A thread a program starts itself through CreateThread with a function of its own (the
    converted game's threads that do not go through Thread) has no noexcept frame: an exception
    leaving it on Windows still ends the process with no report, unless the function is noexcept.
  - (`uncaught_exceptions()` off Windows, listed here until 2026-11-05: it counts kpp's own
    exceptions on every target since b55e5442, library/uncaught_exceptions_during_unwinding.)

### Stage 5, kpp on a Linux host (2026-11-06, thread E with A, B, D and F's files)

- **The host layer** is `compiler/src/host.hpp` and `host.cpp`, not the proposal's `runWithStack`
  set: what kpp did through Win32 or the C runtime's Windows names, behind one interface,
  its Windows half the code it replaced, moved unchanged. It covers:
  - the platform's name, the executable's path, the process id;
  - files by any path, pipes to a shell command, a shell command run to its end
    (`host::shell`: cmd's whole-line quoting on Windows, `/bin/sh` on POSIX), a program run with
    its arguments (`host::run`: CreateProcess, posix_spawn);
  - whether stdin is a person, Ctrl+C, the machine's description and load, a lock file held
    shared or alone, the language server's streams;
  - PATH lookup and case rules for paths.
- **No #ifdef outside host.cpp**, but for three Windows-only parts that compile to an explicit
  "not yet" on POSIX: source.cpp's watched listing (ReadDirectoryChangesW) and Visual Studio's clang
  (vswhere), and server.cpp, the compile server (named pipes). `host::compileServer` is false
  there: kpp builds in its own process, `kpp --run` too, `--server` is an error that says so, and
  the language server's in-process builds say the same.
- **On a Linux host**:
  - the default target is the host's (B's `hostTarget()`, c68df005), and the sysroot the host's
    own system unless one sits beside kpp;
  - the toolchain is the bundled one, KPP_CLANG's, else the clang on PATH;
  - every non-MSVC link needs lld, and a missing ld.lld is an error naming the package (B's
    rule: never GNU ld in its place);
  - clang 19 is needed: kpp's IR names LLVM 19's intrinsics, which clang 18 links as undefined
    symbols (`llvm.eh.typeid.for.p0`).
- **Built with CMake** on Linux (Threads, `-std=c++20`, not gnu++20, whose `linux` macro breaks
  the converter). `run_spec.py` on a Linux host runs build/kpp and the snippets natively.
- **Tested** by `.github/workflows/linux-host.yml` on every push: ubuntu-24.04 with clang 19, lld 19
  and Ninja builds kpp, `kpp --run` builds and runs hello world, and the spec runs natively. First
  green on master at b644530d: spec ALL PASSED (1375 pass, 2 pending, 22 skipped for linux, the
  Windows-only snippets and the compile server's steps).
- **Windows programs from a Linux host** (kovarex 2026-11-07, stage 1: Factorio's Windows exe built
  on Linux, "as long as it is not extremely difficult"): `--target windows-gnu` with llvm-mingw's
  Linux build of the bundled toolchain's release (`tools/sysroot/llvm-mingw.sh`, pinned and SHA-256
  checked, through KPP_CLANG or as an installation's bin/). What it took:
  - the UCRT import library's llvm-dlltool and the C libraries' llvm-ar named with the host's
    executable suffix, not `.exe`;
  - the C libraries' dialect chosen by the target (windows-gnu: clang's GNU driver with
    `--target=x86_64-w64-windows-gnu`), not by whether the toolchain is the bundled one: KPP_CLANG
    naming llvm-mingw's clang built them with clang-cl's flags;
  - Windows' headers found without case, as on Windows: MinGW-w64's are lower case, and Windows code
    includes `<Windows.h>`, `<WinSock2.h>` (25 of Factorio's files, the converted game's C imports
    and its C libraries). On a host whose file names have case, kpp writes a clang VFS overlay of
    the toolchain's system include directories, every file listed with `'case-sensitive': 'false'`
    (one that only remaps a directory looks inside it as it is), made once per toolchain and target
    in the imports' cache, and passes `-ivfsoverlay` to the C import and the C libraries' compiles
    (source.cpp's headerCaseOverlay);
  - the code generator's threads on 1 GB stacks on every host (`host::startOnLargeStack`), as on
    Windows: a Linux thread's default 8 MB is less than the game's deepest code needs.
  CI's linux_host job builds hello world and tests/targets/clibrary (whose Windows library and C
  import include `<WinSock2.h>` and `<Windows.h>`) for windows-gnu, in debug and release.
- **Not yet:** the compile server and the language server on POSIX (a Unix socket, A's; F's), macOS as a
  host (done 2026-11-13, stage 9 below), FreeBSD as a host (host.cpp has its executable path and machine
  description; nothing tested), and a release for Linux (packaging, E's).

### Stage 7, AArch64: Linux arm64 (2026-11-07, thread I)

- `--target linux-arm64` is `aarch64-unknown-linux-gnu` (`config::arch` `Arch::Arm64`), linked as
  linux is against a glibc 2.31 sysroot: Debian 11's same eight packages for arm64
  (`tools\sysroot\linux.ps1 -Arch arm64`, into sysroots\linux-arm64; pinned from bullseye's signed
  index as amd64's are). A Linux host on AArch64 builds for itself.
- **The C calling convention (AAPCS64, codegen's cPassing):** a homogeneous floating-point aggregate
  (1 to 4 floats or doubles of one type, a union's members sharing places too) is `[N x float]` in that
  many vector registers (Linux's with `alignstack(8)`, as clang has it); any other struct of up to 16
  bytes `i64`, `[2 x i64]`, or `i128` when 16-aligned, its bytes read and written within the struct
  (a 3-byte struct is loaded as 3 bytes and widened, stored narrowed); a larger one through a pointer
  to a copy, a larger result through the caller's slot, `sret`, which AAPCS64 passes in x8 (a C
  function's slot is `sret` off Windows at the call and the declaration as at the definition). LLVM
  keeps an array's registers together, all of them or all on the stack, as AAPCS64 says. A struct
  holding a vector is refused.
- **Varargs:** `va_arg` on Linux's AAPCS64 is lowered as clang lowers it (the general registers' save
  area while `__gr_offs` is negative, the vector registers' by `__vr_offs`, else the stack); on Apple's
  arm64 every variadic argument is in an 8-byte stack slot and va_list a pointer. The C import's
  va_list is the target's: SysV's 24-byte array, AAPCS64's 32-byte struct (it was SysV's on every
  target off Windows), Apple's char* (the import cache's version is 12).
- **x86 alone:** an SSE intrinsic (`_mm_...`) or cpuid for an arm64 target is a compile error, never
  a stand-in (the game turns HAS_SSE2 off there itself); x86's headers (intrin.h, cpuid.h) refuse
  another processor already. The spin of a static local's guard is AArch64's `yield`, not x86's
  `pause`. The spec snippets about x86 alone say `// arch: x86_64` (skipped for linux-arm64).
- **Exceptions:** the personality reads the type table in any DWARF pointer encoding (2, 4 or 8 bytes,
  pc-relative, indirect): AArch64's PIC table is indirect pcrel sdata8, where it knew x86-64's three.
- **wchar_t** is unsigned 32 bits in glibc on AArch64 (signed on x86-64 and Apple's arm64), so it
  promotes to unsigned int there; plain `char` stays signed (kpp's meaning, the type table above), so
  a `char` bit field kpp writes -1 into is 7 to glibc's C on AArch64, the same bits; C's long double
  (128 bits there) refused as off Windows everywhere, but on Apple's arm64, where it is double.
- **The library:** glibc's arm64 layouts where they differ (PlatformLinux.kpp by `config::arch`):
  pthread_mutex_t 48 bytes, struct stat asm-generic's (st_mode at 16, a 32-bit st_nlink at 20).
- **Tests:** `run_spec.py --target linux-arm64` builds every snippet and runs it under WSL through
  qemu's user mode (KPP_QEMU_AARCH64, Ubuntu's qemu-user-static), the C ABI snippets against clang's C
  for the target: 1722 pass, 5 pending, 114 skipped (the `run:`, `test:` and x86 ones) on 2026-11-07.
  New: interop/c_structs_by_value_float_aggregates (the classes only AAPCS64 tells apart, on every
  target). A CI job on GitHub's ubuntu arm64 runners is E's (Q5).
- **Apple's variant**, written with it and not run until Mach-O links (M2, M3): no `alignstack` on a
  float aggregate, varargs on the stack, va_list a char*, narrow arguments extended by the caller
  (Target::extendsNarrowIntegers), long double = double.

### Stage 8, step M0: the macOS targets and the SDK check (2026-11-07, thread I)

- `--target macos` is `arm64-apple-macosx11.0.0` (data layout `e-m:o-...-Fn32`), `macos-x64`
  `x86_64-apple-macosx10.15.0` (Q6; Factorio's own x86-64 release says 10.13, which is for kovarex to
  decide), and a triple `arm64-apple-macos...`, `-darwin...` or `x86_64-apple-...` names one of them by its
  processor: the oldest system is kpp's, whatever version the triple says. `config::platform` is
  `Platform::Mac`, and `config::arch` is new on every target: `Arch::X86_64` or `Arch::Arm64` (an
  enumeration beside Platform; `--config arch=` must agree with the target).
- **The SDK (Q7):** `--sysroot DIR`, else `SDKROOT`; nothing is looked for beside kpp. Before any
  work kpp checks that the directory's SDKSettings.json says version 11.0 or newer (the first with
  arm64), that it has usr/include/stdio.h, and that usr/lib/libSystem.tbd lists the target's processor
  (a text stub's `targets:` or `archs:`). Otherwise one message: what was wrong, what a macOS SDK is,
  where one comes from (`xcrun --show-sdk-path` on a Mac, Xcode's or the Command Line Tools'; copied to
  this machine) and the two ways to give it. Specs kpp/macos_without_sdk_is_explained,
  macos_sdk_too_old_is_explained, macos_sdk_lacks_the_architecture_is_explained,
  macos_not_an_sdk_is_explained (fake SDKs beside them: the spec runner's `{here}`), and
  macos_sdk_checked_before_the_build: with a good SDK the build goes on (M2, below).
- **build.kpp (2026-11-09, thread E):** projectlib's kppTargetPlatform reads the names and triples as
  targetNamed does: `macos`, `macos-x64` and the apple triples are `Platform::Mac`, `linux-arm64` and
  the aarch64 Linux triples `Platform::Linux`. Until then a project's cell.platform said Windows for
  them, and kpp refused the build (its check that projectlib reads a name as kpp does). run_tests'
  project test builds a cell for each.
- **The spec for macOS, until kpp links (2026-11-09, thread E):** `run_spec.py --target macos` and
  `--target macos-x64` build every snippet against a macOS SDK (KPP_SDK_MACOS, else the stand-in
  beside kpp/macos_sdk_checked_before_the_build.kpp, with which a snippet that imports C headers is
  skipped); a snippet is "built" when its modules compile to Mach-O objects and its only error is
  where the link would be. compiler/tests/spec/macos-known-failures.txt lists those that do not build
  (none: 1430 built for each target, 289 skipped). CI's macos_build job runs both on every push, so
  M2's and M7's objects cannot regress unseen before M3. With M3 and M10 it becomes a bundle run on
  GitHub's macOS runners, as the FreeBSD jobs do.
- **M3, the link (2026-11-09, thread E, before a real SDK was here):** a build for macos or macos-x64
  links with ld64.lld through clang's Darwin driver: `--target=<triple> -fuse-ld=lld -isysroot SDK
  -Wl,-dead_strip`, and the driver adds `-arch`, `-platform_version macos <oldest> <the SDK's version
  from SDKSettings.json>`, `-syslibroot` and `-lSystem` (libc, libm, pthreads and the unwinder are
  libSystem's). The SDK goes as -isysroot: given --sysroot the driver reads no version from it.
  ld64.lld signs arm64 output ad hoc itself (an unsigned arm64 program does not run); x86-64 output is
  unsigned, as ld64.lld's default is. The personality's weak references to kpp_eh_offset and
  kpp_eh_terminate, which a program without a throw does not define, are allowed undefined
  (`-Wl,-U,_NAME`: ld64.lld wants every undefined symbol found, and dyld binds a missing weak import
  to null, as ELF does). A kept symbol (`--keep-symbol`) gets Mach-O's underscore. A release build's
  ThinLTO cache is `-cache_path_lto`, and a full LTO link has no partitions (ld64.lld has none). An
  optimized build's DWARF stays in its module objects, which the executable's debug map names, until
  dsymutil (M5) gathers it into a .dSYM. A C library with C++ files links the SDK's libc++ (`-lc++`).
  Checked against the stand-in SDK's libSystem.tbd, which lists the 55 libSystem functions the four
  kpp/macos_* programs link, debug and release: specs macos_sdk_checked_before_the_build and
  macos_stdlib_compiles_to_mach_o_objects (arm64), macos_x64_compiles_to_mach_o_objects and
  macos_x64_stdlib_compiles_to_mach_o_objects, now `// target: macos` and `macos-x64` snippets that
  link into Mach-O executables (LC_MAIN, libSystem.B.dylib, LC_BUILD_VERSION 11.0 or 10.15 with SDK
  11.3, arm64's LC_CODE_SIGNATURE), built by run_spec.py --target macos and macos-x64. The other
  snippets there defer their link with the stand-in (`--defer-link`), whose stub lists only those
  names. Not checked until a real SDK: the names against its .tbd stubs, a run (M10), C libraries'
  `.m` and C++ files.
- **M2, Mach-O objects (2026-11-07):** a build for macos or macos-x64 compiles its modules into Mach-O
  objects and stops at the link with an error that says so (ld64.lld is M3), never another target's
  link. Mach-O has no COMDATs and LLVM refuses a module that names one: each module's text loses its
  `$NAME = comdat any` lines and its definitions' `comdat` (ModuleCompile's withoutComdats, outside
  quotes), and the shared definitions stay linkonce_odr or weak_odr, weak external symbols the linker
  coalesces by name. The rest comes from the triple through LLVM, checked with llvm-readobj and
  llvm-nm on objects for both: LC_BUILD_VERSION macOS 11.0 (10.15 for x86-64), thread_locals as TLV
  descriptors (`__tlv_bootstrap`), `__compact_unwind` and `__eh_frame` with `__gcc_except_tab`, DWARF
  with --debug-info, ThinLTO bitcode in a release build. Specs kpp/macos_sdk_checked_before_the_build
  (arm64) and macos_x64_compiles_to_mach_o_objects: a template instance, a vtable, a thread_local, a
  static local and a throw, with --no-std, since the library has no macOS platform layer yet (M7: a
  program with it fails on Lock's size and the errno values, each an error). Not checked without an
  SDK: the C import of Apple's headers (M6) and anything run.
- **M7, the library's macOS layer (2026-11-07, thread I for C):** stdlib/platform/PlatformMac.kpp and
  stdlib/clib/CMac.kpp, from the SDK's headers as written before an SDK was here: pthread_t a pointer,
  the locks 64, 48 and 200 bytes with their initializers' signatures (0x32AAABA7, 0x3CB0B1BB,
  0x2DA8B3B4), CLOCK_MONOTONIC 6, _SC_NPROCESSORS_ONLN 58, `__error()`, struct stat with 64-bit inodes
  (st_dev 32 bits at 0, st_mode 16 at 4, st_nlink 16 at 6, st_mtimespec at 48, st_size at 96), struct
  statvfs (its counts 32 bits: FilesPosix reads them by statvfsCountBytes, st_dev by statDeviceBytes,
  8 on glibc and FreeBSD), dirent's d_name at 21, AT_FDCWD and UTIME_OMIT -2, macOS's errno values,
  FILE `struct __sFILE` and its __stdinp/__stdoutp/__stderrp, fpclassify by __fpclassifyd. The code
  generator: stderr through `__stderrp`, a thread_local's destructor through libSystem's `_tlv_atexit`,
  and the symbols macOS's headers give C functions (Emitter::cSymbol): on x86-64 the struct stat and
  dirent functions' `$INODE64` ones (stat, lstat, fstat, opendir, readdir ...: the plain ones fill the
  old 32-bit-inode structs, a silent wrong layout), on both `fopen$DARWIN_EXTSN`, `realpath$DARWIN_EXTSN`
  (and fdopen, popen); a wrong name there is an undefined symbol at M3's link, never another function.
  On arm64 the modules compile without GlobalISel (`-fno-global-isel`): LLVM 19's -O0 selector crashed
  on a float's bits read as an int and passed through printf's `...`. Checked: specs
  kpp/macos_stdlib_compiles_to_mach_o_objects and macos_x64_stdlib_compiles_to_mach_o_objects (threads,
  locks, condition variables, files, directories, space, clocks, a map, exceptions, and the test runner
  with --tests by hand), and every spec snippet built for both: 1354 of 1460 compile to Mach-O objects,
  the other 106 import C headers the stand-in SDK has not got. Waiting for the SDK: the link, a run,
  and checking these values and symbols against its headers and .tbd stubs.
- **Locks ahead of M7:** a zeroed pthread_mutex_t, pthread_cond_t or pthread_rwlock_t is no lock on
  macOS (its initializers start with a signature: 0x32AAABA7, 0x3CB0B1BB, 0x2DA8B3B4; 64, 48 and
  200 bytes). The library's Lock, Condition and SharedLock now set their first word to the platform
  file's `mutexSignature`, `conditionSignature` and `rwlockSignature` (0 on glibc and FreeBSD), which
  each platform file must declare.
- **Run on a Mac (2026-11-13, thread B, from thread O's runs on GitHub's macOS arm64 runners):** two
  silent wrong answers that no build here could show, both fixed in the code generator and the driver.
  - **thread_local:** every access of a thread_local goes through `llvm.threadlocal.address`, as
    clang's does, never the global's own name as an operand: a user's thread_local, a static local's
    guard and object, a lifetime-extended temporary of one, and the runtime's own (kpp.eh.current,
    kpp.eh.depth and kpp.eh.stack, kpp.thread.exits). Without it an unoptimized build for macOS arm64
    kept the address the TLV descriptor's call returned in a register across later calls, which
    clobbered it, and every thread_local access of a debug build crashed (language/thread_local_locals,
    the test runner's). Every target gets the same IR; LLVM lowers the call to the global's address.
  - **Unwind tables:** on macOS kpp's functions get synchronous unwind tables (`uwtable(sync)`) and
    frame pointers (`"frame-pointer"="non-leaf"` on arm64, `"all"` on x86-64), and the modules'
    compiles and a release build's ThinLTO link write compact unwind for a personality that is not
    one of Darwin's (`-femit-compact-unwind-non-canonical`; `-Wl,-mllvm,-emit-compact-unwind-non-canonical`).
    LLVM writes compact unwind only for a frame it can describe without DWARF (no epilogue CFI, which
    asynchronous tables write; a frame pointer) and, unless told otherwise, only with
    `___gxx_personality_v0`; the rest got DWARF FDEs in `__eh_frame`, which ld64.lld (LLVM 19) dropped
    from a ThinLTO build's objects: a release build's main had no unwind information and its throws
    found no handler (language/rethrow_from_nested_catch_release, "unhandled exception", and three
    more exception snippets that printed nothing).
  - **Checked:** compiler/tests/macoscode.ps1 in run_tests: a debug build's IR uses no thread_local
    directly, and a release build linked here with ld64.lld against the stand-in SDK has compact
    unwind for every function, main's with its LSDA (both fail with kpp before the fix). Every spec
    snippet built for macOS (1572), and thread O's runs on the Mac runners.
- **AddressSanitizer on macOS arm64 (2026-11-13, thread B; kovarex chose LLVM's own runtime: "as
  little friction as possible (as long as it is not gigabytes)"):** `--sanitize address` for `--target
  macos` links LLVM 19.1.7's `libclang_rt.asan_osx_dynamic.dylib`, which kpp brings beside itself at
  `lib\clang\19\lib\darwin` (1.1 MB in a release; tools\sysroot\llvm-macos.ps1 takes it out of LLVM's
  1.4 GB macOS arm64 release, pinned by the SHA-256 LLVM's signed attestation gives), by its path
  (`-fno-sanitize-link-runtime`), with an `@executable_path` rpath, and copies it beside the
  executable: dyld finds `@rpath/libclang_rt.asan_osx_dynamic.dylib` there, wherever the program is
  copied with it. Without one beside kpp, its clang's own (BIN/../lib/clang/VERSION/lib/darwin: a Mac
  host's Homebrew llvm@19), so the three ASan snippets leave macos-host-known-failures.txt (stage 9).
  macos-x64 stays an error: LLVM's x86-64 runtime needs macOS 13.7, kpp's x86-64
  target is 10.15. CI's macos_build and package jobs keep the file in a cache under the script's hash.
  Spec kpp/macos_sanitize_address_takes_its_runtime_along (run_spec checks the dylib beside the
  executable and its @rpath and @executable_path), and kpp/sanitize_config_constants builds for macos
  (a known failure for macos-x64 alone: macos-known-failures.txt's `@TARGET`); the package's smoke test
  builds the snippet with the packaged kpp.

### Stage 9, kpp on a macOS host (2026-11-13, thread O)

kovarex, 2026-11-13: "kpp running on macOS itself is still planned it was just postponed, we can do it now"
- **Built and tested** by CI's macos_host job (ci.yml) on GitHub's macos-15 arm64 runner: kpp built with
  Apple's clang (CMake, Ninja), its programs with Homebrew's LLVM 19 and lld (KPP_CLANG). Hello world with
  `--run`, the C library project (tests/targets/clibrary, a Mac variant: `42 mac 10`) in debug and release,
  the compile server (a Unix socket in $TMPDIR: a build, the same replayed, an edit built incrementally,
  --stop-server), the language server's smoke test, and the spec built and run natively.
- **What it took in kpp:** hostTarget() is macos or macos-x64 by the processor; the compile server is on;
  server.cpp's descriptors are made not inherited after socket, accept and pipe (macOS has no SOCK_CLOEXEC,
  accept4 or pipe2) and a file's time is st_mtimespec; libc++'s file times are __int128 (int64_t where they
  are printed); the language server ends with std::_Exit; `--run` compares the target with the host's by
  system and processor (host::platformName's "macos" is no platformOf name). Threads: macOS has no
  default stack size for new threads (512 KB, which the compiler's deep recursions overflowed: four spec
  snippets crashed), so kpp defines pthread_create there, giving a thread started without attributes
  compilerStack once useCompilerStackForThreads has run (host.cpp). The allocator: an executable's malloc
  does not replace libSystem's or libc++'s on macOS (two-level namespace), so kpp uses macOS's malloc there
  and `--version` says so (rpmalloc needs a malloc zone of its own: not yet).
- **The SDK:** `--sysroot`, else SDKROOT, else on a Mac the Mac's own, as `xcrun --sdk macosx
  --show-sdk-path` names it (source.cpp's macSdk, for the program and its C libraries alike), as a Linux kpp
  takes the system it runs on. When none: install Apple's Command Line Tools (`xcode-select --install`) or
  give one.
- **The C import honours asm labels:** a function a header gives another symbol (`__asm("_" "freopen")`,
  macOS's __DARWIN_ALIAS; glibc's __REDIRECT) is declared, and every declaration of it, kpp's own `extern "C"`
  ones too, links the label (`@"\01_freopen"`, as clang writes it); two labels for one function are an
  error. Until then the import dropped such a declaration and the function was not declared (freopen on
  a Mac). Spec interop/c_function_asm_label_is_its_symbol.
- **The spec on a Mac** (run_spec.py there): the snippets built for the Mac and run, `run:` and `test:` ones
  too; output that differs goes in <name>.macos.expected, else <name>.linux.expected. The first run found
  two silent wrong answers of the macOS target no build elsewhere could show, fixed by B the same day
  (72892205d): thread_local accesses crashed in a debug build (no @llvm.threadlocal.address; the test
  runner's thread_locals made every failed check crash) and a release build's exceptions failed (compact
  unwind). Now 2171 pass and 4 are known failures (compiler/tests/spec/macos-host-known-failures.txt):
  AddressSanitizer's runtime for macOS (3) and one check that is another host's (a Mac has its own SDK).
- **The release for macOS (2026-12-04; kovarex: "I would like mac developers to be able to just use the kpp
  as well", and his choice: "Bundle LLVM's clang and lld"):** every release carries
  `kpp-<version>-macos-arm64.tar.xz` beside the Windows and Linux packages; CI's macos_host makes it and
  publish waits for it. It brings its own toolchain, LLVM 19.1.7's clang, lld and llvm-ar with clang's
  headers and the macOS runtimes, from LLVM's own macOS arm64 release unchanged (pinned file by file), which
  kpp takes before the clang on PATH, as Windows' kpp takes llvm-mingw: a Mac needs nothing else but Apple's
  SDK (the Command Line Tools or Xcode). Apple's clang stays refused (`--version` 17; kpp's IR needs LLVM
  19's), and Homebrew's llvm@19 and lld@19 are no longer needed. kpp is built for macOS 13.3 (without a
  deployment target Apple's clang built it for its SDK's 15.5; 13.3's libc++ is the oldest with the
  floating-point std::to_chars kpp uses), LLVM's binaries for 14.0, so the release needs macOS 14. 68.4 MB as
  .tar.xz, its toolchain 346 MB unpacked. `kpp --version` names the bundled toolchain `bundled: builds macos by
  default` (it said windows-gnu on every host). Apple Silicon only; unsigned, so a browser's download needs
  `xattr -dr com.apple.quarantine` once (its README.txt). docs/build.md, "Installing".
- **Not yet:** signing and notarization of the macOS release (an Apple Developer ID: kovarex's), rpmalloc on
  macOS, an x86-64 Mac (macos-x64 as the host, and its release), and the next steps:
  the .dSYM, LLDB views, the Xcode and CLion integration.

### Xcode's tools for what is not kpp code (decided by kovarex, 2026-11-25)

A Factorio Mac developer's requirement (2026-11-23): a Mac build "NEEDS to be compatible with the Xcode tool
chain", updated every year with Apple's new SDKs; building and linking with LLVM's own clang and linker there
"was too much of a headache to manage". kpp on a Mac did exactly that (stage 9: Homebrew's LLVM 19 and lld for
everything). kovarex, 2026-11-25, after the options were laid out: "Ok, so do it this way". The rule:
- **kpp compiles kpp code, Xcode's tools do the rest.** Under `--toolchain xcode` the C import's headers are
  preprocessed by Xcode's clang, the C libraries are compiled by it, and the link is its link: Apple's linker.
  kpp's own modules are compiled by the LLVM clang they are compiled by without the option (KPP_CLANG, an
  installation's own), which reads kpp's IR; what leaves kpp is Mach-O objects and the C calling convention,
  which Apple keeps from one Xcode to the next. Xcode's clang is the one `xcrun --find clang` names: the
  selected Xcode's, or the Command Line Tools'.
- **Every other platform is as it was**, and so is a Mac build without the option (lld, as stage 8 and 9
  have it): building a Mac program on Windows or Linux has no Xcode to ask. The option on another host, or
  for another target, is an error.
- **Release builds:** the modules are ThinLTO bitcode as elsewhere, and Apple's linker finishes the
  optimization with its own LLVM. That works as long as Apple's LLVM is no older than the one that wrote the
  bitcode (LLVM reads older bitcode, not newer): Xcode 16.4's linker read LLVM 19.1.7's on CI's Mac
  (2026-11-25), and an Xcode only gets newer. A linker that cannot read it says so at the link, by name; it is
  never a silent difference. So kpp's LLVM for Apple targets must not run ahead of the oldest Xcode supported;
  finishing the optimization inside kpp before the link (native objects only) is the fallback, not built.
  With the C libraries compiled by Xcode's clang with `-flto`, the same linker optimizes across them and kpp's
  code; not measured yet.
- **What was tried first, on GitHub's macos-15 runner (Xcode 16.4, Apple clang 17, ld-1167.5):** kpp's debug
  and release objects linked by Apple's linker run (exceptions with kpp's personality, destructors on the
  way, thread_locals, ad hoc signing by the linker); a project's C and C++ library archived by llvm-ar links
  with `-lc++`; Apple's clang compiles kpp's IR files and an Objective-C file. LLVM's own `llvm-lto` as the
  finisher of ThinLTO left symbols undefined (it knows nothing of the link's other inputs): not that way.
- **Objective-C sources and frameworks (2026-12-03):** a C library's `.m` and `.mm` files are sources in a
  build for macOS (`objcArc()` for automatic reference counting), and a target links frameworks
  (`framework("Metal")`, `weakFramework("CoreHaptics")`), with either toolchain: docs/build.md, "C and C++
  libraries". kpp itself reads no Objective-C: what crosses into kpp code is C functions, as for every
  library.
- **Not yet:** the default on a Mac (still lld: the option is asked for), `--lto full` and `--via-cpp` with
  it (errors), an iOS target.
- **The Mac build's last steps (2026-12-03):** FASTBuild's `lipo` node is a cell of the project's matrix
  that compiles nothing, `cell.universal({"arm64", "x64"})`: its executable is those configurations'
  executables joined, built when one of them changed, and its own steps run on it (the dSYM of the
  universal executable). Typed, not a command step: a command step belongs to one cell and cannot make kpp
  build two others first. The bundle's resources are `linkDirectoryAfterBuild(FROM, TO)`, a step kpp does
  itself. docs/build.md, "C and C++ libraries" and "Steps after the build".
- **The system's version (decided by kovarex, 2026-12-03: "yea, the name is ok"):** clang's
  `__builtin_available(macOS 10.15, *)` is the library's `std::osAtLeast(std::MacOS(10, 15))`: true on macOS of
  that version or later and on every other system, the system's own check on a Mac and on iOS (libSystem's
  `_availability_version_check`, which compiler-rt's function behind clang's form calls too), the constant
  `true` elsewhere. iOS becomes a second argument with the iOS target. The
  game's Metal back end asks 21 times, 13 of which decide something on an Intel Mac. docs/stdlib/osversion.md;
  spec library/os_at_least.
- **Apple's C framework headers through the C import (2026-12-03):** the first imports on CI's Mac
  (2026-11-25) stopped at three things, each fixed. A macro whose body is a pragma (CoreFoundation's
  `CF_IMPLICIT_BRIDGING_DISABLED`, `_Pragma("clang arc_cf_code_audited end")`) is no constant and is no
  longer expanded out of its place, where clang refuses it (spec interop/c_macro_of_a_pragma_is_no_constant).
  `#pragma options align=power`, `natural` and `reset` leave every struct the layout it has anyway and
  import; `align=mac68k` and `packed` stay errors (specs interop/c_pragma_options_align_natural,
  c_pragma_options_align_mac68k_is_error). The library's `truncate` takes the platform's `off_t`, `long long`
  on macOS, so a program's import of unistd.h declares it the same way. Objective-C headers (AppKit, Metal,
  Foundation's classes) are not C and are not imported: a `.m` or `.mm` file of the project's reaches them.
  Tested by ci.yml's macos_host job, step "Apple's framework headers through the C import".
- Tested by ci.yml's macos_host job, step "Xcode's tools for what is not kpp code", and tests/toolchain.ps1
  (the option on Windows is an error).

### iOS as a target (2026-12-03)

A Factorio Mac developer's port needs it (2026-11-23), and kovarex asked for as much of the Apple work as
can be done before more questions go to him (2026-12-03). Proposed to kovarex the same day; the names and
the oldest system are his to change.
- **Two targets:** `--target ios` (a device: `arm64-apple-ios15.0`) and `--target ios-simulator` (the
  simulator of an Apple Silicon Mac: `arm64-apple-ios15.0-simulator`). No x86-64 simulator. The oldest iOS
  is 15.0 until the port says otherwise (one line, target.hpp).
- **One platform in the code:** `config::platform == Platform::IOS` for both, in kpp code and in build.kpp
  (`source(..., Platform::IOS)`); macOS stays `Platform::Mac`. Under the program iOS is macOS's system (Mach-O,
  libSystem, the same arm64 ABI), so the compiler's target is macOS's with a flag (Target::ios), and the
  library's macOS layer serves both (`requires config::platform == Platform::Mac || config::platform ==
  Platform::IOS`).
- **The SDK** is the iOS one of that kind: `--sysroot`, else SDKROOT, else on a Mac `xcrun --sdk iphoneos` or
  `iphonesimulator`; one that is another system's is an error by name (its libSystem.tbd lists no arm64-ios).
- **What kpp makes** is the executable, as elsewhere, with either toolchain (lld, or `--toolchain xcode`). The
  app around it, its signature for a device and the store are Xcode's, which links kpp's objects itself or
  takes the executable. Objective-C sources and frameworks are as on a Mac (UIKit in place of AppKit).
- **`--run` is an error:** no Mac runs an iOS program directly. In a simulator it runs through Apple's
  `xcrun simctl spawn`, which CI does.
- **The system's version:** `std::osAtLeast(std::IOS(15))`, and `std::osAtLeast(std::MacOS(10, 15),
  std::IOS(13))` for both.
- Tested by ci.yml's macos_host job, step "iOS, on a device and in the simulator" (both targets with both
  toolchains: linked, the Mach-O's platform 2 and 7; the simulator's program run in one), and spec
  library/os_at_least.
- **Not yet:** a universal iOS build is not needed (one processor); a static library or objects alone for
  Xcode to link (`--defer-link` writes the link command); the test runner in the simulator; sanitizers.

### Questions for kovarex

- **Q1:** `long` on LP64 targets: decided 2026-11-01, "Distinct fixed types, deprecate long" (above).
- **Q2:** `wchar_t`: decided 2026-11-01, the target's C size (above).
- **Q3:** FreeBSD: the version NFS runs is 14.3-RELEASE, and `base.txz` is OK'd as the sysroot
  (both 2026-11-03, stage 6 above). How tests run there: a FreeBSD VM in CI and one smoke run on
  NFS, proposed and agreed with the coordinator; the CI job is still to be set up.
- **Q4:** decided 2026-11-03: FreeBSD 14, the one NFS runs, linked statically.
- **Q5:** decided 2026-11-07 (kovarex): the macOS programs kpp builds run on GitHub's macOS runners,
  arm64 and x86-64; building stays on Windows and Linux, never on macOS: a Windows or Linux job builds
  the specs and tests, a macOS job runs them. Linux arm64 works the same way later (ubuntu arm64
  runners). Changed 2026-11-13 (kovarex: macOS as a host, stage 9): kpp also builds on a Mac, and CI's
  macos_host job builds and runs the spec there.
- **Q6:** decided 2026-11-04 (kovarex: "the targets are ok as they are"; accepted again 2026-11-06): the oldest systems a
  kpp program runs on are Windows 10 x64, FreeBSD 14, glibc 2.31 (Debian 11, Ubuntu 20.04; Steam's
  Linux runtime "sniper" is Debian 11) and, when macOS work starts, macOS 11.0 arm64 and 10.15
  x86-64 (the target table above). Factorio states Windows 10, OS X 10.10 and "Linux (tarball
  installation)" with no glibc (factorio.com/buy, Steam, 2026-11-04). The Linux sysroot, a copy of
  WSL's Ubuntu 24.04 until then (programs needed glibc 2.39), is Debian 11's since 2026-11-04
  (tools/sysroot/linux.ps1, as freebsd.ps1 is: pinned packages checked by their SHA-256, from
  bullseye's signed index); a hello world and an uncaught exception linked with it need no glibc
  symbol newer than GLIBC_2.14.
- **Q7:** decided 2026-11-07 (kovarex): each user supplies the macOS SDK (a release brings none); when
  it is missing or wrong, kpp says what to have, where it comes from and how to give it (stage 8's M0,
  below).

## Sanitizers and debug checks (2026-11-11)
kovarex, 2026-11-11, on the sanitizer proposal (https://claude.ai/artifact/QqDrHdBo5Yxba87MjicSmY): "can we
just have it, and create one or two extra debug config targets for factorio with these checks on?"
- Built: `--sanitize address` (AddressSanitizer, Windows and Linux) and `--sanitize thread`
  (ThreadSanitizer, Linux only), a configuration's `sanitize(NAME)` in build.kpp, and the constants
  `config::sanitizeAddress` and `config::sanitizeThread` (build.md, "Sanitizers"). A sanitizer kpp
  cannot give for a target is an error, never a build without it.
- Built 2026-11-14 (kovarex "yes" to a TSan build of the game and a CI step, as Factorio's CI has
  DebugTSAN): kpp brings Linux x86-64's ThreadSanitizer and AddressSanitizer runtimes, LLVM 19.1.7's
  (11.6 MB), beside itself, as it brings macOS's ASan runtime: the clangs kpp links with on Windows and
  Factorio's kpp CI on Linux (llvm-mingw's) have none, and every such link failed. The game's
  `debug-tsan` configuration is Linux's alone (build.md, "Sanitizers").
- Built: `--sanitize undefined`, kpp's own checks of division by zero and float to
  integer conversions, through the assert hook (no runtime library), and `--sanitize overflow` for
  signed overflow, which kpp wraps as Factorio's -fwrapv builds do (so not undefined there, and a
  sanitizer of its own). kovarex, 2026-11-11: "I would make ubsan as its own debug build target for
  now" (factorio-in-kpp's debug-ubsan); MSVC has nothing alike (its /RTC checks stack frames,
  uninitialized locals and, optionally, narrowing casts, and Factorio's Windows Debug passes no /RTC).
- kovarex, 2026-11-11: "Yes, debug containers should check bounds on debug" (the standard library's
  owner: Vector, Array, String, StringView, Deque and the rest, with config::debug), and MSVC's debug
  fills (0xCC in locals without an initializer, 0xCD/0xDD/0xFD around kpp's heap blocks): "yes, on by
  default (but possible to control by something)". The bounds checks are built (56e58decb). The fills
  are not: kpp zeroes what has no initializer (locals, members, `new T`), and that zero is the rule
  (kovarex's answer to D's survey of missing checks, 2026-11-11), so there is no garbage to show;
  a local's read before anything is assigned to it is a compile error instead (section 7, item 8).
- A shift count is taken modulo the width of the shifted (promoted) type, at run time and in a
  constant: `x << n` is `x << (n & 31)` for an int32 (kovarex, 2026-11-11: "make it supported the way
  game tests expected"). C++ leaves a count outside 0 to the width minus one undefined; x86 and AArch64
  mask it, and the game's arithmetic combinator and its tests rely on that (INT32_MIN << INT32_MAX is
  0). kpp emits the mask (free on both), so an optimized build cannot fold LLVM's poison into anything
  else. Spec language/shift_count_taken_modulo_width.

## kpp format (decided 2026-11-08, kovarex's answers to thread F's design)

`kpp format` lays out kpp source in kpp's style, built on the compiler's lexer and parser (the parser's
format mode, ParsedFile::formatRoles). Its rules, each numbered with its count on the converted game and
on our own code, are in [format.md](format.md). Decided:
- Only whitespace changes: the output is lexed again and must have the input's tokens and comments,
  else the file is left as it is and reported. A file with a parse error is left untouched, whole (Q6).
- The project's style is a `.kppstyle` file beside build.kpp, `key = value` lines (Q1); without one,
  kpp's default. 13 settings (indent, columns, braces, case-indent, namespace-indent, access-label,
  wrap-operator, continuation, pointer, braced-list-spaces, template-space, initializer-commas,
  blank-lines-between-functions), each with a closed set of values; an unknown name or value is an error.
- The default writes braced lists `{1, 2}` (Q2) and `template<typename T>` (Q3).
- One-liner or expanded is the writer's choice, kept by every style (Q4).
- The formatter wraps long lines itself; the writer's breaks inside a statement are not kept (Q5). A
  function's parameters are all on one line or one per line, never in between, and call arguments
  likewise (no greedy filling); each nested list decides on its own, an argument that is a call staying
  whole on its line or wrapping its own arguments one per line, aligned after its `(`.
- The git filter lets a file that does not parse through as written (Q7).
- The formatter changes only what its rules cover, starting with the obvious ones and extended as
  nuances are found (Q8).
- Tests: not every combination of the 13 settings. Each setting has its own golden files (one input,
  an expected file per value), plus the few combinations that interact (indent tab with continuation,
  braces with one-liners, columns with wrap-operator); the round-trip, idempotence and perturbation
  checks run per configuration tested.

Decided 2026-11-09 (kovarex, as thread F recommended):
- Q9: our code and the converted game are reformatted after wrapping (step 3), the counts shown to him
  first (format.md has them; he checks them before either is reformatted).
- Q10: `kpp format --check` replaces kppstyle.py's layout rules in run_tests.
- Q11: line ends are kept per file.
- Q13: `columns` takes only the widths the tests cover (130, 100, 80, 160).

The 13 settings are built (2026-11-09; format.md, "Settings", has what each value does). Details the
design left open: a constructor's initializer list or base clause is one item to a line exactly when
its `:` starts a line (that is the kept fact); `namespace-indent` is about `namespace` only; `braces =
end-of-line` leaves `else` and `catch` on the line after the `}`; with a numeric `continuation` the `(`
of a control statement stays aligned. An empty line is kept in every style, since a round trip through a
personal style must bring it back (test-suites' format-check on the game, 2026-11-09): inside a statement
it is a line break no wrapping removes, next to an operator it goes to the side `wrap-operator` breaks on,
and before a body's `{` it keeps that brace on its own line under `braces = end-of-line`.

## Open questions
- **Syntax must be parseable without name lookup.** C++ needs to know whether a name is a type
  or a template to parse `a * b;` or `f < a > (b)`. In the index-then-resolve model the parser
  runs before any name is known, so kpp should make these cases unambiguous by grammar
  (candidates: a different template-argument bracket or a required disambiguation, no
  most-vexing-parse, declaration statements recognisable from their first tokens). The prototype
  parser uses heuristics that work on 99.2% of Factorio files; the resolver can flag misparses
  later, but a real compiler should not have to guess. Decided 2026-11-04 (section 22).

- **Library names and program names share one global scope.** The first clash happened on
  2026-10-24: a test's own `struct Pair` against the library's `Pair`. Options: the library in a
  namespace (`kpp::`) that programs see through an implicit `using`; or program declarations
  shadowing library ones; or simply distinct names. Answered by "Code packages" (decided
  2026-11-04) with distinct names checked by the compiler, and by section 16's scoped libraries.

- **An own IDE** (proposed 2026-10-30, [ide.md](ide.md)): a query layer in the compile server and an
  LSP adapter first, then an editor written in kpp with a DbgEng debugger and hot reload. Its eight
  decisions are listed at the end of ide.md. **Decided 2026-10-31 (kovarex): integrate with the
  Language Server Protocol**, so that IntelliSense works in most editors: `kpp --lsp` (ide.md, "The
  language server as built"). **Decided 2026-11-06 (kovarex): an own editor comes later, only when kpp
  is fully mature with all features implemented.** No editor work until then; ide.md's decisions 3 to
  8 that depend on the editor are parked with it.

- **Running and testing kpp code** (the section above, 2026-10-30): Q1 an implicit `--run` (decided
  2026-11-06: none). Q2 (`--filter`), Q3 (the runner's isolation and parallelism) and Q4 (native
  tests) are settled by 8.7.

- **Targets and hosts** (the section above, 2026-10-31): Q1 `long` on LP64 targets (decided 2026-11-01), Q2 `wchar_t`, Q3 a FreeBSD sysroot (14.3, OK'd 2026-11-03) and a way to run tests there, Q4 the FreeBSD version (14, decided 2026-11-03), Q5 CI for macOS and Linux arm64 (decided 2026-11-07), Q6 the minimum OS versions (decided 2026-11-04), Q7 the macOS SDK off a Mac (decided 2026-11-07).

- **How a build is described** ([build.md](build.md), "Questions for kovarex"): none open. Settled:
  the command's name (kovarex 2026-11-07, "kpp everywhere": the repository builds compiler\build\kpp.exe,
  as a release installs it; it was kppc.exe), debug information in release builds
  (kovarex 2026-11-07: on by default, a file beside the executable, for crash reports as Factorio's);
  project files are generated (kovarex 2026-10-31, 54e30458); `kpp` builds the game's C libraries
  from source (7074036f) and the scripts link FASTBuild's, rebuilt at Factorio's HEAD on 2026-10-31.

- **Two-phase lookup of a template's non-dependent calls** (a known deviation, logged 2026-11-06, A;
  **decided 2026-11-06, kovarex: kept, as order matters nowhere else in kpp**). C++ binds a call in a template that depends on no parameter where
  the template is defined, with the declarations before it: `int helper(double); template<class
  T> int call(T) { return helper(1); } int helper(int);` makes `call(0)` 1. kpp's lookup is
  order-independent (symbols are, by design), so it sees `helper(int)` too and gives 2. Converted
  C++ could differ silently where a better overload is declared after a template that calls a name
  without its parameters. Matching C++ would take, for such a call, only the declarations before
  the template's definition (in its file, and the files before it). kpp's rule: a template's calls see
  every declaration of the name, as all of kpp's lookup does; a converted C++ program that relies on
  the earlier overload is written with it explicitly (a cast of the argument, or a qualified name).

- **No text mode** (a known deviation, **decided 2026-11-06, kovarex: CRLF is to be eliminated**).
  kpp's file streams are binary on every platform: `"\n"` is written as LF on Windows too
  (std::ofstream's text mode writes CRLF there) and nothing is translated when reading. getline
  with the newline as delimiter drops a `\r` right before it, on every platform, so CRLF files
  still read as lines. Spec library/file_streams_have_no_text_mode; stdlib/io/README.md.

- **noexcept in the function type** (decided by kovarex, 2026-11-06: full C++17 behaviour, "the
  noexcept is there for a reason"; logged as a deviation 2026-11-05). `void() noexcept` and `void()`
  are two types (TypeTable::function's noexcept, printed in the type, so two instances or overloads
  never meet in one LLVM name). A function's name has the type it declares, noexcept as the instance
  says (`noexcept(cond)` under the template's arguments); declaredTypeOf stays the signature without
  it, which calls, overrides and redeclarations compare. noexcept goes by a conversion, as a
  qualification does (rank 1, worse than the identity, so overloads on it choose) for a pointer, a
  member pointer and a reference, and never comes: an assignment, an argument, a return, a
  static_cast or a non-noexcept closure are errors, a C cast and reinterpret_cast are not. A template
  deduces it (T as the whole type, `R (*)(A...) noexcept(N)` binds N; a plain `R (*)(A...)` parameter
  takes a noexcept function, as a call converts it), a partial specialization matches it exactly, a
  conditional of the two is the plain type, `+closure` and a closure's conversion carry its call
  operator's. The noexcept operator reads it through a pointer, a member pointer and a closure. An
  overrider of a noexcept function must be noexcept, keyword `override` or not, and every declaration
  of a function says the same. A noexcept lambda's body ends the program as a noexcept function's
  does: the specifier was read and dropped until now, so its caller's catch took the exception. A
  handler of `void (*)()` takes a thrown noexcept pointer ([except.handle] 3.3, 1dd08930). Specs
  language/noexcept_*, clang's output.

- **A destructor's exception specification** (D, 2026-11-06, [except.spec] 8, the rest of kovarex's
  "full C++17 behaviour"). A noexcept-specifier says, defaulted or not; with none, written or implicit,
  a destructor may throw exactly when a base's or a member's may, the variant members of a union and
  of an anonymous union among them, pointers, references and statics not. One answer, the resolver's
  destructorMayThrow, cached as a trait; a closure's parts are the code generator's, so the checker
  does not know a class holding a closure by value (its override is not refused, the operator says it
  does not decide) and Emitter::destructionMayThrow walks such a class itself. Three things read it:
  the noexcept operator (`x.~X()`, `p->Base::~Base()`, `delete p` with a deallocation function that
  says otherwise, a call returning a class by value; always false until now, a silent wrong answer);
  the body, as a noexcept function's (emittingNoexcept): a throw leaving a destructor with no specifier
  ended up in the first try above it, silently, until now, as a call of one is no invoke; and the
  override check: a destructor that may throw over a noexcept virtual one is an error, also an implicit
  one, by a member's noexcept(false) ([except.spec] 4; clang's MSVC mode only warns). A class of no
  template is checked where it is written, an instance when it is laid out (collectVtables), as naming
  it does not instantiate it. `S::~S() noexcept(false) {}` of `~S();` says otherwise than its
  declaration, with no specifier what the implicit one would. `~S() noexcept = default;` over a member's
  that may throw has no body to be noexcept: its members go in the destructor helper, which is.
  A debug build's noexcept destructor holding a call that may throw has a frame 8 bytes larger (the
  funclets' UnwindHelp on Windows). Specs language/destructor_*, language/noexcept_*destructor*,
  templates/destructor_*.

- **No implicit fallthrough** (built: kpp's default since C's flip of 2026-11-09; rules decided by kovarex 2026-11-07 on
  thread D's questions, Q5 and Q6 changed on his rule "no keyword that does nothing"; the steps are C's plan of
  2026-11-06). Every group of statements after a label ends with an implicit `break`:
  1. Each label begins a group of its own (kovarex, 2026-11-08, replacing 2026-11-07's "labels side by side share one
     group"): `case A: case B: build();` runs build() for B alone, and an empty `case A:` is a case that does nothing.
     A body several values share is one label, `case A, B, C: build();` (kovarex, 2026-11-08 21:15, as Go's and C#'s:
     C++'s case takes a conditional-expression, so the comma is no comma operator), with the flag and without, each
     value a case of the label's block, a kpp enum's exhaustive switch counting every value; C's converter writes the
     game's runs of labels side by side as such labels (903 of them, joining 3,631 labels). `case A: fallthrough; case B: build();`
     (rule 2) stays legal, and `fallthrough;` stays for a group with statements of its own running on. A value that
     two labels of a switch share, or one label lists twice, is an error, as C++'s duplicate case value ([stmt.switch]
     2; Walker::checkCaseValues: until then codegen gave LLVM a switch of two cases of one value, which it refused). A label of
     another enum in a switch on an enum class, a kpp enum or a union enum's tag is an error too, as C++'s scoped enums
     convert to no other type (2026-11-22, Walker::checkCaseTypes: `case Type::Item:` in a switch on UpgradeIDBase::Tag was
     compared by its number), and a qualified name whose qualifier names nothing says which part is not declared; neither
     adds "control can reach the end". Specs kpp/case_label_of_another_enum_is_error, qualified_name_of_an_undeclared_qualifier_is_error.
     The C++ a conversion reads keeps C++'s meaning. Specs kpp/case_label_list, _under_no_implicit_fallthrough and
     _duplicates_is_error.
  2. `fallthrough;` is the last statement of a group with another group after it (Go's rule), a group of `fallthrough;`
     alone too; anywhere else, inside an `if`, in the last group or outside a switch, it is an error. `case A: break;`
     loses its break (rule 5) and is an empty case.
  3. A label nested in another statement (Duff's device) is an error: it means nothing with implicit breaks (J's held item
     closes as refused). C's converter writes one as a label of the function that a case of the switch jumps to, `case 3:
     goto switch1Case3;` (2026-12-01, SDL3's DUFFS_LOOP4).
  4. Each group is a scope of its own: `case 1: Foo f; ...` needs no braces, and two groups may declare one name.
  5. `break;` keeps only its early-exit meaning (inside an `if`, in the middle of a group); a `break;` that is a group's
     last statement is an error naming the fix ("every case ends with a break, remove it").
  6. `[[fallthrough]];` is an error: `fallthrough;` alone says it.
  Step 1, built: a case that can reach the next label without saying so is an error, `switch` keeping C++'s meaning
  (Walker::checkCaseEnds, by the statements alone: `break`, `return`, `continue`, `goto`, `throw`, `fallthrough;`, a block
  or both branches of an `if` ending so), so what every case does is written before the meaning changes. Then: the count
  of trailing `break;`s in the game and in kpp's own code, the converter's removal of them (C; it writes `fallthrough;`
  alone), kpp's stdlib, libraries and programs cleaned, and step 2, the flip with the errors above, the game's IR
  byte-identical across it, the evaluator flipped by the specs. Since the flip step 1 runs only on C++ text (the
  C++ a conversion reads, a C++ corpus given to kpp); its spec language/switch_case_running_on_is_error is gone, and
  language/switch_case_ends_written shows kpp's rule.
  Step 2 built behind `--no-implicit-fallthrough` (D, 2026-11-07), every rule as an error exactly as it will be, so
  that the converter and the stdlib are fixed against it. In the code generator and the evaluator a group whose end
  is reached breaks; `fallthrough;` as its last statement runs on into the next; each label begins a group, an empty
  one doing nothing (labels side by side shared one group until 2026-11-08; specs
  kpp/no_implicit_fallthrough_labels_side_by_side_are_two_cases and kpp/no_implicit_fallthrough_shares_a_body_by_fallthrough).
  Each group is a scope of its own: the walker's names, and codegen's objects, destroyed at the group's end; a
  `for constexpr`'s element is its group. The errors: a group's last `break;` (also as the last statement of a block
  that ends it) ends "remove `break;`"; `[[fallthrough]];` ends "write `fallthrough;`, not `[[fallthrough]];`";
  `fallthrough;` elsewhere (inside another statement, in the last group, outside a switch) and a label nested in
  another statement are errors; step 1's "runs on into it" is off. Specs kpp/no_implicit_fallthrough and
  kpp/no_implicit_fallthrough_errors_is_error, built with `--no-std` until the stdlib's trailing breaks are gone.
  While the flag was opt-in, a trailing `break;` in the standard library's files was no error under it (the
  coordinator, 2026-11-08, for C's converter step): its 7 (Time.kpp's parseTime; the switches of Error.kpp, Variant.kpp
  and FilesPosix.kpp end every case with a return) mean the same with the flag and without, and can go only with the
  flip, as step 1 refuses a case that runs on without the flag; so the
  converted game builds with the flag before the flip, as it did for explicit by default (7ab51b62). The program's
  own trailing `break;` was still the error. Gone with the flip, with the 7 breaks (spec
  kpp/no_implicit_fallthrough_standard_library_switches, until then _keeps_the_standard_library_breaks).
  Labels side by side, which mean one case each under the flag, are written as one label of their values where code
  builds with it: the stdlib's 12 (Error.kpp's errcOfWindowsError, `case 2, 3, 15, 53, 67, 123, 161:`) by C, the same
  with the flag and without; the game's by C's converter.
  The converter's step (C, 2026-11-08; FileConverterBodies.inl's walkSwitchBody): a group's trailing `break;` goes, also
  as a block's last statement and as a group's only statement (`case A: break;` becomes the empty `case A:`), and so
  does one a macro's expansion writes where the text proves it ends a case (dropTrailingBreaksInExpansion); C++'s running
  on into the next case is written `fallthrough;`, moved after the brace of a block that ends the case, and none follows
  a macro's use whose expansion ends its case; a `case` label directly followed by another (comments between too, and
  C++'s `[[fallthrough]];` as its only statement) is one label with it (shareLabels, kovarex 2026-11-08 21:15): the text
  from its `:` to the next one's value is `, `, the comments in it go on lines of their own above the label, and in a
  macro's expansion `case a: case b:` is `case a, b:`. Two labels stay apart, the first given `fallthrough;`, beside a
  `default` (`case A: fallthrough; default:`, as `default: fallthrough; case B:`), where a macro's use writes the next,
  for a range (`case 1 ... 5:`), and where a preprocessor line is between them (an `#if` the conversion may drop with
  what follows). In the game's tree (converted from C:\Factorio 4c178a5b915): 903 labels listing 4,534 values, 3,631
  labels joined into them (Permissions.kpp's longest, 297 values on one line); 51 labels keep a `fallthrough;` before
  the next label (23 before a default, 24 after one, 4 across preprocessor lines, trio's and lstrlib's); 278 labels are
  left empty, each a `case A: break;`. One conversion's counts: 3,555 trailing breaks removed and 2,044 in macros'
  expansions, 277 `fallthrough;`s for C++'s running on (164 withdrawn after macros' uses), 43 comments moved above a
  joined label. convert.cmd builds every configuration with kpp's rule, and its switch test (tests\convert_switch)
  runs the converted cases against C++'s output.
  The flip (C, 2026-11-09; the game converted for it, kpp f6ca09d2 and factorio-in-kpp f6343cedb): no implicit fallthrough
  is on (source.cpp) except while converting (FrontEnd.cpp: the C++ a conversion reads is C++). `--no-implicit-fallthrough`
  is accepted and does nothing (Compile.cpp), as `--explicit-by-default` is. A switch of C or C++ text keeps C's meaning
  whatever the rule (SwitchStmt::cRules, set by the parser: an imported C header's inline function, whose switch got
  implicit breaks under the flag until 59e65d9c, a silent wrong answer the game's IR shows it never had; the walker's
  rules and scopes skip it too, so a C++ corpus keeps step 1). The standard library's exemption from the trailing-break
  error goes with its 7 breaks (Time.kpp's parseTime). kpp's own code cleaned with it: libraries/ (mariadb's 7 and
  markdown's 36 trailing breaks; markdown's 3 runs of labels side by side and json's 1 written `case A, B:`, where
  json's tests failed on the meaning they took), programs/kpplex (25 breaks; its 9 single-character punctuators, each
  a `case 'x': break;`, one empty label `case '{', '}', ...:`), 13 specs and 3 test inputs (a `break;` gone, run/control's labels joined; where
  a test reads line numbers, debuginfo/values.kpp, its line left blank; lsp/members' `break;`, its quick fix's
  subject, is a published error now).
  language/jump_past_initialization_is_error loses its case labels past a declaration, and
  language/static_local_constant_initialized_from_the_start its static read through a later case: each case is a
  scope of its own now (rule 4). Found by a temporary error for an empty group before a label over every library,
  program, spec and test (none kept: an empty case is the rule's, the game's 278 among them).

- **Explicit by default** (readme's Planned; decided by kovarex 2026-11-07 on thread D's questions, Q1 and Q3 reshaped;
  D's survey in the coordinator's notes). A constructor or a conversion operator converts implicitly only when marked
  `implicit`; an unmarked one is what C++'s `explicit` one is.
  1. Braced lists (settled by kovarex on the count, 2026-11-07 evening; D-braced-list-arguments-survey.md in the
     coordinator's notes). A function argument's outermost braces name their type, whatever they reach: a constructor,
     an aggregate, a class through an InitializerList constructor without `implicit`, or `{}`: `move(Point{1, 2})`,
     `reset(Color())`, an error naming the fix ("write `Point{1, 2}`, not `{1, 2}`"), not `draw({1, 0, 0})` (kovarex:
     unreadable, ambiguous beside `draw(Color(1, 0, 0))`, and a new overload `draw(const Vector3&)` would break the
     untouched line). Two exceptions. A parameter that is an InitializerList itself: `max({a, b, c})`. And a list given
     where a list is wanted (kovarex, 2026-12-05, asked 2026-12-04: "isn't it a loss that we can't pass a vector by just
     {1, 2, 3} list?"): braces that build the parameter's class through its InitializerList constructor marked
     `implicit`, as every container of the standard library marks its own (Vector, the maps and sets, Deque, List,
     ForwardList, a Span of const elements; the game's SmallVector, StaticVector, FlatMap, FlatSet), name none:
     `fill({1, 2, 3})`, `fill({})`, `lookup({{"a", 1}, {"b", 2}})`, `Holder h({1, 2})` of a
     `Holder(const Vector<i32>&)`. Only through that constructor: braces whose elements it does not take (`{3, "x"}` of
     a `Vector<String>`, which C++ makes Vector(3, "x"), three copies of "x") and a class whose list constructor has no
     mark name their type. An overload added beside whose class the same braces build (a HashSet's beside a Vector's, a
     Color's beside a `Vector<f32>`'s) makes the untouched call ambiguous, an error as in C++, never another choice made
     silently; an InitializerList parameter's overload added beside takes the call, as in C++. Specs
     kpp/explicit_by_default_braced_argument_of_a_container_names_no_type and
     kpp/explicit_by_default_braced_argument_no_implicit_list_constructor_takes_is_error. A parameter whose type is the
     function template's own parameter is no exception once the call has decided that type, from another argument or the
     parameter's default: `std::exchange(handle, Handle{})`, not `std::exchange(handle, {})` (kovarex, 2026-12-04, asked
     2026-11-30; until then such braces were let through: a class's `{}` compiled, a scalar's was code generation's
     error), and a container's list is unnamed there too; braces that deduce an array's bound or an InitializerList's
     elements are that parameter's own (`count({1, 2, 3})` of `const T (&)[N]`). In parentheses a list is the argument
     of a constructor of a class that has constructors (its own or inherited), never the object's own list, as C++'s
     direct-initialization has it: `new Pick({1, 4})`, `: pick({3, 4})`, `: super({7, 8})` and a delegating
     `: Pick({2, 9})` give Pick(Sum) the list as `Pick p({1, 4});` does, at run time and at compile time; an aggregate's
     list, which only its copy constructor would take, stays its own, as in C++, and rule 1 refuses it (until 2026-12-05
     code generation took the list for the object's own in `new` and in initializers, Pick(1, 4) beside a Pick(i32,
     i32), and so did the compile-time evaluation of a variable's parentheses, of initializers and of `Holder({})`; rule
     1 refused all of them but `super`'s, whose braces went unchecked, a base named by an alias being no class to the
     check, so that its Pick(7, 8) was silent: specs classes/braced_list_in_parentheses_is_a_constructors_argument and
     kpp/explicit_by_default_braced_argument_of_a_base_named_by_an_alias_is_error). Inside a braced list whose element
     type is known (an InitializerList's elements, a struct's members, an array's elements) nested braces never name a
     type, at any depth (Go's rule):
     `Values values({{"hello", Color(5)}, {"foo", Color(7)}});`. In `return {x, y};`, a variable's
     `Color c = {1, 0, 0};` and an assignment's `c = {1, 0, 0}` the braces stay unnamed: a list of two or more values
     takes a constructor with no mark, and `{a}` needs `implicit`, as `= a` does. The assignment, to a class that
     declares no operator=, is its implicit one from the temporary the list initializes (C++'s [over.ics.list] 9), the
     list checked as the variable's and the assignment as `c = Color{1, 0, 0}` (a const object, a const or reference
     member: until 2026-12-02 neither was checked, the const object written and the reference rebound), and its value
     the object (`a = b = {}`); for a class with an operator= of its own the walk still leaves the list untyped, to code
     generation's choice among them.
  2. A default constructor is never a conversion: `T x = {};` and `return {};` take an unmarked one.
  3. `explicit` is removed ("we remove explicit to remove a keyword that does nothing, the goal is clean language"):
     plain `explicit` is an error naming the fix ("constructors are explicit by default, remove explicit"), and
     `explicit(cond)` is written `implicit(cond)`, the positive form: `implicit(isConvertible<U, T>) Optional(U&& v)`.
     `implicit` twice, or `implicit(cond)` beside a plain `implicit`, is an error.
  4. A contextual conversion (`if`, `while`, `!`, `&&`, `||`, `?:`) takes an unmarked `operator bool`, as C++'s
     `explicit operator bool`; `switch` on a class needs a marked conversion, as C++ needs a non-explicit one. A copy
     (`bool b = x;`, an argument, a return, an assignment) takes only a marked one (an `implicit operator int()` beside
     it gives the bool; until 2026-11-08 codegen took the unmarked operator bool in every conversion to bool).
  5. Class template argument deduction by copy (`Box b = 5;`) takes marked constructors only, as C++'s explicit guide is
     no candidate there; written guides are as in C++.
  6. Inherited constructors keep their base's mark; a copy or move constructor is never a conversion.
  7. An aggregate's members are copy-initialised from its values, a parenthesised list as a braced one (C++'s
     [dcl.init.general] 16.6.2.2): `Target t(source)`, `Target{source}`, `Target t = {source, 1}`, `new Target{source}`
     and `emplace_back(source)` take only a marked constructor or conversion operator of the member's type (2026-11-19:
     until then none of these was checked, so the game's Commandable::BadTarget, its Deserialiser constructor removed,
     was built by `emplace_back(input)` through Optional's unmarked `Optional(MapDeserialiser&)`, its tick left 0, a
     silent wrong answer; clang rejects the same C++). The game's PipelineBindingStages(Enum), used so 315 times in
     PipelineStateObject's binding lists, is marked `implicit` for it. Spec
     classes/aggregate_member_takes_no_explicit_constructor_is_error.
  The order: the counts and the marks first (the converter marks the game, C; the stdlib's `implicit(cond)`s and
  Atomic's `operator T`), then the flip with its errors behind a flag, then the flag as the default, the headline
  staying 0. Built: `implicit(cond)` (kept as the explicit condition `!(cond)`), and `implicit` twice or beside
  `explicit` an error naming the word to remove (2026-11-07, specs kpp/implicit_condition,
  kpp/implicit_condition_errors_is_error).
  Built (D): behind `--explicit-by-default` from 2026-11-07, every rule as an error exactly as it is now, so that the
  converter and the stdlib were fixed against it; the default since 2026-11-08, after C's push of the game converted
  for it (kpp 7a1fab3a). `--explicit-by-default` is still accepted and does nothing, until convert.cmd and the game's
  build.kpp drop it; `--convert` reads its C++ as C++, an unmarked constructor converting. An unmarked constructor or conversion operator is explicit
  (isExplicit), a copy or move constructor (not a template, its one parameter a reference to the class itself) and
  one of no parameters never; plain `explicit` ("remove `explicit`") and `explicit(cond)` ("write `implicit(...)`",
  the condition turned round: a negation's operand, `a && b` for `!a || !b`, else `!cond`) at the word, an
  `explicit(cond)` keeping its condition meanwhile (the game's FixedPointNumberTemplate, unmarked, made 17,000 errors
  of every `MapPosition(1, 2)` where its seven say why); a function
  argument's outermost braces that name no type, of a call, a construction, `new` or a member initializer ("write
  `Point{1, 2}`, not `{1, 2}`", or for a long or multi-line list "write `Point{`, not `{`"). The type is one the
  call can write, for C's converter applies the fixes:
  - as the parameter writes it, a name declared in a namespace or a class qualified by them
    (`CircuitNetworkHelper::VectorOfSignalValues`, `LocaleStringReplacer::Parameters`), each name found from the
    parameter's own scope, so that the fix is the same whatever file is walked first (2026-11-08: a call in an
    out-of-class member definition got the bare name when its callee's class was walked after it);
  - else (a class template's member alias, a template parameter, a template argument written by a name its
    namespaces or classes qualify) the type in kpp's spelling (`Pair<BlueprintRecordID, f32>`, `Vector<i32>`,
    `Vector<agui::AreaAlign>` for a parameter's `Vector<AreaAlign>`; `Box<int>` stays as written; the last arguments
    left to the template's defaults where they give them, as C++ writes `std::span<int>`, and an unsigned value as its
    number, `Masked<i32, 18446744073709551615u>` for u64(-1): until 2026-12-04 the fix of OpenTTD's `{}` for a std::span
    was `std::Span<i32, -1>{}`, whose -1 the usize parameter refuses as narrowing), a type declared in
    a class template's instance after that instance (`Timer<Calendar>::Trigger`, `Timer<i32>::Box<f64>::Lid`) and a
    full specialization by its template and the arguments it writes (`FlatSet<IndustryID, std::Less<void>>`; until
    2026-12-01 neither had a fix, OpenTTD's `TimerManager<TimerGameCalendar>::Elapsed({})` named `Trigger<Calendar>`);
  - a function's local class by its bare name in that function, where the name is visible (`UpgradeCount{...}`);
  - for an aggregate of one part that is an aggregate itself, given two or more values, the braces brace elision
    dropped (`Array<C, 5>({ {1, 2}, {3, 4} })`, C++20's parenthesized initialization of Array's member: write
    `Array<C, 5>{{ {1, 2}, {3, 4} }}`, as `Array<C, 5>{ {1, 2}, {3, 4} }` has more values than Array has members);
    a long or multi-line list, whose fix names its `{` alone, gets the type there where no value is a list itself,
    brace elision giving the part the values as C++'s copy of the list did (`std::Array<i32, 256>{` for OpenTTD's
    `CheckPartialPixelZ(SLOPE_N, { 8, 7, ... })`, 2026-12-01), and no fix where one is, as its `}` would need a
    second one too (`Array<C, 5>{{...}}` named);
  - for a pointer `nullptr`, or the value of `{p}`;
  - in template code, as its instances decide: one error where they agree, and where the type differs by instance
    (`ScriptObjectHelper<T>::SelectAction({a, b})`, a specialization's parameter each) no fix, each instance naming
    its own, for a hand edit, as where one instance's type is one the template's line cannot name, a function's local
    class (`Tree<Hull>::Info`; until 2026-12-02 the other instance's fix was given alone: Unreal's
    TFastWindingTree<FDynamicMesh3>'s, wrong for its TFastWindingTree<FHullMeshWrapper>; spec
    kpp/explicit_by_default_braced_argument_in_a_template_whose_instance_has_no_fix_is_error); but a class template's
    constructor written in its class that gives the braces to its own instance, delegating (`: Range({}, last)`) or
    initializing a data member (`: compares({})`), gets the type as the template writes it, the parameter's or
    member's dependent type (`Tenum{}`, `std::Span<SortFunction * const>{}`), which every instance agrees on (until
    2026-12-02 each instance named its own: OpenTTD's EnumRange, 32 instances, no fix).
  A list of two or more values that no constructor takes, for want of its elements' conversions to the InitializerList's
  type, is that conversion's error (`Box<Strict> b = {5, 6};`); `{a}` in a copy-initialization needs `implicit`,
  `{a, b}` and `{}` do not. The explicit checks run in template code too (a template's own walk for what is not
  dependent, each instance for the rest), and a requirement's probe of an assignment the value reaches by no implicit
  conversion is not met (`requires { t = u; }`, which Vector's assign and insert ask). A switch on a class and class
  template argument deduction by copy take marked conversions only. The stdlib alone gave 87 errors under it (72 plain `explicit` on
  constructors, 11 on conversion operators, its 4 `explicit(cond)`): its `explicit(cond)`s became `implicit(...)`, and
  K's 7d9fd9ac removed its plain `explicit`s with the flip (until then those errors skipped the standard library's
  files: the coordinator's decision (a), 2026-11-08, so that the converted game was built with the flag before the
  flip, C's converter push and the flip staying separate steps). The specs, the libraries, kppsite and the end-to-end
  tests lost their `explicit`s with it (`explicit(cond)` written `implicit(...)`), and gained `implicit` where they
  convert on purpose. A conversion through a conversion operator without `implicit` is the checker's error too, as
  one through such a constructor (D, 2026-11-08, where codegen said it did "not support" the conversion, the
  constructor or the operator): a copy-initialization (`Target t = s;`, an argument, a return, `int n = s;`) and a
  non-const reference bound through `operator Base&` name the direct-initialization (`Target(...)`, `int32(...)`,
  `static_cast<Base&>(...)`); a built-in operator's class operand (`1.0 + value`, `kind = result`, `values[index]`,
  `index[values]`) "the built-in + takes Value only by its conversion operator to double"; a call of an object
  through its conversion to a function (`caller(4)`) likewise. Spec kpp/explicit_by_default_conversion_operators_is_error,
  kpp/explicit_by_default_conversion_operator_operands_is_error. An overloaded call that no candidate takes is still
  codegen's "a call that did not resolve", whatever the arguments (`k(&c)` with `k(int*)` and `k(double*)` too). A function argument's braces for a parameter that is a reference to an array name a type C++
  cannot write as `T{...}` (`const int[3]{...}`): the error has no fix clause, and an alias's braces
  (`using Three = const int[3]; sum(Three{1, 2, 3})`) are the one way left to pass a temporary array, which codegen
  does not make yet (pending language/brace_list_binds_const_array_reference; an open question for kovarex whether
  such a parameter's braces stay unnamed, as an InitializerList's do). Not refused, for kovarex: a braced list as an operator's operand (`x = {..}`, 301
  in the game; `m[{..}]`); `explicit` on a deduction guide stays, written guides being as in C++ (rule 5). Specs kpp/explicit_by_default, kpp/explicit_by_default_marks_is_error,
  kpp/explicit_by_default_braced_arguments_is_error, kpp/explicit_by_default_conversions_is_error. Two C++ rules it
  leans on were missing and hold without the flag too: class template argument deduction by copy takes no explicit
  constructor's guide ([over.match.class.deduct] 3; `Box b = 7;` took it), and a switch on a class takes no explicit
  conversion operator ([stmt.switch] 2; the checker's error, codegen's "does not support" before); specs
  templates/class_template_argument_deduction_by_copy_takes_no_explicit_constructor_is_error,
  language/switch_on_class_with_only_an_explicit_conversion_is_error.
  The converted game's unneeded marks go (kovarex, 2026-11-09: the converter keeps `implicit` only where it is used):
  `--implicit-uses FILE` lists each mark with its uses (the places codegen converted through it) and how often whether
  it converts implicitly was asked (isExplicit: every conversion, overload candidate, requires clause and trait, whatever
  the answer, so one asked about keeps its mark even when no conversion took it); one never asked about changes nothing
  when it goes. The asked counts vary with -j (cached answers); their 0 does not, nor the uses. Spec
  kpp/implicit_uses_lists_each_mark. The converter's step (C, 2026-11-09): programs/factorio/implicit-dropped.cmd builds
  the converted checkout with `--implicit-uses` in 15 builds (Windows, Linux and FreeBSD; debug, release and final; with
  and without the tests, final only without, as the C++ tests do not compile there), since code a build leaves out by a
  false `when` asks nothing in it, and implicit-dropped.py lists each mark no build asks about in
  overrides/implicit-dropped.txt, by file, class and parameter names (two marks sharing a key go only if both can);
  the converter then leaves those out. A new or changed declaration is not on the list and keeps its mark, so the list
  can only be stale in the safe direction. In the game (C:\Factorio 4c178a5b915): 1,490 listed, 1,550 marks gone, 954
  keys kept. Its IR in all 15 builds is the same before and after but for the names that carry a token number (a
  local class's, a static local's, a specialization's) and one assert's column.

- **The noexcept operator** (D, 2026-11-06, [except.spec] 6) answers for any operand: what it names and what it
  calls without naming it (Walker::canThrow): a class's operators, constructions, implicit and defaulted
  constructors by their parts and default member initializers, a by-value parameter's copy or conversion, a
  conversion operator, default arguments, a temporary's destructor, new (an allocation function that may throw,
  unless it is a placement one), a dynamic_cast to a reference that needs a check, typeid through a pointer. In a
  template's own walk it stays undecided; a noexcept-specifier's `noexcept(noexcept(a = b))` is answered under
  the instance's arguments, by a copy of the expression typed under them (the evaluator's NoexceptExpr, as
  typeOfSignatureExpression does for decltype). A lambda expression copies what it captures by copy where
  it is made (a variable's copy from it as an lvalue, an init-capture from its initializer) and its closure,
  a temporary, is destroyed (2026-11-07). It still refuses, as not decided, what it cannot see: a comparison
  C++ rewrites, a braced list as an argument, a lambda whose captures are not known, a fold. Specs
  language/noexcept_operator_*, clang's output.

- **A member function's qualifiers are part of its pointer's type** (D, 2026-11-06, as C++: a silent
  wrong answer fixed). `R (K::*)()`, `R (K::*)() const`, `volatile`, `&` and `&&` are five types
  (TypeTable::function's memberQualifiers, printed in the type); they were one, so a second partial
  specialization or overload on them was never chosen. As with noexcept, declaredTypeOf stays the
  signature and a function's name carries them (namedFunctionType); no conversion joins them. A
  pointer to a member function is a template argument too (`template<int (A::*M)()>`), by what
  `&A::f` is, a thunk for a virtual one. Specs templates/member_function_*.

- **Wube's utility code in kpp (parked)** (kovarex, 2026-11-06): once Factorio is officially in kpp, so
  that the game's code changes along with the stdlib, Wube's handwritten utility code moves, not a
  fresh implementation: PropertyTree and a generic versioned Serialiser/Deserialiser into the stdlib,
  decoupled from Factorio. No code or design write-up before then. Open until then: the licence label
  of the moved code, stdlib or libraries/ for each piece, PropertyTree's node size, JSON numbers (double
  or integer), which pieces come next.

- **Hardening what a used library can do, the rest** (thread audit, 2026-11-11; section 12, "What a
  library's build.kpp can do"): (1) answered 2026-11-11, a used library's C imports name headers of the
  include directories; (2) a used library's build.kpp reads the command line's `--set`
  values: give it none? (3) The registry (none yet): pin each library by its content's hash in
  build.lock, and show what changed in a library's build.kpp and C imports when an update is taken?

- **SDL3's dynamic API in its kpp conversion** (2026-12-02): SDL3 builds with its dynamic API on, by SDL's default (SDL_dynapi.h): each public function calls
  through a table that the SDL3_DYNAMIC_API environment variable can fill from another SDL library. The
  conversion turns it off (c-libraries\SDL3\source-edits.txt, as SDL_dynapi.h says a build may), so SDL's
  calls go direct and that variable swaps in nothing. Keeping it on needs the converter to learn a file's own
  view of the headers it includes first: SDL_dynapi.c sees SDL as a program does, not as SDL's own files do.
  Off until kovarex answers.

- **A file's private operators in a template's instance made in that file** (OpenTTD thread, 2026-12-01;
  section 15): C++ finds a source file's static operator from a point of instantiation in its translation
  unit (newgrf_badge_gui.cpp's `std::sort` of a header's class by the file's static operator<=>,
  script_priorityqueue.cpp's `std::find` comparing by its static operator==). A kpp instance is one for the
  program, made from its template's file, and sees the private operators of that file and of its arguments'
  private classes only. Options (asked 2026-12-02): an instance of its own where it would call a private
  operator of the file that makes it, as C++ calls it there (its symbols tagged with the file, as a private
  template's instances are); the difference kept (OpenTTD's two calls stay errors, 4, changed in the fork); or
  the converter leaving a .cpp's static operators global, as it did until 2026-12-02 (any file's code then
  takes them as candidates where C++ does not see them: window.cpp's 8 ambiguity errors). Decided
  2026-12-05 (kovarex): the difference kept, section 15;
  kpp/private_operator_of_a_global_class_in_an_instance_made_in_its_file_is_error.

## Roadmap

**Stages (kovarex, 2026-11-06).** These are the project's two stages, not the target work's numbered
ones under "Targets and hosts".
- **Stage 1, now:** everything planned that makes Factorio a proper example with the full features,
  meaning all the language features and good compile times, so that kpp can be integrated into
  Factorio's code to showcase its strong points.
- **Stage 2:** starts once kpp is a branch in Factorio: PropertyTree, kpp.net and other things.

Placed by this decision:
- Named arguments, `both_const` and `class_const` (their details not decided yet) and the localisation
  library are stage 2's.
- macOS as a host: taken up 2026-11-13 (kovarex: "it was just postponed, we can do it now"; "Targets
  and hosts", stage 9), for Factorio's Mac developers. macOS as a target is
  stage 2's (kovarex, 2026-11-10: Wube's Apple people take it up once Factorio is a branch), built on
  Windows, Linux and now a Mac; what is built of it so far stays. Linux as a host is done (2026-11-06).
- Compilation outside Visual Studio is stage 2's (kovarex, 2026-11-10): builds from a terminal and
  other editors, the compile server for them included (a terminal build on kovarex's machine said "no
  compile server could be reached"). Stage 1 is the Visual Studio workflow.
- The library registry is under consideration, not decided, and not for stage 1.

The work so far, in order:

1. **Speed-test prototype** (done): parallel
   lexer + parser + order-independent name resolution, benchmarked on Factorio. Whole front end
   in 0.32 s for 1.33 M lines on 32 threads. No code generation.
2. **Type checker on top of the resolver** (stages 1-4 done 2026-10-23). Staged so that each stage is measurable on
   Factorio:
   1. Canonical types: interned, hash-consed in one thread-safe table, so that two threads that
      build the same type get the same pointer (the type-level form of "generate each
      instantiation once").
   2. Declared types: AST types of variables, parameters, members and functions converted to
      canonical types, with template parameters substituted from the enclosing instantiation
      (`Vector<int>::operator[]` returns `int&` without copying the template's AST).
   3. Expression typing in all function bodies: literals, names, `this`, calls with overload
      selection by arity, operators (built-in rules and overloaded operators by lookup), casts,
      `new`, `auto` deduction, range-for element types, lambdas (return type from the body; an
      `auto` parameter makes the lambda a template whose call operator is typed per call, as in C++).
   4. Member accesses through the object's type: this binds the accesses the resolver had to
      defer and is the first real use of class template instantiation.
   5. Checking template bodies per instantiation, exactly once, with the produce/wait protocol
      from the proposal (done 2026-10-23: 4,100 instantiations, 17,000 bodies, under 0.1 s of
      CPU on Factorio).
   6. Overload resolution with conversion ranking (done 2026-10-23; the library's `append`
      overloads depend on it). Later: members through templated bases, constexpr evaluation,
      per-instantiation diagnostics and expression types.
3. Compiler that runs real kpp programs via LLVM (started 2026-10-23: the v0 subset compiles
   through textual IR and clang; constructors, destructors,
   copies, operators, templates and the standard library seed `stdlib/core` with `String` and
   `Vector<T>`, virtual functions, lambdas, `HashMap`, `Optional` and `toString`/`println`
   and variadic templates with a type-safe `format` followed the same day, then the C header
   importer: `extern "C" import` of the UCRT and `windows.h`; the first real program, `programs/kpplex`, the kpp lexer in kpp, runs
   as fast as its C++ transliteration on the Factorio corpus, 2026-10-24). Real programs live
   under `programs/<name>/`.
4. Macro replacements (section 7), the small ones first because real programs and the converter
   need them: `assert`/`release_assert`, caller location, `conditional` functions, `config`
   constants with `if constexpr` at every scope, `_` locals, attributes; then the ones that need
   design work: reflection, `for constexpr`, typed unions, real enums, tests.
5. Backend at Factorio scale (first measurement 2026-10-24: for 73 k functions LLVM needs 5 s at -O0 and 109 s at -O2 on one thread, kpp 0.84 s
   for everything before it). Done the same day: one IR module per group of files, compiled by
   clang in parallel, -O0 for debug and -O2 for release: 0.6 s and 3.8 s of LLVM for the 73 k
   functions on 32 threads, a debug build of 615 k lines in 1.7 s; unchanged modules keep their
   object files, so a one-line change rebuilds in 1.25 s (0.93 s of it single-threaded IR
   writing). Next: write the IR in parallel too; cross-module inlining; in-process LLVM instead
   of clang.exe when the textual round trip shows up in the numbers.
6. Persistent compiler + IDE integration: the one-line-change rebuild (16 s in Factorio today).
7. Converter from Factorio-style C++ to kpp (needs 4).
8. Precise const typing (scheduled 2026-10-29 for after the converted game's first run reaches
   the main menu): a const value is never assigned, as in C++ (spec language/const_value_assigned,
   pending; kpp accepts and stores `r = 5` through a `const int&` today). A checker error at every
   built-in assignment to a const value flagged about 60 valid lines of the game and the library,
   which is how imprecise the walk's constness is: Array<const char, N>::fill (instantiated,
   where C++ instantiates only the members used), DrawCommandBatch's and SpriteDrawOrder's vertex
   writes (about 50 lines), AsteroidDrawCommandBatch, EntityUsageBitMask's BitMaskStorage, and the
   imported C headers' ReadAcquire/WriteRelease bodies (`const volatile`). Those are to be typed
   right first, then the error turned on.
