# kpp design

kpp is a C++-like language with a new compiler built around one idea: **no includes at the deepest level of how the
compiler works**, so that builds are orders of magnitude faster. The original proposal's compilation model is
[compilation/index.md](../compilation/index.md).

This file is kpp's design as it is: the rules, each as it stands now. When a rule changes, it changes here. The
rules that differ from C++, for a reader who knows it, are in [differences-from-cpp.md](differences-from-cpp.md),
and [primer.md](primer.md) is the language on one page for a C++ programmer.

## Decided

### 1. A native compiler, not a layer over Clang

kpp has its own front end: the lexer, the parser, name and type resolution, template instantiation and the
compile-time interpreter. LLVM generates the code (or a platform's C++ compiler, through `--via-cpp`: section 34).
Clang's model, one file at a time with every name declared before its use, cannot give the builds kpp is for.

### 2. Compilation model

- **No `#include`, no forward declarations.** Every top-level name of the program is visible everywhere. The project
  is a set of files, not an include graph.
- **A class declared and never defined** (a C interface's handle type) is an opaque class: a pointer to it is passed,
  stored, compared and cast like any pointer (a cast between it and another class pointer reinterprets, never
  adjusts), and a use that needs its definition (an object of it, its size, arithmetic on such a pointer, a member of
  it) is an error. An elaborated type specifier (`class Cache*`) names the class its lookup finds, which sees the
  whole program (in a function body, the walk's lookup); where it finds none, it declares the class in the namespace
  around the declaration, as C++ does ([basic.scope.pdecl] 7): `class Cache* getCache();` in one file and `Cache*
  getCache() { ... }` in another are one function, and Cache is opaque unless a file defines it, as C++'s is
  incomplete (`sizeof(struct Missing)` is an error). One that the imported C headers write so (`typedef struct Handle
  Handle;`, `struct Handle* next;` in a struct) is declared by them in the global namespace, and `struct Handle*` in
  any namespace names it.
- **Order-independent.** The order of declarations does not matter, but for the order in which globals are built.
  A cycle that cannot be resolved (A contains a B by value and B an A) is an error.
- **Globals** are built at startup in definition order within a file (a global's initializer may read, directly or
  through functions, the globals defined before it in its file); files go in the driver's order, the standard library
  first, and a program must not depend on that order across files (as C++ across translation units). A global the
  interpreter can evaluate is constant initialization, as in C++ ([basic.start.static] 2): whatever reads it, in any
  order, has its value (constant data; a reference to an object of static storage is that address; an object with
  vtable pointers, which no constant of the shared text can name, is built before every other startup function, by
  the constructor the interpreter ran). Every global is built, whether anything reads it or not (an initializer that
  registers something runs, as in C++): globals of namespaces and static data members of classes that are no
  templates; a static member of a class template when an instance of it is used, built where its definition is; every
  one of an instance that an explicit instantiation names (section 3, "Explicit instantiations"), built where that is
  written, in the order of the members' definitions, whatever names it first; and one specialized for an instance
  (`template <> i32 Registry<i64>::loaded = registerIt();`), built where that is written. A static member of a class
  template's instance, or of an explicit specialization, is built before the globals whose initializers name it, as
  clang and gcc build them (C++ leaves their order unspecified, [basic.start.dynamic] 1): `static i32 value = N +
  Sum<N - 1>::value;` gives Sum<100>::value 5050, and a global that names `Late<5>::value` before Late's template in
  its file reads it built; the rest keep the order above (of a cycle of such names, the one first in that order is
  built last). A function defined with GCC's constructor attribute (`private __attribute__((constructor)) void check()
  {...}`, `[[gnu::constructor]]`) runs at startup before the globals of its file are built, such functions in the order
  of their definitions, as GCC and clang run them; one with a priority, on a declaration, a member, a template or a
  function with parameters is an error, and so are the destructor, cleanup and init_priority attributes, which would run
  code at another time.
- **`thread_local`** (a global, a static member or a local) is one object per thread, built by each thread at its
  first use (a local at its first pass), not at startup, and destroyed when the thread ends, the last built first,
  with the temporaries its initializer extended after it (kpp_thread_atexit: on Windows a fiber-local slot's
  callback, elsewhere the C library's `__cxa_thread_atexit`); one built from constant data is built at first use
  too, so that its destruction is registered. The main thread's are destroyed as it ends, before the statics (on
  MSVC targets through the Visual C++ runtime's `__tlregdtor`, on ELF the C library's; windows-gnu keeps the
  fiber-local slot, whose callback runs after them).
- **Objects of static storage are destroyed at the program's end** as in C++ ([basic.start.term]): when main returns
  or `exit()` is called, in the reverse order of the completion of their construction, atexit's functions in that one
  order. Each is registered where its construction completes (kpp_atexit, in the function that initializes it:
  `__cxa_atexit` on ELF, atexit and a list on Windows): a function-local static when its declaration is first passed,
  an object of constant data that needs destroying at its place in the startup order (never in read-only memory); the
  temporaries a static's initializer extended go after it. A destructor that lets an exception out ends the program
  through terminate. `quick_exit`, `_Exit` and `abort` destroy nothing.
- **One multithreaded compiler process** with one symbol table, instead of a process per file: it parses every file
  in parallel and builds the program's symbol tree, then resolves names and types, then generates code, which the
  linker links. **Each template instance is generated once.**
- **A persistent compiler.** The compile server keeps the program in memory between builds, builds again what an
  edit changed, and answers the language server's and the code queries' questions
  ([compile-speed.md](compile-speed.md), "The compile server").
- **No macros and no preprocessor:** a build's configuration is typed `config` constants, and every use of macros has
  a feature of section 7 instead. The parser guesses no macro in kpp source: a name in capitals is a name, and a call
  statement ends with `;` whatever follows it.
- **Inlining across modules.** The program is compiled as several modules in parallel, and a function's body is in
  one of them: kpp inlines trivial functions itself where it emits IR ([compile-speed.md](compile-speed.md),
  "Inlining trivial functions"), and a release build's ThinLTO inlines across modules. `--modules 1` puts the whole
  program in one module.
- **Floating point is strict IEEE:** kpp emits no fast-math flags and no `contract`, and the back end (clang, or
  LLVM's in kpp) compiles the modules with `-ffp-contract=off` for the baseline x86-64 target (no FMA), so no
  multiply-add is fused and every operation rounds as written.
- **The modules are IR text, and kpp reads it itself.** The back end in kpp's process (a Windows debug build,
  [build.md](build.md)) has each module's text read by kpp's own reader of its IR (compiler/src/irreader.cpp), not
  by LLVM's parser: it makes the parser's calls of LLVM's API in the parser's order, giving the parser's module in
  under half its time. What kpp does not write is an error that names it; `KPP_IR_READER=llvm` reads that module
  with LLVM's parser, and `KPP_IR_READER=check` reads each module both ways and fails where the two differ (CI's
  spec configuration debug-info runs so). The text stays the modules' form because it is what a module's object is
  kept by (its hash), what the compile server keeps per function, and what `KPP_BACKEND=clang` and `--via-cpp`
  take. An LLVM upgrade checks the reader against the new parser before it lands ([compile-speed.md](compile-speed.md),
  "kpp's reader of its IR").

### 3. Simple templates

- Templates are for generic types and functions (`Vector<T>`, `max<T>`), not a metaprogramming language:
  compile-time computation is ordinary code that the interpreter runs. Type and value parameters, variadic
  parameters, full and partial specialization, `if constexpr` and constraints are as in C++; `typename` and
  `template` before dependent names are not needed.
- **SFINAE stays**, since imported C++ libraries rely on it: a candidate whose substitution fails is removed, as C++
  removes it. kpp's own code writes `requires`; `EnableIf` and `VoidT` stay in the library for imported code.
  - A constant that a type of the signature writes takes part, as a type does ([temp.deduct] 8): a template argument
    (`Helper<Data (*)(), &T::info>*`, `Size<sizeof(T::field)>*`) or an array's length that has no type for the deduced
    arguments, does not convert to its parameter's type or does not fit it removes the candidate, also where the type
    drops it (`VoidT<Size<sizeof(T::field)>>`), and so does a template's own constant parameter: `f<300>(nullptr)` of a
    `template<i32 N> i32 f(Small<N>*)`, where Small's parameter is a u8. So it is in a constant parameter's type, a
    default template argument, a requirement, a partial specialization's pattern, a deduction guide, a constructor that
    deduces its class's arguments and the signature of a generic lambda, which then takes no call. What the parser reads
    as an array's type and as a subscript is the subscript where its name is no type's, and no length is judged there:
    `Num<TABLE[N]>` with an N of 0, `Num<twice(TABLE[N])>`, `sizeof(x[N])` of a parameter x.
  - So does a template argument written in an expression of the signature, a call's explicit one or a name's
    (`decltype(tag<typename T::Row>(0))`, `Holder<T::count>::value`): one that names nothing for the deduced arguments
    removes the candidate, and the call is never of another overload with the argument left out.
  - An alias template's type takes part as it is for its arguments (`InfoOf<T>*`, for `template<typename T> using InfoOf
    = Helper<Data (*)(), &T::info>`), those that it drops and its default arguments too.
  - So does access: a name that the template may not use for the deduced arguments (`&T::info`, `typename T::Id` or
    `T::info()` of a private member) removes the candidate, as a name that the class does not have does. It forms where
    the class befriends the template or a class around it. A name that an alias template writes is the alias's own use,
    whoever names the alias.
  - What rules a candidate out is asked in C++'s order, and nothing is asked after it ([temp.deduct] 5, 7,
    [over.match.viable]): its constraints, its type as it is written (the result, the parameters, a trailing result),
    and last the arguments' conversions that look into a class. `template<typename C> EnableIf<isText<C>, Value<C>>
    find(const Value<C>&, const typename Value<C>::Key&)` is out of `find<bool>(value, "name")` by its result, so
    nothing looks into Value<bool>, whose declarations may be wrong for a bool. Before all of them, and before its default
    template arguments, come the arguments of the parameters whose types name none of the template's, as clang asks them,
    where their conversion looks into no class: `template<typename T, EnableIf<writes<Slot, T>, i32> = 0> void
    operator<<(Archive&, T&)` is out of `slot << value` by the slot, and nothing asks for writes<Slot, T>.
  - A constructor template converts a value, or takes the elements of a list, only where its type forms for them. A
    deduction guide, and a constructor that deduces its class's arguments, takes a call's arguments only so too.
  - One that has a type, but that the compiler cannot evaluate, tells nothing. It is an error where the choice depends
    on it: "this constant in the type of f cannot be evaluated for T = X, so whether the call may take it is not known".
- **Constraints.** A requires clause is evaluated for a call's deduced arguments: its `!`, `&&`, `||` and parentheses
  over traits (`isIntegral<T>`), concepts, boolean variable templates (`hasBegin<C>`), requires-expressions (each
  requirement must type-check for the arguments) and any other constant expression (`N1 * D2 <= N2 * D1`, `!T()`, which
  asks T's own `operator!`). Its names are looked up for those arguments: `Holder<F>::Value` is the Value of the
  specialization of Holder that F picks. A part that does not form for them (`decltype(declval<T>().str())` for a T
  without `str()`, `Holder<F>::Value == 7` where that specialization declares no Value,
  `isSame<Take<typename T::Own>, i32>` for a T without an Own) is false, as C++'s substitution failure is, and so is a
  `!` over it, which C++ takes for one atomic constraint with it. A clause naming something nothing declares (a member
  that neither the class template nor any of its specializations declares), or one that cannot be evaluated once every
  argument is known, is an error, never a silent pass; while an argument is still dependent, the clause waits. A call of
  a function nothing declares names one where an argument is a type (`__is_union(T)`, a compiler's built-in kpp has none
  of); a call given values only is looked up again in the instance, as C++'s argument-dependent lookup is, and one that
  finds nothing there is a substitution failure.
  - A constrained template parameter (`template<SmallInt T>`, `template<SameSize<int> T>`, a pack's `template<Small...
    Ts>`) checks its concept as a requires clause would, `C<T, X...>`, for each element of a pack. A constrained
    placeholder parameter (`Integral auto x`) is its invented template parameter's constraint; a constant template
    parameter's (`template<Small auto V>`) is checked against the type of its argument, `Small<decltype(V)>`
    ([temp.param] 4). A constrained placeholder anywhere else (a variable's, a result's) is an error: not built yet.
  - An argument of a concept that does not form, `Sized<typename T::Own>` for a T without an Own or `Sized<Small<N>>`
    of a `template<u8 N> struct Small` for an N of 300, leaves those atomic constraints of the concept unsatisfied that
    name its parameter, and no other ([temp.constr.normal] 1.4, [temp.constr.atomic] 3). With it
    `concept Sized = sizeof(T) > 0;` does not hold, `concept Any = true;` does. A requires-expression, a fold and a `!`
    are each one atomic constraint with all that they hold, so `!Never<typename T::Own>` is not satisfied. A compound
    requirement's type-constraint is given its arguments first ([expr.prim.req.compound] 1.3), so that
    `{ t } -> Any<typename T::Own>` is not met.
  - A lambda's constraints (`[]<typename T> requires Small<T> (T x)`, `[](Integral auto x)`, a clause after its
    parameters) are its call operator's: they are checked for each call's arguments, by the traits that ask whether it
    can be called, and where it converts to a pointer to a function.
  - Of two functions alike but for their constraints (the same parameters, and the same const and ref-qualifier, a
    member function without one being as one with `&`, and a template without one as the other template), the more
    constrained is chosen by C++'s subsumption ([temp.constr.order]): the constraints normalized through the concepts
    they name, an atom being an expression with the arguments it is evaluated for, so that the atoms a concept defines
    are the same wherever it is named, while `requires integral<T>` written in two templates is two atoms. Constraints
    neither of which subsumes the other leave the call ambiguous, an error.
  - Constraints decide between two templates only where their template parameters are equivalent, each with the one at
    its place ([temp.over.link] 6): two types, two constants of one type or two templates of equivalent parameters, and
    both packs or neither; their names and default arguments are no difference. So `f(1)` is ambiguous between
    `template<typename T, i32 N = 2> i32 f(T)` and `template<typename T, typename U = T> requires Small<T> i32 f(T)`.
  - A class template's constrained parameter, and an alias template's, is checked where the template is named with its
    arguments ([temp.names] 8): an argument that does not satisfy it is an error ("Brief<double>: T = double does not
    satisfy Short"). An overload whose parameters or result name one so for the call's arguments is no candidate, and a
    requirement that does is false. A partial specialization's constraints are checked for the arguments it deduces: one
    whose constraints do not hold does not match, and of two with the same patterns, the one whose constraints subsume
    the other's is taken. As between functions, their template parameters must be equivalent, and each stand at its
    place in both patterns: `template<typename A, typename B> struct C<Two<A, B>>` and `template<typename B, typename A>
    requires Small<A> struct C<Two<A, B>>` are ambiguous.
  - A requires clause after a function's parameters constrains a template, or a function of a class template; on any
    other function it is an error ([dcl.decl] 4), since no call would ask it, and so it is on a virtual function
    ([class.virtual] 6), which each instance of its class has in its table.
  - A function of a class template whose clause its class's arguments do not meet is called and named by nothing, also
    where it is the only one of its name: with `i32 of() const requires (sizeof(T) < 8);`, `Local<i64>().of()` is an
    error ("Local<int64>::of cannot be called: its requires clause does not hold"), so is `&Local<i64>::of`, and a
    requirement that does either is false. It is declared all the same, so it hides its base's function of that name.
  - The destructor that ends a class's objects is the one whose clause holds, the more constrained of two. An instance
    of the class for which none holds, or two of which neither is the more constrained, is an error ([class.dtor] 4).
  - The parameters of a requires-expression belong to it: one whose type does not form for the arguments, or names what
    the code may not name, makes it false, whether or not a requirement names the parameter. So
    `requires (typename T::Own* own) { sizeof(T); }` is false for a T without an Own, and of a pack
    `requires (typename Ts::Own... own) { ... }` where one element has none.
  - A compound requirement checks its result's type-constraint (`{ t.size() } -> Integral` is
    `Integral<decltype((t.size()))>`), and a nested requirement (`requires sizeof(T) <= 2;`) must evaluate to true:
    one that the compiler cannot compute, a call of a C function in it, is an error, neither met nor not met.
  - A requirement about a call, a signature's `decltype(f(x))` and std::isInvocable ask for the call's parameters too:
    one that takes a value is made of its argument, so where a class cannot be copied, `take(a)` of `i32 take(NoCopy)`
    is no call. Of a parameter pack each element is asked beside its own argument: `take(a, b)` of
    `template<typename... Ts> i32 take(Held<Ts>... held)` for Held<i32> and for Held<i8>.
  - A type-constraint names a concept ([temp.param] 2, [expr.prim.req.compound] 1.3): one naming a variable
    template, a function or, in a compound requirement, a type is an error, as C++'s "expected concept name"; a
    template parameter's type name is a constant parameter of that type (`template<Mode M>`). What a class declares is
    never a concept, so `template<typename T, T::Size S>` needs no `typename`, whatever concept is named Size too
    ([temp.res.general] 4). The library's SameAs, DerivedFrom, ConvertibleTo, EqualityComparable, Integral,
    SignedIntegral, UnsignedIntegral, FloatingPoint, Invocable, RegularInvocable and Predicate are concepts, defined as
    C++'s `<concepts>` defines them, so that they subsume one another as there.
- **Deduction from several arguments:** a template parameter that two arguments deduce gets the same type from
  each, else the template is no candidate ([temp.deduct.type] 2): `f(1, 2.5)` of `template<class T> f(T, T)` takes
  another overload or has none.
- **The errors of C++'s first phase and of its overload resolution:**
  - A call that no candidate takes, function templates among them, is an error naming each candidate's reason, as
    C++'s "no matching function": constraints the deduced arguments do not satisfy, a signature that does not form
    with them, an argument a plain function's parameter does not take: "no make takes (int32): with T = int32, its
    result type does not form (line 1)". It names them where every candidate's reason is sure (no pack, Text, C
    ellipsis, explicit template argument or argument of a type not known); a deduction conflict has its own error.
  - A copy-initialization of a class from a value that nothing converts is an error ([dcl.init] 17.6.3): no
    constructor of the class takes it (as an lvalue or an rvalue), no conversion operator of its class gives one, it
    does not derive from the class. A variable's `Foo f = 7;`, an argument, a return value, `f = 8;` through the
    implicit operator=: "an int32 does not convert to Foo: no constructor of Foo takes one, and an aggregate takes its
    values in braces (Foo{...})". Braces and parentheses initialize an aggregate. A call of a single plain candidate
    has the function's result type whatever its arguments, so a call around it picks by that.
  - A class template, an alias template or a variable template named with too few or too many template arguments is
    an error ([temp.arg] 4), in a type, in a qualifier (`Box<i32, i32>::size`) and in an expression, an object made by
    a call (`Box<i32, i32>()`) as one made with braces, and so is every other wrong argument below: "Pair takes 2
    template arguments, 1 given", "Def takes 1 to 2 template arguments, 0 given", "Variadic takes at least 1 template
    argument, 0 given". A default written on another declaration of the template counts; a
    nested class template's count is its own parameters', not its enclosing template's. A template template parameter is
    held to its own list in the template, and in an instance to what the template bound to it needs at least, in the
    class's declarations and in the functions that are used: "Made, here Entry, takes 2 template arguments, 1 given"
    (those too many are left out, below). Template arguments for a
    class or an alias that is no template are an error too: "Plain is not a template: it takes no template arguments,
    1 given". An alias's own name in its type is what is around the alias (`using Option = Option<T>;`).
  - A type name nothing declares anywhere in a template is an error in the template's own walk, used or not, as in
    C++'s first phase. A name its parameters decide stays its instances': `typename T::Inner`, a member of a class a
    decltype names, a name in a class with a base its parameters decide.
  - A template named with a value argument that is no constant the compiler can evaluate (a C function's result), one
    written or a parameter's default, a type's too (`typename U = Num<limit<T>()>`), names no class, type or value,
    since which one the argument picks, and whether two such names mean the same, is not known: an error naming the
    argument where the name is written (a type, a qualifier, an alias of the member a class's instance gives), and the
    code generator's where it needs such a type. A default that no parameter decides is told at the default: "the
    default argument for N is a constant the compiler could not evaluate".
- **Default template arguments** add up over a class template's declarations in its scope, as in C++ ([temp.param]
  12): one written only on a declaration before the definition is taken where the class is named and where a partial
  specialization is matched, in terms of that declaration's parameters, whose names may be others (`class C =
  Less<K>` beside a definition naming them Key and Compare).
- **Partial specializations on arrays:** an array type is a template argument (`Kind<int[3]>`, `Kind<T[N]>`,
  `Kind<T[]>`, `Kind<T[N][M]>`; `Take<table[2]>` stays an index for a constant parameter, as `Frac<gcd(N, M)>` stays a
  call), so a partial specialization on arrays matches them, the more specialized of `T[N]` and `T[N][M]` taken. `T[]`
  matches an array of no length alone. Two partial specializations that both match, neither more specialized than the
  other, are ambiguous: an error where the type is named.
- **A pack inside an argument** orders templates as a pack at the end of the list does ([temp.deduct.type] 9), for
  partial specializations, calls and conversion functions: `Width<Row<T>>` and `Width<Row<T, Rest...>>` are more
  specialized than `Width<Row<Ts...>>`, and `f(Row<T, U>)` and `f(Row<i32, Rest...>)` are ambiguous for a
  `Row<i32, i64>`.
- **A `...` expands a pack, and a pack is expanded** ([temp.variadic] 5). The pattern of every `...` names a parameter
  pack that no `...` inside it expands, so `count(n...)` of a plain n, `struct Both : Base... {}`, `[n...]` and
  `sizeof...(T)` of a T that is no pack are errors. A parameter pack is named in such a pattern alone: `Held<Ts> held;`
  is an error, and a fold has its pattern on one side ([expr.prim.fold] 3). Both are said where they are written, in a
  template that nothing instantiates too. A handler declares one exception, never a pack's: `catch (Ts... x)` is an
  error. A `...` around a lambda does not expand the lambda's own pack. `nameof(Ts)` may name a pack, and a name that
  something inside declares anew is that one's.
- **What an expansion expands** ([temp.variadic] 5): every pack that its pattern names, also as an array's element or in
  its bound (`Size<const Ts[3]>::N...`) and in a function's type (`Size<Ts (*)()>::N...`). A pack that has an expansion
  of its own in the pattern is whole there and may be of another length: `Row<Shape<Ts(Us...)>...>` has as many elements
  as Ts, each a function's type with every one of Us, and `Args<T(T...)>::COUNT...` gives each T with the whole pack.
  The type of a pack of parameters is a pattern as well: `[](decltype(args)... more)`. An element may be of any type,
  and a constant of any: an object, a pointer, a function (`template<i32 (*... FS)(i32)>`). `Opt<Ts>` in a pattern is a
  class for each element, and none for an empty pack: those are the ones whose declarations and static assertions are
  checked. So is everything else in a pattern: a constant that a lambda there declares
  (`([&] { constexpr i32 n = sizeof(Ts); use(n); }(), ...)`), an overload that a call chooses, the function or generic
  lambda that it calls, for each element, and for an empty pack nothing.
- **An expansion of more than the pack's name** inside an argument (`Row<Opt<Ts>...>`, `Row<Two<K, Ts>...>`,
  `R (*)(Opt<As>...)`, `Row<T[NS]...>`) matches any number of arguments, none too, in a partial specialization, a call,
  a deduction guide, a conversion function's type and a generic lambda's pointer alike. Each argument has the form
  written and gives an element of the packs it names; what else it names is one for all of them (`Row<Two<K, Ts>...>`
  is no `Row<Two<i32, i64>, Two<i8, i64>>`). An alias template named in it is the type that it writes: with
  `template<typename... Ts> using Opts = Row<Opt<Ts>...>;`, `Row<Opts<Ts>...>` is `Row<Row<Opt<Ts>>...>`. It is more
  specialized than `Row<Ts...>`, while `Row<Two<K, Ts>...>` and `Row<Two<Ks, Ts>...>` deduce each other: ambiguous. An
  expansion before the last argument, `Row<Ts..., i32>`, makes its list deduce nothing ([temp.deduct.type] 9): Ts is
  what a call writes, none where it writes nothing, and a partial specialization with one is an error, since it would
  never match.
- **A value that a template's parameters compute** (`Num<i32(sizeof(T))>`, `Num<N + 1>`, `Num<T::COUNT>`, the length of
  a `T[i32(sizeof(T))]`, `Nums<i32(sizeof(Ts))...>`) deduces nothing, as a member type (`typename Id<T>::Type`) does: a
  partial specialization, a call and a conversion function with one match where it is the argument's once the rest has
  given the parameters. Such a partial specialization is more specialized than one with a parameter there (`Num<N>`,
  `T[N]`), and neither more nor less than one with a number (`Num<4>`): ambiguous where both match. Two such values are
  the same where they are computed in the same words from the same types, so that `Kind<T*, Num<i32(sizeof(T*))>>` is
  more specialized than `Kind<T, Num<i32(sizeof(T))>>`, and of two alike the constraints decide.
- **The type of an expression that a template's parameters decide** (`decltype(h.count)`, `Same<decltype(h.at(1))>*`)
  deduces nothing either ([temp.deduct.type] 5.2). `f(T& h, Same<decltype(h.count)>*)` has its T from h alone; T gives
  the second parameter its type, and an argument that does not convert to it makes f none of the call's candidates. A
  partial specialization `P<T, Same<decltype(std::declval<T&>().count)>*>` is that of `P<Host, Same<i32>*>` where a
  Host's count is an i32, and of no other type beside Host. So it is in a constructor, a deduction guide and an alias
  template, for a function template that a function pointer takes, and for the parameters of a generic lambda,
  `[](auto& x, Same<decltype(x.count)>* p)`: its calls, `std::isInvocable`, its conversion to a function pointer and to
  a std::Function. A generic lambda whose written result or parameter's type does not form for the arguments, or one of
  whose other parameters an argument does not convert to, does not take them: `std::isInvocable` is false, a requirement
  that calls it is not met, and of several functions another is called.
- **Two templates that differ in such an expression, value or constraint alone are two** ([temp.over.link] 4 to 6), from
  their declarations on, as `f(T& h, Same<decltype(h.count)>*)` and `f(T& h, Same<decltype(h.big)>*)` are, or
  `g(T, Num<i32(sizeof(T))>)` and `g(T, Num<i32(alignof(T))>)`; what their parameters are called does not count, nor an
  alias for what it names, and a parameter of the class around one is what it stands for: in a class made for Host,
  `Num<i32(X::COUNT + sizeof(U))>` is `Num<i32(Host::COUNT + sizeof(T))>`. A name counts by what it names, with more or
  fewer namespaces before it (`shop::Priced<T>` and `::shop::Priced<T>` are the same, `yard::Priced<T>` another), but a
  function that a call names alone, with an argument that the parameters decide, by the name as it is written, since the
  argument may bring other functions of it: `decltype(weigh(v))` and `decltype(::weigh(v))` are two. Each definition is
  its own declaration's, a call that both take is ambiguous, a class's own function does not hide the other one that a
  using-declaration brings in, and two such alias templates of one name are an error. A friend declaration of a function
  template lets in the one that it writes alone, with the parameters, the result and the requires clause that it has
  there.
- **A plain function and a template of its type are two as well**, and so are two templates whose headers have other
  parameters: `static i32 make();` and `template <typename T> static i32 make();` of one class have each the definition
  that has its header.
- **What orders two function templates** is what their parameters deduce ([temp.deduct.partial]). A parameter, or the
  part of one, that deduces nothing counts for neither, but a template parameter that it names must be deduced by
  another: `f(T*, typename Id<T*>::Type)` is more specialized than `f(T, typename Id<T>::Type)`, while `f(A, B)` and
  `f(A, typename Id<A>::Type)`, and `f(Two<A, Num<N>>)` and `f(Two<A, Num<i32(sizeof(A))>>)`, are ambiguous for a call
  that both take.
- **Two function templates may have instances that are alike**, of the same arguments and the same types of parameters:
  `f(T, std::Vector<i32>)` and `f(std::Vector<i32>, T)` for a std::Vector<i32>, `f(T, T)` and `f(T, typename
  Id<T>::Type)`, two that differ in their results alone. They are two functions, and a call or a function pointer's type
  (`i64 (*p)(i32) = made;`) has the one that it chose: `f(v, {1, 2})` the first, `f({1, 2}, v)` the second. In the
  program's names such instances have a mark of their template, a hash of its declared type (debugging.md, "Names").
- **A function template that a function pointer of a known type takes** is deduced from that type as a type is, not as
  from a call's arguments ([temp.deduct.funcaddr], [temp.deduct.type]): each parameter from the one at its place and the
  result from the result, a T being the very type that stands there. `i64 (*p)(const Item&) = g;` of `template<typename
  T> i64 g(T)` is `g<const Item&>`, `i64 (*p)() = made;` of `template<typename R> R made()` is `made<i64>`, a pack at
  the end has an element of each parameter left, its first ones those that explicit arguments give (`all<const Item&>`),
  and `template<typename T> i32 f(T*, T)` has no instance for an `i32 (*)(const i32*, i32)`, whose parameters make two
  types of T. A generic lambda's pointer and an explicit specialization (`template<> i64 g(const Item& item)`) are
  deduced so too.
- **What several places deduce for one parameter** of a template must be the same ([temp.deduct.type] 2,
  [temp.deduct.call] 1): a `Two<T, const T>` is no `Two<const i32, const i32>`, `f(Row<Ts...>, Ts...)` takes no
  `(Row<i32, i64>(), 1, 2)`, and `f(T, std::InitializerList<T>)` no `(2.5, {1, 2.5})`, whose list says two types by
  itself. So it is for a function, a constructor, an operator, a generic lambda and a partial specialization. A
  parameter that has its argument written is deduced by nothing, and the call's arguments convert to it; those written
  for a pack are its first elements, the call gives the others (`count<i32>(Row<i32, i64>())`), and so for a lambda's
  call operator (`closure.operator()<i32>(row)`). A call has an argument for each parameter of the instance, whoever
  gave its pack's elements: `given<i32, i64, i32>(1)` of `given(Ts... values)` is an error. A function's pack of
  parameters that has others after it deduces nothing ([temp.deduct.type] 5.7) and has the elements written for it, else
  none: `f(Ts... ts, i32 last)` takes `f(1)` and `f<i8>(1, 2)`. The packs of the class around the function are the
  elements of the class's instance there, so in a class of an empty pack Us the Ts of `f(Ts... ts, Us... us)` stands at
  the end and is deduced.
- **What a constant deduces.** A constant is an argument for a constant parameter of its very type alone
  ([temp.deduct.type] 20), each one of a pack too: `template<i32... Is> i32 f(Row<Is...>)` takes no `Row<1, usize(2)>`.
  What the parameter's type names is deduced from the constant's type: T of `template<typename T, T I> i32 f(One<I>)`,
  of `T* P` and `T C::*M`, R and As of `R (*F)(As...)`, each of Ts in `Ts... Is`. Another place that deduces the same
  parameter must agree, as any two. It is so for calls and for partial specializations.
  - An array's bound says a number and leaves the type to the other places: `template<typename T, T N> i32 f(T (&)[N])`
    has N of the element's type and takes no array of f32, and `f(T, i32 (&)[N])` has N of the first argument's type.
    Where nothing else gives the type it is usize ([temp.deduct.type] 18). A number that the type does not hold is no
    argument: `template<u8 N> i32 f(i32 (&)[N])` takes no array of 300 elements.
  - Of two templates the one whose parameter's type says more is the more specialized: `i32 I` beside `T I`, `T* I`
    beside `auto I`, `const T* I` and `R (*F)(As...)` beside `T* I`, an array with `T N` of its element's type T beside
    one with `usize N`.
  - The constants of the library's IndexSequence and InPlaceIndex are of i32 and deduce a parameter of any integer type,
    as C++'s of size_t are written, which is then a constant of that type (stdlib/tuple.md).
- **The name of a function template, or of several functions, given to a call** (`given(only, i64(1))`, `&only` alike)
  has no type by itself: the parameter that takes it chooses the function ([over.over]), and the function called is
  chosen with it. A candidate takes the name where its parameter is a pointer or a reference to a function, or a pointer
  to a member, whose type one of them has, or a class that a marked constructor makes of such a pointer. To deduce from
  ([temp.deduct.call] 6) the name says nothing where a template is among its functions, and of plain functions alone the
  one type of theirs that fits the parameter; the other arguments, written ones and default arguments say the rest:
  `given(only, i64(1))` of `template<typename T> i32 given(i32 (*f)(T), T x)` is given<i64>, wherever the name stands. A
  `void*`, a bool, a number, `...` and a parameter deduced from the name itself (`template<typename F> i32 whole(F f)`)
  choose none, which is an error. A name whose template arguments, written or default ones, make it one function is that
  function (`whole(only<i64>)`). It is so in a constant, in a declaration whose class arguments are deduced (`Plain
  p{only, i64(1)};`), in a function's signature, and in a requirement, which is not met where nothing chooses the
  function.
- **A variable whose type its initializer gives** gives a name of several functions no type to be chosen by:
  `constexpr auto CALL = &two;`, `auto*`, `auto&`, `decltype(auto)`, `Plain p{&two};` and `std::Vector calls{&two};` are
  errors, in a function, in a namespace, for a static member and in an instance alike. The guide or the constructor that
  gives a class's arguments, and the other elements of a list, may ask for one of them:
  `constexpr Guided GUIDED{&two, i16(5)};` with `template<typename T> Guided(i32 (*)(i64), T) -> Guided<T>;` has the
  `two(i64)`.
- **The name of a function template whose template arguments make no function of it** names none ([temp.deduct.general]
  8): where its type or one of its default template arguments does not form with them, where its requires clause is not
  satisfied, and where nothing gives one of its parameters. `&owned<Bare>` of
  `template<typename T> i32 owned(typename T::Own x)` is an error, "no function template `owned` is a function with the
  template argument given to it: with T = Bare, the type of its parameter 1 does not form", and
  `requires { &owned<T>; }` is not met for that T. The name is judged together with what its target gives: a parameter
  that the arguments leave open, one with a default argument, more elements of a pack
  (`i32 (*two)(i8, i32) = &counted<i8>;`). Of several function templates of the name it is the one that the arguments
  make a function.
- **A variable template's partial specializations** are chosen among as a class template's, a member variable template's
  too: the primary's default arguments stand for those that a specialization leaves out, the most specialized one is
  taken, and two that match, neither more specialized than the other, are an error where the variable is named.
- **A class derived from a template's instance** deduces a parameter from that instance ([temp.deduct.call] 4.3):
  `f(const Opt<T>&)`, `f(Opt<T>*)` and `f(TT<T>)` take a `struct Plain : Opt<i32>`. The class itself goes first where
  the parameter matches it, then its bases, direct or not: `f(Chain<T*>)` given a Chain<i32> deduces from its base
  Chain<i32*>. Of two that match, one derived from the other, the derived one is taken; two others leave the function
  no candidate.
- A partial specialization of a class or variable template one of whose parameters no argument it writes deduces
  (the parameter only in a value computed from it, `F<BoolConstant<isInt<T>>>`, in a name qualified by it, in a
  decltype, or in no argument) never matches, and is an error where it is declared, as C++ makes it ill-formed
  ([temp.spec.partial.match] 3).
- A template argument that reads both as a function type and as a call or a built-in type's cast
  (`Holder<std::size(values)>`, `Pick<bool(flag)>`; the parser keeps both) is the call or the cast where a name of the
  type reading is no type (a function, a variable, an enumerator, a constant parameter, a trait's value, one that a
  using-declaration names too), and the function type where each is a type, as in C++ ([temp.arg] 2 prefers the type
  only where both readings are valid).
- A template argument of the other kind than its parameter is an error where it is written: a value for a type
  parameter ([temp.arg.type] 1: `Box<5>`, `Box<flag>`, `Box<bool(flag)>`), a type for a constant parameter
  ([temp.arg.nontype] 2: `Pick<i32>`, `Pick<bool(Thing)>`), a class template's, an alias template's and a variable
  template's, in a type, in a qualifier and in an expression. `Box<N>` of a template's constant parameter N is one in
  that template, whether or not an instance is made.
- A template argument in braces initializes its parameter ([temp.arg.nontype] 1): `run<{.flatten = true}>()` is
  `run<Settings{.flatten = true}>()`. A value that narrows in it is an error where it is written, and leaves a function
  no candidate and a requirement unmet, as `Small{300}` does ([dcl.init.list] 7).
- The arguments that a template's code, its requires clause too, gives another template are checked, their kinds, the
  constants' fit and the other template's constraints: in the template itself what none of its parameters decides, the
  rest (the value of a `noexcept(...)` and of a requires-expression too) with each instance, as C++ makes its parts
  ([temp.inst] 3):
  - What the declarations of a class template write, used or not, with each instance that something looks into: its
    bases, the types of its members, its functions' parameters and results, its aliases, the values of its unscoped
    enumerations, its friends, the parameters of its member templates and the patterns of their partial
    specializations; a name inside a `decltype`, a `sizeof` or an array's bound there too, and an argument written with
    the class's own constant, enumerator or alias (`static constexpr i32 K = N * 100;`, `Small<K>* small;`). Bases and
    parameters that expand the class's pack (`Small<sizeof(Ts)>... parts`) are judged for each of its elements.
  - What only a use needs, where it is used: a function's body, default arguments and noexcept, an initializer, a
    scoped enumeration's values, a nested class's declarations.
  - What the constraints of a member template, a member function or a generic lambda name, where they are asked
    ([temp.inst] 17).
  - What an alias template, a variable template's type or a default template argument writes, where the template is
    named: "Alias<300>: a template argument narrows 300 to uint8, Small's N".
- The arguments that a specialization of a class or variable template is for are checked as a use's are: `template<>
  struct Small<300>`, `template<typename T> struct Pair<T, 3>` where the second parameter is a type, more arguments than
  the template has, or ones that do not meet its constraints, are errors where the specialization is written.
- A template template parameter takes a template with the parameters it asks for ([temp.arg.template] 3): each a type, a
  constant or a template as its own list says, a constant of a type that the list's converts to, any number of them
  where the list has a pack, and default arguments or a pack for those that the list has no more. A type, an instance
  or another template is an error where it is written, in an instance too; an overload, a partial specialization or a
  pattern (`const Box<T, N>&`) that asks for another does not match. A parameter that asks for more than its template
  has makes the template's class of the arguments that it takes: `S<V, A>` with S a `Store<T>` is `Store<V>` (code
  converted from C++ names the containers with their allocator, which the library's have not). A pattern does not
  match so, nor `TT<T>` a `Two<i32, i64>`, and a function that asks for more is called only where no other takes the
  template. The default arguments of the parameter's own list complete what it is applied to (`C<i8>` of
  `template<typename T, typename U = i32> class C` is C<i8, i32>), before those of the template bound to it.
- A name through an alias that a class template declares is a member of the type that the instance's arguments make of
  the alias: with `using Policy = typename Select<T>::Type;` in Container, `Container<Item>::Policy::LIMIT` is the LIMIT
  of the Type that Item's specialization of Select has. It is so in an expression, a type, a base clause
  (`struct Belt : Container<Item>::Policy`), a using-declaration, a requirement and a template's code, through a class
  derived from the instance and an instance that holds it, for an enumeration, and for an alias template with its
  arguments (`SelectT<Item>::LIMIT`, `struct Belt : SelectT<Item>`). The bases and aliases of an instance's member class
  template, `Container<Item>::Of<i8>::LIMIT`, are those that the arguments of both classes make. A name that the type
  does not have is an error, "Fast has no member 'LIMIT'", and a requirement that is not met, whatever the class has
  that the unspecialized templates name. So is each name past an alias that the arguments make a number, a class that is
  only declared or no type at all (Item's Select has no Type): "Container<Item>::Policy is no type:
  `using Policy = typename Select<T>::Type;` forms none there". A pointer or a reference has no members, as in C++:
  `using Pointer = Belt*;` names none of Belt's, nor does `T::LIMIT` with T = Belt&, which a forwarding `T&&` deduces
  from an lvalue, nor does `decltype(belt)::LIMIT` with `Belt& belt`; `std::RemoveReference<T>::LIMIT` does.
- A type in a template's signature that is a member of what the parameters decide is the member of whichever class the
  arguments make: `typename T::Unit`, `typename T::template With<U>` with the arguments that are written there,
  `typename Traits<T>::template With<U>` and `typename Traits<T>::Type::Own` of the specialization that T picks, and
  `typename TT<T>::Type` of the class that a template template parameter makes. It is so in a result, a parameter, a
  default argument and a base clause, through aliases, derived classes and using-declarations. `Take<T::template With>`
  is given that member template itself. It deduces nothing, and arguments whose class has no such member, or one that
  does not take what is written, leave the function out of the choice.
- A name that a type does not have, `typename T::Inner`, `T::count`, `T::make()`, `typename T::template With<i8>` or
  `decltype(x)::Inner`, is an error of the instance whose arguments make that type, wherever its code writes it: "Bare
  has no member 'Inner'", "int32 has no member 'Inner'". What the declarations of a class template name is judged with
  each instance that something looks into, used or not, its member templates' declarations and its friends' names
  (`friend i32 Take<typename T::Inner>::run();`) too, and a body, an initializer or a default argument where it is used
  ([temp.inst] 3). What a template writes of its own parameters, the default argument or the type of one of them, an
  alias's or a variable's type, is judged where the template is named: `Slot<Bare>` of
  `template<typename T, typename U = typename T::Inner> struct Slot` is an error, "Slot<Bare>: Bare has no member
  'Inner'", and so is `InnerOf<Bare>` of `using InnerOf = Take<typename T::Inner>;`, "InnerOf<Bare> is no type". A
  constant, a variable or a function has no members either: "'Bare::LIMIT' names no class, enumeration or namespace". A
  class template's instance has the bases that its arguments give: `this.count` in a Box<Bare> of
  `template<typename T> struct Box : T` is "Box<Bare> has no member 'count'". In a signature, and in what the default
  arguments of a function template write, such a name leaves the function out of the choice, one that an alias template
  drops too (`std::VoidT<void (*)(typename T::Inner)>`), and in an expansion one of any element. A requirement that
  writes one, anywhere in it, is not met: `requires { take(T::count); }`,
  `requires { typename Take<typename T::Own>; }`.
- A name that is there but is no type is an error where a type is written, in the instance whose arguments make it one
  too: a constant, a variable, a function, an enumerator, a variable template ("'Own' is a variable, not a type"), and
  as the argument for a type parameter, a trait's too ([temp.arg.type] 1). The name of a class, alias or enumeration
  template without its arguments is no type either: `Box* box`, `Take<Box>`, `std::isSame<Box, i32>`. A class template's
  stands for its instance in its own code, for the class whose arguments an initializer gives (`Box box(1);`,
  `new Box(1)`, `Box(1)`, a constant parameter's type), and for the template where one is asked for. In a signature such
  a name leaves the function out of the choice, and a requirement or an atomic constraint that writes one is not met, as
  with a name that is not there.
- A type's name where a value is wanted is an error of that instance too, `T::Own + 1`, `take(T::Own)`, `object.Own` or
  `Count<T::Own>` of a T whose Own is a type ("'Own' is a type, not a value"), and so is the name of a class, alias,
  enumeration or variable template without its arguments. It leaves a function out of the choice in a signature, and a
  requirement that writes one is not met: `requires { T::Own + 1; }`, and `requires { T::Own; }`, which asks for a
  value: `requires { typename T::Own; }` asks for a type.
- **A type that cannot be made of the arguments does not form**, as in C++ ([temp.deduct.general] 11). There is no
  pointer to a reference nor to a function type with `const` or `&` behind it, no reference to void nor to such a
  function type, no array of void, of references, of functions or of arrays without a length, no function that returns
  an array or a function, no member pointer to void or to a reference and none to a member of what is no class, no
  object of type void or of a function's type, and `new` makes no reference; a parameter may be void (8.5). `T*` of a T
  that is a reference, `T&` of void and `i32 T::*` of an i32 leave a function out of the choice, written in its type, in
  a default template argument or in a constant (`i32 N = sizeof(Take<T&>)`), match no partial specialization, and leave
  a requirement not met and an atomic constraint not satisfied. In an instance's code and declarations such a type is
  that instance's error, "there is no reference to void (in T = void)", and written plainly it is an error.
  `std::AddLvalueReference<void>` is void. A function is declared by the name of its type with `extern` alone:
  `extern "C" Unary abs;` of `using Unary = i32(i32);`.
- **An expression that nothing evaluates is judged as one that is**: the operand of `decltype`, `sizeof`, `alignof`,
  `noexcept` and `typeid`, what a requirement writes, and the part of a constant that its value does not need. One of
  its parts that is no expression leaves the whole without a type, whatever stands around the part.
  `sizeof(twice(host[1]))` of a Host without an `operator[]` is an error, "Host has no operator[] that takes (int32)",
  and so are `static_assert(true || host[1])` and `Count<(true ? 4 : host[1])>`; in an instance it is the instance's,
  "(in T = Host)". What the parameter of a generic lambda or the variable of a `for constexpr` decides is judged with
  each of its arguments, in an instance too. In a function's type, a default template argument, a partial specialization
  or a requires clause such a part leaves the template out, and a requirement that writes one is not met:
  `requires (T t) { taken(t.size()); }` of a T without a `size`. `Count<(N || T::LIMIT)>*` is the type of no parameter
  for a T without a LIMIT, whatever N is. A requires clause's `&&` and `||` alone stop at the condition that decides
  ([temp.constr.op]).
- The template arguments that a call writes, and those of its class, are put into the parameters' types before the call
  deduces the others ([temp.arg.explicit] 3): `take<Host>(with)` of a `take(typename T::template With<U>*)` takes a
  `Host::With<i32>*` and makes U an i32.
- A class template or an alias template that a using-declaration brings in (`using lib::Box;`, in a namespace, a block
  or a class) is that template where a template is asked for: `Take<Box>`, `isInstanceOf<T, Box>`.
- A member template of a class template's instance is another template in each instance: `Take<Outer<i64>::Inner>` and
  `Take<Outer<i8>::Inner>` are two classes, each with its own static members, and `TT<i8>` in the first is
  `Outer<i64>::Inner<i8>`. A member alias template is given so too (`Take<Outer<i64>::Size>`).
- A constant argument converts to its parameter's type as a converted constant expression does ([expr.const]): a number,
  an unscoped enumerator's too, to a type that holds it (`Small<WIDE>` of a `u8` parameter is an error where WIDE is
  300), a pointer to a function, to a member or to an object only by qualifications, a lost `noexcept` or nullptr, no
  scoped enumerator to an integer, no integer to an enumeration or a pointer. Another one is an error where it is
  written, "a template argument of type int64 Base::* does not convert to int32 Base::*, the type of Read's M"; a
  function template it is written for is no candidate while the call has another.
- **A function as a template argument** is its name, with or without `&`, in parentheses or not; one that is called on
  an object is `&Reader::read`. The parameter's type chooses the function as a function pointer's does ([over.over]):
  with `template<i32 (*F)(i64)> struct Take`, `Take<&two>` is the plain `two(i64)`, and where there is none the
  template's `two<i64>`. For an `auto` parameter the name must say one function by itself, `Any<&alone>` or
  `Any<&two<i64>>`; one that says several is an error, and a requirement or a function's signature that writes it does
  not form. Template arguments written for it mean the templates of the name alone, so that `Take<&two<i64>>` is never
  the plain one. An instance is one argument however it is written: `Take<&loop<i64>>`, `Take<loop>` and a Take given a
  constant pointer to it are one class. A name that gives no function of the type is an error.
- **Explicit instantiations.** `template` with no parameters after it, at a file's top level or in a namespace, names an
  instance and declares and defines nothing ([temp.explicit]). `template class LuaStruct<MapSettings>;` builds every
  static member of the instance at startup, those of the classes nested in it too, and `template i32
  Registry<i32>::loaded;`, by its type and name, that one. An instance or a member that a specialization defines is the
  specialization's: nothing more is built. A function's (`template i32 twice<i32>(i32);`) and `extern template` ask for
  nothing, as each instance is made once, where it is used; the names in them are not looked up. Errors:
  - one that defines something, a body or an initializer: "an explicit instantiation (`template` with no parameters
    after it) defines nothing: write `template <>` for a specialization, the parameters for a template, or no
    `template`";
  - one that names no instance: a class without its arguments, a class that is no template's instance, a variable that
    is no static data member of one or has another type than is written;
  - one written in a class or a function, and `private` before one (section 15);
  - a variable template's: "the explicit instantiation of a variable template is not built yet (an instance that is
    used is made without it)".
- **Explicit specializations of functions** ([temp.expl.spec]): `template<>` before a function specializes a function
  template, a member template or a member function of a class template's instance (`template<> i32 Box<i32>::size()
  const {...}`), the one whose parameters, result, const, volatile and ref-qualifier it writes; one that fits none is an
  error. The names in it are looked up where it is written, so its template's parameters are no names there, and those
  in the `<...>` of its own name outside the class or the namespace it names ([basic.lookup.unqual] 7). One without a
  body promises its definition elsewhere: a use of one that has none is an error, as a use of one that is `= delete` is,
  never a run of the template's body. A specialization is its template's instance for those arguments, no function of
  the name beside the template: `i32 (*p)(i64) = one;` has the plain function of that type where there is one, else the
  template's instance, whose code is the specialization's, and its address is one, in a constant too. Not built yet: one
  that is `= default`, an error that says so.
- **Class-type template parameters** (C++20 [temp.param] 6): `template<Fixed F>` takes a constant of the class, a named
  constexpr object or a brace list (`scaled<Fixed{3, 14}>()`). The argument is the object's value, its parts (bases,
  then data members) each a number, bool, char or enumeration value or an object of such parts (TypeTable::objectValue,
  printed `Fixed{3, 14}`): arguments of equal parts are one instance, floating parts by their bits (0.0 and -0.0 are
  two), and a specialization for one object is that one's alone. In the template the parameter is a constant lvalue of
  that value, one object per value (codegen's linkonce_odr `template.object.Fixed{3, 14}`, so `&F` is the same in every
  instance given it); the evaluator reads it as the object. A part of a pointer or reference type gives no argument: an
  error at the use, not built yet. The parameter's type may be a class template's instance (`template<Box<2> B>`) or a
  class template named without arguments, a placeholder for a deduced class type (`template<FixedString S>`): its class
  is deduced from the argument as `FixedString S = "hello";` deduces it ([temp.arg.nontype] 1). An argument that is no
  object of the class becomes one as that copy-initialization makes it, by an implicit constructor the evaluator runs
  (`lengthOf<"hello">()`).
- **Constant parameters of a reference type** ([temp.param] 8): `template<const Kernel &K>`, `template<i32
  (&table)[3]>`, `template<auto &x>` take the name of a variable with static storage (a global, a static data member, a
  function's static local), of any type, constant or not. The parameter is that variable: its value is read where the
  code reads it, in a constant expression where the variable is a constant, `&K` is its address, and `K` as a further
  template's argument names it. A value and a local variable are errors: "a template argument of type int32 that names
  no whole variable with static storage does not convert to const int32&, the type of read's n". Not built yet: a part
  of a variable (`Take<table[2]>`), the same error.
- **Variable templates:** a use is the instance's value, the initializer evaluated for the use's arguments. Its object
  (`&hasBegin<C>`, a reference or a Text piece bound to it) is a constant global per argument list holding that value; a
  builtin trait (`isSame<A, B>`) has none, and a reference binds a temporary. One that is neither constexpr nor const is
  no constant: its object per argument list starts with that value. One whose initializer is no constant is built at
  startup, as any other global is, a `thread_local` one by each thread.
- **Instantiation depth:** a function instance asked for through a chain of more than 64 instances, each asked for by
  the previous one's body, is an error naming the last two, so that a template that instantiates itself with ever
  larger arguments stops. C++ allows 1,024 nested instantiations but counts fewer of them (a function body's calls
  are instantiated later, not nested); kpp counts every link of the chain. The checker's instances nest as deep
  (Walker::maxInstantiationDepth): `std::get<I>` of a Tuple is a chain of I + 2 instances.

### 4. Our own standard library

- **No C++ std.** kpp's library is smaller and written in kpp: one UTF-8 `String` with the small-string optimization (no
  traits, character type or allocator parameters; allocators passed at run time), Vector, SmallVector, HashMap,
  Optional, Span, UniquePtr, Function, text output, sorting, and wrappers of files and the OS. Small streams: what C++
  code reads and writes through iostreams (InStream, OutStream, file and string streams, cout, the formatting state and
  manipulators, as libstdc++'s in the C locale), without locales, stream buffers or wide streams. Its rules
  are written out, self-contained, in [stdlib/](stdlib/), the specification;
  [stdlib-conformance.md](stdlib-conformance.md) lists where the code does not meet it yet.
- **The C++ standard's guarantees.** Each library type that a std type converts to keeps the guarantees the C++
  standard gives that type (iterator, pointer and reference invalidation, complexity, the meaning of return values),
  since converted code relies on them. A faster type that breaks one is a separate, explicitly named type (FastMap
  beside Map). FastMap's and FastSet's entries move without throwing: an entry whose move constructor may throw is an
  error (a static_assert in BTree), since a move that threw while entries shift would leave the tree with a hole and
  its keys out of order. Map and Set take any entry.
- **Containers move elements as C++'s do:** when Vector grows or shifts, HashMap rehashes or stableSort merges, each
  element is move-constructed at its new place and the old one destroyed (`relocate`, Utility.kpp), so that a type
  that keeps its own address can fix it in its move constructor. Where a move is a plain copy, clang makes it a
  memcpy.
- **Sizes are unsigned:** every size, count, capacity, length, index and position is a `ContainerSize`
  (stdlib/core/Sizes.kpp); differences, offsets and comparison results stay signed. npos is the largest size, and past
  the limit a container throws LengthError.
- **Container sizes are u64:** `ContainerSize` is `u64`, with no switch, so that there is one String, one Vector and
  so on. String is 32 bytes, Vector 24.
- **Comparisons.** `a <=> b` yields `strong_ordering` (strong, weak and partial ordering all convert to it), compared
  with 0 as in C++. C++20's rewrites hold: a class with `operator<=>` has `<`, `>`, `<=` and `>=`, and a defaulted one
  orders by its bases and members in turn and gives `==`.
- **`a != b` is only ever `!(a == b)`:** declaring an `operator!=` that returns bool is an error, a member or a free
  function, written, defaulted or a template ("operator!= returning bool is not declared in kpp: write only ==; a != b
  is !(a == b)"; Walker::checkNotEqualOperator), since a written one can only repeat `==` or disagree with it. An
  `operator!=` returning another type is allowed: a SIMD mask or an expression object, where C++'s rewrite does not
  apply. The converter drops a bool `operator!=` where it is provably the negation of its scope's `==` of the same
  parameters (`= default`, `!(*this == p)`, a body whose terms or statements are the `==`'s negated), makes it the `==`,
  each return negated, where its scope has none or where that `==` is `!(a != b)` (which goes), drops one declared beside
  an `==` with neither ever defined, and lists the others for review (ProgramPasses.inl, withNotEqualsDropped): those
  stay as written, kpp's error above. One declared in one file and defined in another is decided at its definition, and
  its declaration goes with it (a partial specialization's own, not its template's). A virtual one goes so only where
  no class that may derive from its class (an alias read as the type it names, a base that is a template parameter as
  any class) has an override of `==` or `!=` taking that `==`'s parameter type (C++ overrides the two apart, kpp has
  one `==`), and otherwise only where it is `!(*this == p)`.
- **Literal suffixes** are C++'s, with no using-directive: `"text"sv` is a std::StringView and `"text"s` a std::String
  (`L"text"sv` a std::WStringView, `L"text"s` a std::WString), the parser's call of `std::operator""sv` or
  `std::operator""s` with the literal and its length, its zeros counted. Any other suffix not starting with `_` is an
  error, as in C++ where no literal operator has it, and so is a program's literal operator of one ([over.literal] 8:
  C++ reserves them for the library); a program's own keep the `_` (`operator""_km`). A string literal with a program's
  suffix is `operator""_x<"abc">()` where the operators the name finds include a string literal operator template (one
  constant template parameter of a class type, no function parameter: `template<FixedString S> R operator""_x()`), and
  `operator""_x("abc", 3)` otherwise ([lex.ext] 5): the parser writes the nodes of both and the lookup of each walk
  chooses (CallExpr::literalForms, GlobalScope::Impl::chooseLiteralForm).
- **Structured bindings** are tuple-like through the library's `TupleSize` and `get` (std::tuple_size, std::get), as
  in C++: when `TupleSize<E>` has a member named `value` (a full or partial specialization for E; the primary
  `TupleSize` is empty), `auto [a, b] = e` names exactly `value` names, and binding i names a hidden `auto&& a =
  get<i>(e)`. That is `e.get<i>()` when E has a member function template `get` whose first template parameter is a
  constant, else a `get` of the global scope or of E's namespace (argument-dependent lookup), never a member or local
  named `get` where the binding is written. Any other object (an array, a class without `TupleSize<E>::value`) binds
  its elements or data members in order, and has exactly as many as there are names ([dcl.struct.bind] 3, 5): another
  number is an error, as is a binding of a class whose data members are not all in one class or that has an anonymous
  struct or union, and of what is neither an array nor a class. Two simplifications against C++: e is passed to get as
  an lvalue (C++ passes an xvalue when the hidden object is no reference, to pick a `get(E&&)`; the library's get
  takes `E&` and `const E&`, which name the same element), and a binding's type is what get gives without its
  reference, which is also what `decltype(a)` gives (C++ takes it from `std::tuple_element<i, E>::type`; the two agree
  whenever get returns the element by reference). A get that returns a value gives the binding that value, which lives
  as long as the binding. A count other than `value`, or a `value` that is no constant, is an error. The hidden object
  of `auto [a, b, c] = arr;` (no ref-qualifier) given an array is an array of its type, cv from the declaration, each
  element copied from arr's (moved from an xvalue), as C++ has it ([dcl.struct.bind] 1), and a range-for's `auto [u,
  w]` over arrays copies each element alike.
- **`<regex>`** is the library's Regex ([stdlib/regex.md](stdlib/regex.md)): ECMAScript's grammar alone, over bytes in
  the C locale, matched as ECMAScript's backtracking is, on a stack of its own in the heap. The other grammars (basic,
  extended, awk, grep, egrep) are not declared, so a program that names one does not compile; groups and lookaheads
  nest at most 250 deep (error_space).
- **`<complex>`** is the library's Complex ([stdlib/complex.md](stdlib/complex.md)), of f32 or f64 parts. Its values
  at zeros, infinities and NaNs are C's (Annex G), as C++ defines them through C's functions, and glibc's where C
  leaves a sign open. A real operand is a real number, as in C and libstdc++ (the imaginary part of 1 - (1 + i0) is
  -0, where the standard's (1 + i0) - (1 + i0) gives +0), and pow of a complex number and an int multiplies by
  repeated squaring in the number's own type, as libstdc++'s does. The functions of a Complex<f32> are computed in f64
  and rounded once.

### 5. Interop: C only

kpp calls C: C headers and the C ABI (the OS's APIs, SDL, Lua, zlib, openssl, curl ...). A C++ library (glm, imgui,
re2, a vendor's SDK) gets a thin C interface or a port.

- **The import.** `extern "C" import "header.h";`, anywhere in the program, imports the header for the whole program.
  The compiler collects the imports, runs clang's preprocessor over them once (cached by the content's hash), parses
  the result in C mode as one more file of the program, and makes each object-like macro that is a constant
  (`EOF`, `MAX_PATH`, `HEAP_ZERO_MEMORY`) a `const auto` declaration. Function-like macros are not imported. A
  header's inline functions are declared, not compiled: a library provides them (the link adds
  `legacy_stdio_definitions` for the UCRT's inline printf and scanf). `--cinclude DIR` adds an include directory.
  Imported declarations are in no statistics or diagnostics unless `--errors` is given.
- **Macros for the import.** `extern "C" define NAME;` and `extern "C" define NAME = value;`, anywhere in the program,
  are macros the imported headers are preprocessed with, before every header, as a C compiler's `-D` (UNICODE makes
  windows.h's TCHAR wchar_t). They are the whole program's, as its imports are: one name given two values is an error
  naming both. A value's macro becomes the import's constant like any header's. The converter writes a C++ source's
  Windows version (its `#define` of NTDDI_VERSION, _WIN32_WINNT, WINVER, _WIN32_WINDOWS or _WIN32_IE) as such a macro,
  `extern "C" define _WIN32_WINNT = 0x0601;`, so that the headers declare what that version has.
- **A program's name that a C header has too** is an error, unless the two are one entity: two names of one type
  (`typedef wchar_t TCHAR;` beside windows.h's TCHAR under UNICODE), or a constant written alike (a header's macro of
  an int's value, which the import writes `const int TRUE = 1;`, beside the program's `const auto TRUE = 1;`).
- **A header's macro of a name the headers declare** (tlhelp32.h under UNICODE: the ANSI PROCESSENTRY32 and
  Process32First, then `#define PROCESSENTRY32 PROCESSENTRY32W` and `#define Process32First Process32FirstW`)
  means in the program what C code after the header reads: PROCESSENTRY32 is PROCESSENTRY32W. The headers' own uses
  of the name, all before the macro, keep what they were written with: the import renames them
  `NAME__before_its_macro`, a function's declaration keeping its C symbol through an asm label, and gives NAME the
  macro's meaning, a typedef of the type or a constant of the function (`const auto _rotl64 = __rolq;`). Such a
  constant is no C symbol: it is named `kpp.macro.NAME`. A macro of an enumerator's name stays a constant of its
  value.
- **A macro constant's body and its type.** A body that computes is a constant, also one that compares, chooses (`?:`)
  or takes a remainder; one with an assignment's `=` never is. Its type is C's: an integer literal's is the first of C's
  list for it that holds its value (`0x80000000` an unsigned int, `3000000000` a 64-bit long or long long, `0x80000000L`
  the target's long or unsigned long, an unsigned long of 32 bits on Windows), and operators convert their operands as
  C's do; a comparison or a logical operator gives an int, where kpp's operators make a bool; a body that is one string
  literal (`"text"`, `L"text"`, in parentheses or not) is a string, and one with a string literal inside a sizeof is a
  number of sizeof's type. String literals beside each other in a body, and the names of macros whose bodies are such
  literals (glibc's `#define PRId64 __PRI64_PREFIX "d"`), are the one literal C reads; a literal beside anything else
  makes no constant, so a use of the name is an error. A choice's or a comma expression's type is that of the operands
  that give its value. A character literal is a number, C's int (`('f')<<8`); one of two to four characters is the int C
  compilers make of it (`'PSOC'`, 0x50534F43). A list (values with commas between them outside parentheses) is no
  constant. A list in braces named for a type as POSIX names pthread.h's static initializers (the name in lower case,
  its `_INIT` or `_INITIALIZER` made `_t`: PTHREAD_ONCE_INIT pthread_once_t's, PTHREAD_MUTEX_INITIALIZER
  pthread_mutex_t's) is a constant of that type, where the headers declare it and each value is a number, a constant,
  NULL or a list of such values in braces of its own (glibc's `{ { 0, 0, 0, 0, PTHREAD_MUTEX_TIMED_NP, 0, 0, { 0, 0 } }
  }`): its value is what C's initializer makes, braces kept where C has them. Any other list in braces is no
  constant. A body whose value is the place of its use (`__LINE__`, `__FILE__`, `__COUNTER__`, through a function-like
  macro) is no constant, as kpp has no use of a macro to expand it at: the import expands each such body twice, on other
  lines of another file, and keeps the ones that come out the same.
- **Macros of other kinds.** A header's macro of a reserved name (`__` first), an implementation's internal, is no
  constant, but one of a plain number (`__LONG_LONG_MAX__`) and one that names another macro, which is a constant
  where that one is (glibc's `#define __BYTE_ORDER __LITTLE_ENDIAN`). A system header's macro that is a call (glibc's
  `#define SIGRTMIN (__libc_current_sigrtmin ())`) or a member's path (`#define input_event_sec time.tv_sec`) is no
  constant: a converted C library has it written out where its code names it. A macro that casts an integer to void*
  (`#define MAP_FAILED ((void *) -1)`, dlfcn.h's RTLD_NEXT) is a void* constant of the value C's cast makes, and one
  that casts an integer to a function pointer type it writes out (`#define SIG_IGN (void (*)(int))1`) a constant of
  that type; stddef.h's NULL is none (kpp writes nullptr), and a header's macro of NULL (`#define WINHTTP_NO_REFERER
  NULL`) or of what NULL is, the literal 0 cast to void* (`#define VK_NULL_HANDLE ((void*)0)`), is a null pointer
  constant, `const auto NAME = nullptr;`, which converts to every pointer type. A macro of a variable's name
  (libepoxy's `#define glBindBuffer epoxy_glBindBuffer`, a pointer to the function that the library sets at the first
  call through it) is a reference to the variable, `auto& glBindBuffer = epoxy_glBindBuffer;`, which a use reads and
  writes as C's does; one of an implementation's internal variable (macOS's and FreeBSD's `#define stdin __stdinp`) is
  none, as the standard library has those names itself.
- **C constructs the import takes:** unions (one block of storage, every member at offset 0), anonymous struct and
  union members, `typedef struct { ... } Name;`, `(void)` parameter lists, MSVC's `__intN`, calling conventions and
  `__declspec`. MS C's anonymous member of a named struct type (`MONITORINFO;` inside MONITORINFOEXW) is, as a
  struct's first data member, a base at offset 0, as C++ has it, so the layout is C's and its members are the
  struct's; anywhere else it is a member with a name of its own. A header's name that is a C++ keyword or kpp's
  `when` (Xlib's `int class;`) is imported as the name with a `_` after it (`vinfo->class_`), the converter's
  spelling of a C file's names.
- **A C function a header declares or defines and kpp declares `extern "C"`** with its parameters is one function,
  its `static` included: a later extern declaration takes a visible static one's linkage (C11 6.2.2p4), and a call
  reaches the header's definition when it has one (MSVC's time.h defines time, localtime, gmtime and mktime `static
  __inline`).
- **C linkage is the entity's.** A function or a variable of a namespace that is declared `extern "C"` and declared or
  defined again without it is C's all the same ([dcl.link] 5): after `extern "C" const char* names[];`, `const char*
  names[] = {"a"};` defines C's `names`, the variable that C code and another namespace's `extern "C"` declaration of
  the name mean. A second definition of it, in another namespace too, is an error.
- **The members of a class in an `extern "C"` block are kpp's**, an enumeration's functions and a static data member too
  ([dcl.link] 5): a member function has its object, and two classes may have functions of one name. A friend function that
  the class declares has the linkage around the class, C's.
- **`#pragma pack`** in an imported header lays its structs and unions out as the C compiler does, every form of
  MSVC's and clang's (`pack(n)`, `pack()`, `push`, `pop`, labels, `show`, `_Pragma`): the import gives each definition
  under a packing `__kpp_pack(n)` after `struct` (applyPragmaPack), and a member's alignment is at most n. A required
  alignment (`__declspec(align)`, an SSE vector, or a class holding one) stays on MSVC's layout and gives way to n on
  Itanium's, as clang's two layout builders have it. A form not understood, and a pragma that lays structs out
  another way (`ms_struct`, `align`, `options`), is an error.
- **`[[packed(N)]]`** after `struct`, `class` or `union`, or before the keyword, lays a kpp class out as `#pragma
  pack(N)` lays a C++ class out, by the same rules: each member's alignment, a base class's and the vtable pointer's
  among them, is at most N, but for a required alignment on MSVC's layout; the class's alignment is at most N and its
  size a multiple of it (`struct [[packed(2)]] WaveFormat { u16 tag; u16 channels; u32 rate; ... }` is 18 bytes,
  `rate` at 4). N is 1, 2, 4, 8 or 16. `[[packed(1)]]` is not `[[packed]]` where an alignment is written on a member
  (Itanium's pack lowers it, GCC's packed keeps it), a member's type has a required alignment (MSVC's pack keeps it)
  or the class has bit fields (off Windows C++'s rules under a pack, section 9, where `[[packed]]` has MSVC's units).
  Another N, one on anything but a class, and one beside `[[packed]]` are errors.
- **GCC's `packed` and `aligned` attributes** (`__attribute__((packed))`, `__attribute__((__aligned__(16)))`, a bare
  `aligned`: 16; in brackets too, `[[gnu::packed]]`, `[[using gnu: packed, aligned(16)]]`), in an imported header and
  in kpp code alike (the converter writes C's), belong where GCC and clang put them:
  - after `struct` or `union`, or after the closing brace: the class's. A packed class's data members have alignment
    1, an aligned struct or an SSE vector too, but for an alignment written on the member itself, which it keeps; the
    class's own alignment rounds its size up (`struct { char c; int i; } __attribute__((packed, aligned(2)))` is 6
    bytes). Its bases keep their alignment, and the class has it. An attribute after a class's name is an error, as in
    C and C++. In Windows' MSVC dialect the attribute packs the bases too, as `#pragma pack(1)` does, and a member it
    packs keeps its type's required alignment (an aligned struct's or union's, an SSE vector's, an array of them), as
    clang lays them out there; windows-gnu's layout is GCC's. A `[[packed]]` class's members have 1 on every target;
  - after a declarator's name or its array's bounds: that declarator's alone (`int a __attribute__((aligned(16))),
    b;` aligns a; `short data[64] __attribute__((aligned(16)));`);
  - before the keyword or the type: each declarator's of the declaration. Packed there packs a data member
    (alignment 1, the others keep theirs; in the MSVC dialect its type's required alignment), and does nothing to a
    variable, as GCC has it.

  A union is as large as its largest member and has their largest alignment, a packed member's being 1; a packed
  union keeps the alignments written on its members (in the MSVC dialect, its members' required alignments too); the
  union's own alignment (`union alignas(16) U`, an aligned attribute) is its storage's too, so an array of them has
  sizeof as its stride, as a `[[packed]]` class with an alignas has. What kpp has no layout for is an error, never
  the attribute skipped:
  - a packed or aligned enum (GCC gives a packed one its smallest integer type): an imported one is left out with its
    enumerators, so a struct holding one cannot be laid out;
  - a bit field with a packed attribute of its own on Windows' targets, which lay bit fields out in MSVC's units, and in
    a `[[packed]]` class, which has those units on every target;
  - a typedef with an alignment of its own (GCC's aligned attribute, or MSVC's `__declspec(align(N))` before its type:
    `typedef __declspec(align(16)) T Type;`) or with GCC's `mode` (another size: `typedef int register_t
    __attribute__ ((__mode__ (__word__)));` is 8 bytes on x86-64): an imported one is left out, so a use is an error;
    and a data member with `mode`. One whose aligned attribute gives its type's own alignment (`typedef int32_t cl_int
    __attribute__((aligned(4)));`) is left out too, as the parser does not know types' sizes. A mode is told apart
    where it and its type are 8 bytes on every target kpp builds for: word, unwind_word, pointer and DI on long long,
    int64_t, uint64_t, intptr_t or uintptr_t keep the typedef, as its type's. In C, a typedef with an alignment of
    its own of the struct its declaration defines (MinGW-w64's `typedef __attribute__((aligned(16))) struct
    _SETJMP_FLOAT128 { ... } SETJMP_FLOAT128;`) is a class of the typedef's name derived from the struct, with that
    alignment: the struct's members are its own, its pointer converts to the struct's, and the struct keeps its own
    alignment. C's typedef keeps its struct's size and may lower its alignment, which no class can: one whose class is
    not C's typedef (`aligned(32)` of a 24-byte struct, `aligned(4)` of an 8-aligned one) is an error where its layout
    is needed;
  - `vector_size` in kpp code (kpp's SIMD types are the compiler's own); a class aligned both before its keyword and
    after its closing brace, and a variable both by its declaration and by an attribute after its name.
- **A member below its type's alignment.** A data member that a packed layout puts below its type's alignment
  (`<{ ... }>`: a `[[packed]]` class's, one under `#pragma pack`, one GCC's packed attribute packs), any member of an
  object so placed, and an element of an array there, is read and written at the alignment its place has (`load i32,
  ptr %p, align 1`), as clang does (Emitter::underAligned). A pointer or a reference to such a member is as in C and
  C++: where it is used, its type's alignment is assumed.
- **The converter and C's attribute macros.** The converter writes a C macro of attributes that lay something out
  (GCC's packed, aligned, mode and vector_size, MSVC's align) at its uses, as it writes C's attributes. A class that
  GCC's packed attribute packs through a macro, after its keyword or its closing brace, is written `[[packed]]`, as
  `#pragma pack(1)` writes it, and the macro's use as nothing, so that the platforms' texts are one: the two lay a
  class out alike where its members are data members, none a bit field or aligned; any other keeps the attribute. A
  C macro of GCC's or MSVC's noreturn attribute (libpng's PNG_NORETURN) is written as kpp's `[[noreturn]]`, at its
  uses and before a declaration whose macro takes it among its attributes; a macro defined more than once says
  noreturn where one definition does and the others are nothing.
- **The converter and `#pragma pack`.** A class C++ defines under `#pragma pack` (`pack(N)`, `pack()`, `push` and `pop`
  with or without a label and a value, `show`), at any scope, in a function too, is written with the pack in force at
  its definition: `[[packed(N)]]`, and C's class without bit fields under pack(1) `[[packed]]`. What the conversion
  cannot carry is an error: a form it does not read, a pop of a pack another file pushed, an `#include` under a pack or
  of a header that sets one (`pshpack2.h`), and a pack still in force at the end of a file.
- **setjmp.** A call of an imported setjmp, _setjmp, __sigsetjmp, _setjmpex, _setjmp3, savectx, qsetjmp, vfork or
  getcontext returns twice, and its declaration says so to LLVM (`returns_twice`, as clang marks those names): after a
  longjmp the caller resumes at the call, so LLVM gives no stack slot of a value live across it to another value and
  makes no tail call after it. GCC's `returns_twice` attribute makes a C function one whatever its name. glibc's
  setjmp is a macro of _setjmp, which saves no signal mask; kpp's `setjmp` is glibc's function of that name, which
  saves it as sigsetjmp(env, 1) does: write `_setjmp` for C's. On Windows a setjmp takes its caller's frame, which
  longjmp unwinds to, as a hidden second argument: a call of a C function of one parameter that returns twice (MSVC's
  `int _setjmp(jmp_buf)`) passes it, x64's frame address, as clang does (EmitMSVCRTSetJmp); one of two parameters takes
  it as the program gives it (MinGW-w64's `_setjmp(jmp_buf, void *)`); any other is an error, and so is the address of
  one of one parameter, through which a call would pass no frame. The import declares MinGW-w64's setjmp, a macro of
  that call, as the function it calls, of one parameter (`int setjmp(jmp_buf) __asm__("__intrinsic_setjmpex")`),
  whose call passes the frame as the macro does; any other form of that macro leaves setjmp undeclared. A macro of
  such a function (`#define setjmp _setjmp`) is a call of the function itself, as C's preprocessor makes it, never
  one through the constant's pointer.
- **GCC's `weak` attribute** (`extern "C" i32 hook(i32 x) __attribute__((weak));`, `[[gnu::weak]]`), on a function or a
  variable of a namespace, in an imported header too. Where the link finds no definition of one that is only declared,
  its address is null, so a program asks before it uses it: `if (hook)`, `&level != nullptr`. The link decides that: no
  constant expression can ask it, as in C++, and `if (hook)` is no error of a condition that is always true. A
  definition with the attribute gives way to a C library's of that name. One declaration that says it is enough. A weak
  definition of a constant is an error, as its readers have its value. macOS's linker wants a definition of every name,
  a weak one too, as it does of clang's (`-Wl,-U,_hook` lets one be missing). The converter writes `#pragma weak hook`
  as the attribute of hook's declarations, and leaves a mark at `#pragma weak a = b`.
- **Converted code imports once per library.** An import is the whole program's wherever it is written, so the
  converter writes no import into a converted file: each library's C headers are imported once, in its
  `c-imports.kpp`, in the include order of its files, not sorted (dbghelp.h and psapi.h need windows.h before them).
  stdlib.h, string.h and stdio.h, which C++'s standard headers bring in, are imported only where a file uses a name of
  theirs without including them, the names in a comment. An #include of a macro (FreeType's `#include FT_FREETYPE_H`)
  is one of the header the macro's body names where the line stands. Hand-written files keep their own imports.
- **Flexible array members.** `T items[];` as a struct's last data member, after another data member, has C's
  meaning: `sizeof` ends where the array starts (rounded up to the alignment), offsetof gives its start, and the
  elements are past the struct, indexed through a pointer or a reference. The member before it may be a base's
  (`struct LanguagePack : LanguagePackHeader { char data[]; }`, which clang and GCC take in C++): the elements start
  after the base's whole size, as a derived class's members do. An object of such a class is held by value as another
  class's last data member, whose elements then are past that class too. It is an error before another data member,
  alone (no data before it: an empty base is none), in a base, or in an object held before other members or in an
  array, and so are `sizeof` of the member, a range-for over it and a value for it in an aggregate's braces (it has no
  length). The array has no elements of its own, so nothing of it is constructed or destroyed, of a class type too, as
  clang has it in C++: they are made by whoever puts them there; isDefaultConstructible,
  isTriviallyDefaultConstructible and isTriviallyDestructible answer as clang does. `T items[0];`, the zero-length
  array clang, g++ and MSVC take there, or `T items[N];` where N is 0 in the instance, is laid out in the same way and
  stands in the same place, but has a size: `sizeof` of it is 0, a range-for over it takes no element and `{}` may
  stand for it in the braces. In a union, an array without a length, `T data[0]` (the zero-length
  array clang, g++ and MSVC take in a union) or `T data[]`, stands beside the union's other members: it adds no size
  of its own, its alignment counts, and its elements are the union's storage from its start and what follows the
  union; sizeof of a `[0]` one is 0 and a range-for over it takes no element. Alone in a union it is an error (C++
  makes that union one of no size, where every kpp object has one), and so is a member length that is no constant.
- **offsetof of a reference.** `offsetof(T, member)` of a member that is a reference is the offset of the reference itself,
  where the object stores it, in running code as in a constant. A path that goes through a reference, a pointer's
  subscript or a class's `operator[]` (`offsetof(T, reference.x)`) leaves the object and is an error. A class's own
  `operator&` has no part in offsetof.
- **Zero-length arrays.** `T[0]` (the extension clang and g++ take) is a type of its own, neither `T[]` nor any
  `T[N]`: `isSame<T[0], T[]>` is false, a partial specialization or overload for `T[]` does not take it while one for
  `T[0]` does, and `T[N]` deduces no N from it. Its traits are clang's builtins' (which libc++'s std traits are): an
  object of no elements, of 0 bytes, constructed and destroyed as its element type is (isDefaultConstructible,
  isTriviallyDestructible, isTrivial true for `i32[0]`), and isArray false.
- **Array bounds.** The bound of an array's type is a constant and not negative wherever the type is written
  ([dcl.array] 1): a variable's, a parameter's (`i32 values[count]`), a template argument's (`Kind<i32[n]>`), an
  alias's, a cast's. Only the first bound of `new T[n][3]` may be any number. A bound in a template that none of its
  parameters decides is judged in the template, another with each instance; a function whose signature writes a negative
  bound for a call's arguments is no candidate, and a requirement that does is not met.
- **alloca.** `alloca` (imported with malloc.h) and `_alloca` allocate stack memory, aligned to 16, that lasts until
  the calling function returns, in a loop or an ended block too. A compile-time evaluation that reaches either is no
  constant.
- **MSVC's intrinsics that are instructions.** `_BitScanForward/Reverse(64)`, `__cpuid(ex)`, `_byteswap_*`, the
  rotations (`_rotl` ... `_rotr64`, `_rotl8/16`), `__popcnt(16/64)`, the 128-bit products (`_umul128`, `_mul128`,
  `__umulh`, `__mulh`), x86's segment reads (`__readgsbyte` ... `__readgsqword`, `__readfs*`: winnt.h's NtCurrentTeb),
  the interlocked operations with `_InterlockedCompareExchange128`, `__rdtsc`, `_xgetbv`, `__faststorefence` (a full
  fence) and the SSE operations are emitted as their instructions, never as CRT calls; clang's implicit ones
  (`__popcnt`, `_rotl8`, `__rdtsc`) are declared by the import of intrin.h, and so are those MinGW-w64's headers lack or
  make macros (`_InterlockedCompareExchange128`, `_xgetbv`). The SSE operations are all of clang 19's xmmintrin.h,
  emmintrin.h, pmmintrin.h, tmmintrin.h, smmintrin.h and crc32intrin.h on `__m128`, `__m128d` and `__m128i` but
  `_mm_monitor` and `_mm_mwait`, an operating system's. An operation whose instruction is in an extension beyond
  the target's baseline (x86-64's SSE2): SSSE3's `_mm_shuffle_epi8`, SSE4.1's rounding, `_mm_packus_epi32` and ptest
  (`_mm_testz_si128` and the macros clang writes with them), SSE4.2's CRC, AES-NI's, PCLMULQDQ's, SHA's, WAITPKG's
  `_tpause`, CMPXCHG16B's `_InterlockedCompareExchange128` and XSAVE's `_xgetbv`, compiles the function that uses it
  for that extension (its definition's target features), as MSVC compiles an intrinsic in any function and clang one
  under `__attribute__((target(...)))`; such a function is then not always inlined, since LLVM would inline it into a
  caller compiled for the baseline. Calling it on a processor without the extension is the program's to prevent, as in
  C++ (a cpuid test). Operations LLVM writes with the baseline's instructions (SSE3's lane moves, SSE4.1's widening,
  blends and inserts, SSSE3's abs) need none. The C++ back end writes the same features as a `target` attribute. A
  header's macro of an intrinsic (winnt.h's `#define MemoryBarrier _mm_mfence`, MSVC's of `__faststorefence`, `#define
  YieldProcessor _mm_pause`), the import's constant of it, is called as the intrinsic, its instruction, as C's
  preprocessor makes the call one of the intrinsic: no library defines a function of the intrinsic's name for the
  constant to point to.

### 6. Language changes from the proposal

The proposal's language changes, each in its section: real enums with methods, `str()` and iteration (8.4), typed
unions (8.5), tests in the compiler (8.6, 8.7), `this` as a reference (23d), required `this.` (23c) and `override`
(23b), explicit by default with the `implicit` keyword ("Explicit by default", under "More language rules"), no
implicit switch fallthrough and exhaustive enum switches ("No implicit fallthrough", there too), `?->` and `?:` (23a).
`both_const`, `class_const` and named arguments are planned, their details not decided yet ("Planned").

`[*this]`, a lambda's capture of the object by copy, is an error: a copy is `[copy = this]`, the object by reference
`[&this]` (23d).

### 7. No preprocessor; what replaces macros

The uses of macros in C++ code fall into a few cases, and each has a feature of the language instead, so kpp has no
preprocessor. A `#` or `%:` line in kpp source is an error, each one reported, and so is a name in capitals used as
C++ uses a macro where a declaration stands (`NAME;`, `NAME(...)`, `NAME` before a `}` or a call among an enum's
values): "kpp has no macros". The C and C++ that a conversion or an import reads keep theirs. The replacements:

1. **Tests and `check` in the compiler** (8.6, 8.7): `test name { ... }` declarations the compiler collects and the
   standard runner selects; `check(expr)` reports its text, its place and the operand values and records the failure
   instead of aborting.
2. **`assert` and `release_assert` are statements.** A failure prints `file:line:column: assertion failed:
   <expression text>` through `kpp_assert_failed`, which a program may define itself as `extern "C"` (a debugger
   break, a test's exception); `assert` compiles to nothing when `config::debug` is false. `assert(cond, pieces...)`
   takes Text pieces after the condition, as `check` does: the parser writes `cond ||
   std::__kppAssertMessage(pieces...)`, so that the message is made only when cond fails, and the hook gets `cond:
   message`. **The caller's place:** a parameter `CallerLocation here = caller` (stdlib/core/Location.kpp) is filled
   at the call; `caller.line()`, `caller.file_name()` ... in a default argument, a lambda's too, are the call's (the
   outermost call's through the defaults of calls in a default argument, as C++'s `__builtin_LINE()` defaults, at
   compile time too), and a consteval call in a default argument is checked where the default is used. A call in a
   lambda's body is at its own place, in a default argument too. An implicit constructor is no call of its own: a
   part's constructor gets the place that makes, copies or moves the object around it, where C++ gives the class's.
   **`conditional(config::x)`**, written where `static` would be: the function's calls compile to nothing, their
   arguments unevaluated, when the condition is false.
3. **Compile-time reflection:** `for constexpr (m : members(T))` with `m.name`, `m.type` and `object.[m]`;
   `enumerators(E)` and `count(E)`; `nameof(expr)` (8.3).
4. **`if constexpr` and `for constexpr` at every scope** (function, class, namespace), over typed `config` constants
   and type lists (`types<A, B, C>`, or `const` arrays of structs for lists with data). `--config name=value` (and
   `--release`) give the `config` namespace's constants; at namespace and class scope the parser evaluates conditions
   of config constants and literals, so that the other branch is never parsed. A file may start with `requires
   <condition>;`. What such a condition may hold, and how it is checked, is section 19's.
   - **Discarded branches.** In a function body the branch a constant condition discards is not checked, in a
     function that is no template as in a template's instance: it may name what only the other configuration
     declares (a member, a function, a type), and nothing in it (a local class, a lambda, a static_assert, a call that
     would instantiate) is checked or emitted. It must still parse. C++ checks a discarded statement outside
     templates; kpp does not, so that one source holds both configurations. A conversion's resolve of C++ walks both
     branches, as C++ does.
   - **The implicit else after a leaving branch.** When every branch of an `if constexpr` (or of an `else if
     constexpr` chain, every link constexpr) but one always leaves, the statements after it in its block, up to the
     next case label, are the continuation of the one that does not: its implicit else. "Always leaves" is judged by
     the statements alone, as a switch case's end is: `return`, `throw`, `break`, `continue`, `goto`, a block whose
     last statement leaves, an if/else whose both branches leave. So `if constexpr (!std::isStruct<T>) return {};`
     discards the rest of the function for the instances that are no struct, and `if constexpr (!cond) continue;`
     the rest of a `for constexpr` element. The parser writes the rest as that branch (BlockStmt::implicitElse, in
     kpp text only), so that the checker, codegen, the evaluator and the language server's inactive code treat it as
     any discarded branch; its objects are destroyed at the block's end. A label among those statements is an error
     (a goto from before the if could not enter them): write the else. A `fallthrough;` that ends the case stays the
     case's last statement, after the implicit else: the instances that take the open branch run on into the next
     case, and those that take the leaving branch leave. Code that compiles as C++ means the same in kpp, which only
     accepts more.
5. **Typed unions** (`union enum`, 8.5).
6. **Real enums** with `str()`, `fromStr()`, `count` and iteration (8.4).
7. **`_`** is a name that may be declared any number of times in a scope, each an unnamed local that lives to the
   end of the scope.
8. **Attributes for the compiler's real modifiers, and checks instead of warnings.**
   - `[[noinline]]` and `[[forceinline]]`; `[[vectorcall]]`, `[[optimize]]` and `[[no_sanitize]]` are taken and do
     nothing yet. GCC's `__attribute__((noinline))`, which a converted C library keeps, is `[[noinline]]`.
   - Brackets hold a list, each attribute read by its name (`[[nodiscard, noinline]]`). GCC's, `[[gnu::target("avx2"),
     gnu::noinline]]` or `[[using gnu: target("avx2"), noinline]]`, are those of `__attribute__((...))`. One that kpp
     does not know says nothing, as in C++.
   - C++'s `[[nodiscard]]` and `[[deprecated("why")]]` warn as C++ compilers do: an expression statement that
     discards a call's result where the function, or the class or enumeration it returns, is `[[nodiscard]]` (a cast
     to void says it is meant), and a call of a `[[deprecated]]` function, with its reason. They are on by default,
     since the program's author asked for them by writing the attribute. In a template instance's body a warning
     counts once codegen emits the instance, as C++ warns in the instances it makes. **Misleading indentation** is a
     warning too, on by default, as clang's -Wmisleading-indentation: a statement indented as if it were in the body
     of the if, else, for or while above it, a single statement without braces on its own line (a tab counts to the
     next multiple of 8 columns; a line mixing tabs and spaces is left alone).
   - **`[[noreturn]]`** marks a function that never returns: it throws, aborts or exits. A call of one ends a path,
     so no return is needed after it. Control reaching the end of a function that returns a value is an error, as
     C#'s and Java's is: "control can reach the end of f, which returns int32: return a value there, or end that path
     with a throw or a call of a [[noreturn]] function". A path ends at a return, a throw, a `[[noreturn]]` call, an
     endless loop no break leaves, an if whose branches both end, or a switch whose cases all end and that has a
     default or names every enumerator of its enum (every alternative of a typed union; `fallthrough;` goes on to the
     next case). A try ends when its block and its handlers all do, a `for constexpr` when one of its element bodies
     does. A `[[noreturn]]` function may neither return nor reach its end; main's end returns 0, as in C++. A template
     is judged per instance, where its `if constexpr` is decided; a body with a goto, a label or asm is not judged.
     The attribute goes on any declaration of the function (an out-of-line definition takes its class's), after a
     template's header and before a declaration's `when` too. The library's exit, _Exit and abort are `[[noreturn]]`,
     and so is a C function whose header says so: `__declspec(noreturn)`, `__attribute__((noreturn))` before the
     declaration or after its parameters, C11's `_Noreturn`; a parameter's attribute is the parameter's (a callback
     that does not return). One that ends a process only when given its own (TerminateProcess) is not.
   - **Unused names are errors:** a local nothing uses, a local only ever assigned (`x = e;`, `x += e;`, `++x;` as
     statements; a value used, `a[i++]`, reads it), a parameter nothing uses and a lambda's capture its body never
     names. `(void)x;` (a use) or `[[maybe_unused]]` keeps one, and the unnamed local `_` needs neither. A parameter is
     not judged in an empty body, a virtual function, an override (written so or found so) or main; nor a pack or an
     unnamed one. A class object whose making or ending does something (a guard, a class with a constructor or
     destructor of its own, or a member or base with one), a reference to a class (it may keep a temporary alive) and
     a lambda that copies what it captures are used by being there, as C++ compilers take them; so is a condition's
     variable. A name counts wherever it is spelled: a template's argument (`Sequence<count>`), a local class's
     member, a decltype qualifier. A template is judged once, in its own walk. `tools/unused/fix.py` writes
     `[[maybe_unused]]` where a compile's errors (`--diagnostic-columns`) point.
   - **A private data member nothing names is an error**, kept by `[[maybe_unused]]`: named is spelled in a member
     function of its class (in the class or out of it), in a class nested in it, in a lambda or a local class in such
     a member, in a constructor initializer's argument or another member's default initializer, in a type
     (`decltype(this.x)`), or by code another configuration keeps that its class's files spell (a false `when` the
     parser dropped). Its own initializers are no use (`x(v)`, `int x = 0;`), as clang's -Wunused-private-field takes
     them. Not judged: a class with a friend, a static member, a public or protected one, one whose type's making or
     ending does something, one whose type depends on a template's parameters, a `when` member, a union's, a typed
     union's and an imported C struct's. Each walk unit records the data members of its classes it names
     (Walker::recordFieldNames), and after a build's walks the fields no record names are reported
     (GlobalScope::reportUnusedFields).
   - **A local read before anything is assigned to it is an error** ("the local x is read before anything is assigned
     to it (it is still the zero kpp gives it): initialize it where it is declared"): a local of a scalar type (a
     number, an enum, a pointer) declared without an initializer, read where nothing that may assign it came first on
     any path from its declaration. What may assign it: an assignment (`+=` and `++` read it first), its address, a
     reference to it that is not const (a parameter, a local, a cast, a lambda's capture), a kpp enum's method that is
     not const called on it, a constructor given it, a call or an operator the walk left undecided, asm. A loop's pass
     after the first finds assigned what any pass may assign, a try's handler what its block may, a case what the
     case going on into it may. A read that only some paths reach unassigned is not judged: it reads the zero. Not
     judged: a class object, an array, a body with a goto or a label; sizeof's, decltype's and noexcept's operands and
     `(void)x;` are no reads, and a static member function called through the local (`x.divideUp(size, 8)`) neither
     reads nor assigns it. Each local once, at its first such read; a template once, in its own walk; a lambda's
     body as its own (Walker::checkFlow, Resolver/FlowChecks.cpp). A local read in its own initializer is an error
     too, of any type ("the local x is read in its own initializer, before it has a value"; its address and sizeof are
     no reads), and so is a member of a scalar type that a constructor's initializers read before it is initialized
     ("the member second is read before it is initialized: members are initialized in their declaration order, second
     after first"): the bases first, then the members in their declaration order, whatever the list's order.
   - **A reference or pointer to a local or a temporary returned is an error** ("this returns a reference to the local
     x, which ends when the function returns", "... to a temporary (Box)"), in a lambda and a template's instance too
     (Walker::checkDanglingReturn, Resolver/ReturnedReferences.cpp). A local is also a parameter taken by value; a
     temporary is what a call returns by value, an object made in the expression, an operator's value, a copy of a bit
     field, the copy `?->` gives and what a conversion to the type returned makes. A part of one is judged as it is (a
     member, an array's element, a typed union's alternative, a structured binding), as are one branch of a `?:`, an
     assignment's result, a reference cast, the argument std::move, std::asConst, std::min, std::max, std::clamp or
     std::addressOf gives back, and a local reference bound to one. What another function called on one returns a
     reference to (`make().first()`) is not judged. The variable a block's `extern` declaration names is the
     namespace's, no local.
   - **sizeof of a parameter declared as an array is an error** ("sizeof(values) is a pointer's size").
   - **sizeof and alignof of a function are errors** ([expr.sizeof] 1), of its type, its name or a reference to it, in a
     template's instance too: a pointer to it has a size.
   - **An integer division or remainder by a constant 0, and a constant index outside a built-in array, are errors
     where they run:** "division by zero: the divisor of this integer `/` is the constant 0", "the constant index 3 is
     outside the array's 3 elements (int32[3], 0 to 2)". A constant is what the evaluator computes from literals,
     enumerators, a namespace's variables and a class's static ones, operators, casts, sizeof a type and calls of
     constexpr functions; a local's value is not taken as one. Not judged: a branch a constant decides away (`if
     (shards != 0) h % shards`, `n > 0 ? h / n : 0`), `&a[3]` (the pointer past the end), sizeof's operand, a floating
     division (IEEE's infinity), a class's last data member (C's flexible array, `int data[1];`), what in a template
     depends on its parameters. A shift by more than the width is taken modulo it and signed overflow wraps ("Sanitizers
     and debug checks"). In a body with a goto every statement is taken as reached. An array of arrays is named as
     C++ spells it, the outer bound first (`int32[2][3]`).
   - **The likely slips are errors**, judged where they run:
     - a function's name where a truth value is taken (a condition, `!`, `&&`, `||`, `?:`), or its address: always
       true. "the function ready is always true here (a function's address is never null): call it";
     - an `else` indented as an outer `if`'s that belongs to the inner `if` it follows (C++'s dangling else);
     - `return std::move(x)` of a local of the type returned: kpp builds a returned local in place, which the move
       stops. A member's or a parameter's move is not one;
     - an assignment `=` as the condition of an if, a while, a do or a for (in its own parentheses it is meant: `if
       ((p = find()))`; a compound one, `while (bits >>= 1)`, is no mistyped `==`);
     - an `if` or `else` whose body is `;` (an empty block, `{}`, says it on purpose);
     - a switch on an enum that names neither every enumerator's value nor a default: an enumerator is covered by a
       case of its value, whatever names it, since C++ cannot name two of one value. A kpp enum's switch names every
       value by its own rule; a C or C++ text's switch, one with a case range and one with a value the walk cannot
       evaluate are not judged;
     - an integer division stored in a floating variable, assigned to one or returned as one (`double h = a / b;`),
       given to a floating parameter, to a floating member in a list (by name or in order), or to a class taking a
       floating value (`std::Optional<f64> b = 5 / 6;`): it truncates first. `double(a) / b`, or `double(a / b)` when
       the truncation is meant; constants that divide exactly (`3600 / 2`) are not one.

### 8. Compile-time iteration, reflection, enums, typed unions, tests

Items 1 and 3 to 6 of section 7. Everything here is instantiated at compile time by the machinery of templates: a
body written once is checked and generated once per element.

**8.1 Compile-time lists.** `types<A, B, C>` is a list of types. A `const` array or a brace list of constants is a
list of values. Data that belongs to a type is a static member of the type (`static const char* name =
"custom-input";` in `CustomInputID`), not a second column of the list, so an X-macro list with strings becomes
`types<...>` and `T::name`.

**8.2 `for constexpr`.** The body is instantiated once per element; the loop variable is a type or a constant:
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
The loop variable is a template parameter of the body (a type, or a constant usable as a template argument and an
array bound), and the body is typed and generated once per element, as a pack expansion is. `case` labels in the
body make one case per element (the label and the statement it labels are the body). A static_assert, a constexpr
variable or a constraint of what the body declares (`i32 size() const requires (sizeof(T) == 8)` in a class) is checked
once per element, in a function that is no template as in an instance; an `if constexpr` whose condition is no constant
is an error, never a test at run time, and says why, as a static assertion does: what the evaluation met.

As in C++26's expansion statements ([stmt.expand]): `break` in the body leaves the statement and `continue` goes on to
the next element, each destroying the element's objects; a list of constants for an `auto` variable (`for constexpr
(auto v : {1, 'c', 2.5})`) gives each element its own type, as a `template<auto V>` argument has it; a lambda in the
body may capture the variable by name (`[v]`, `[&v]`) and reads the element's constant. Directly in a switch's body,
a for constexpr whose elements are the switch's cases belongs to the switch: `break` in it leaves the switch. What
each element has its own of (a local class or enum, a static or thread_local variable) is each element's own: a copy
of the body per element, made only for a body that declares one, a local class seeing the loop variables as an
instance's classes see its arguments.

A compile-time evaluation runs a for constexpr: the body once per element, typed for that element as the code generator
types it, `break`, `continue` and `return` as at run time, over `types<...>`, a list of constants, `members(T)`,
`enumerators(E)` and `alternatives(U)`, and the cases it writes in a switch, a typed union's `u[]` included (8.5).
`template<typename T> constexpr bool firstMemberConvertsImplicitly() { for constexpr (auto m : members(T)) return
std::isConvertible<m.type, T>; return false; }` is a constant, in `if constexpr` and `static_assert`.

At namespace and class scope the body may hold function definitions and explicit specializations, which share their
spelled name and differ by the element's type (overloads); it may not declare data members or variables, as there is
no way to name them per element and no token pasting. Per-element data is an array indexed by the element, or a
typed union. Not built yet: a list named by an alias or a `const` array, bodies at namespace or class scope.

**8.3 Reflection.** Reflection reads declarations; it never creates names. Each list below is read in the same forms:
`for constexpr (auto m : members(T))`, `members(T)[i]` (a constant index; one past the last is an error naming the
count, "members(Pos)[2] is past its last member: Pos has 2") and `members(T).size`, a `u64` constant. A descriptor is
a compile-time value the loop binds, like a template argument, and in a template whose T is still open it is typed
per instance. A descriptor's name is a constant expression, the string literal it is, so `if constexpr
(std::StringView(f.name).startsWith("luaRead"))` or a constexpr function over it picks a branch, and the branches not
picked are not instantiated. The lists are read only where they are written: a program that does not use them pays
nothing.
```
template<typename T> void addValues(const T& object, Values& result)
{
  for constexpr (auto m : members(T))
    result.add(object.[m], m.name);
}
```
- **`members(T)`:** T's non-static data members, the bases' first, in declaration order. Each `m` has `m.name` (a
  string literal), `m.type` (written where a type is: `m.type copy = object.[m];`), `m.offset`, `m.initializer` and
  `m.hasInitializer`; `object.[m]` is that member of `object`, whatever its access: members(T) lists private and
  protected fields, and the descriptor is the permission, so a generic function in another class reads a class's
  private fields without a friend line per class. Types are compared with `std::isSame<m.type, bool>`; `m.type ==
  bool` is not built yet. A name inside a descriptor's type is written after it: `typename a.type::IDType` (or
  without `typename`) where a type is, `a.type::baseID` where a value is, `decltype(a.type::baseID)`.
  - `m.initializer` is the member's default value alone, a prvalue of `m.type` made in a temporary of its own,
    without the object: its default member initializer as typed for the class (a class template's instance's,
    evaluated at each use), else its default construction as the class would make it (zero, then a class's default
    constructor or a kpp enum's). `if (!(value.[m] == m.initializer))` compares a member with its default and builds
    nothing else. An initializer that names `this` (a member) is an error, as it has no object to read it in, and so
    is a reference member's, which has no value of its own; an object the initializer makes has its own `this`. It is
    not a constant expression yet.
  - `m.hasInitializer` is a `bool` constant: true when the member has a default member initializer (`= v`, `{v}`, a
    bit-field's too), false when `m.initializer` is only its default construction. An alternative's descriptor has
    none.
- **`ownMembers(T)`:** members(T) without the bases' members, the non-static data members T itself declares, with the
  same descriptors: a walk of a class's own members instantiates nothing for an inherited one.
- **`enumerators(E)`:** an enum's values in declaration order, one entry per value, its first enumerator (as `str()`
  names a value: `Last = Blue` adds none). Each `e` has `e.name`, the enumerator's name as a string literal, and
  `e.value`, its value as E, a constant (a case label, a template argument, `if constexpr`); nothing else. `switch
  (value) { for constexpr (auto e : enumerators(E)) case e.value: S }` over a kpp enum names every value, so a
  function ending in it, where each S returns, ends there. A `static constexpr` in the body is the element's own
  (8.2), so `case e.value: { static constexpr auto text = make(e.name); return text.chars; }` keeps one constant per
  enumerator. Any enum declared in kpp or imported, not an enumeration of a class template's instance; of a type that
  is no enum it is an error. docs/stdlib/enumnames.md's std::snakeName and std::kebabName are built on it.
- **`methods(T)`:** the member functions declared in T itself that have an address, in declaration order: not
  static, not a constructor or destructor, not an operator or a conversion function, not a template, not `= default`
  or `= delete`, nothing implicitly declared, not those of T's bases (`methods(Base)` lists those), and only public
  ones, so that a generic loop over a class never names a private helper's pointer. Each overload is an entry of its
  own; a member under a false `when` is not declared, so not there. Each `f` has `f.name`; `f.pointer`, the pointer to
  the member function as a constant, typed `R (T::*)(Args...)`, const and noexcept as the function is, usable as a
  template argument (`registerRead<f.pointer>`), in constant expressions and as a value; `f.isNoDiscard`, true for a
  function declared `[[nodiscard]]`; `f.parameterNames`, a `const char* const*` constant: the parameter names as
  declared in the class, each a string literal ("" for an unnamed one), then a null pointer, read at run time. Nothing
  else: no default arguments, no attributes beyond nodiscard. `for constexpr (auto f : methods(T))
  LuaBinder<T>::registerByName<f.pointer>(f.name, f.isNoDiscard);` registers a class's accessors.
- **`alternatives(U)`:** a typed union's alternatives (8.5).
- **`nameof(x)`** is the last name of x as a string literal (`nameof(this.sprite)` is `"sprite"`, `nameof(Direction)`
  is `"Direction"`, `"T"` in a template, `nameof(object.[m])` the name of the member that m is), an array of characters
  as one is, in constants too. An expression that has no name (`cells[1]`, `f(x)`, `-x`, `5`) is an error.
- **`qualifiednameof(T)`** is T as kpp source names it from anywhere, to paste
  back into code: its namespaces and enclosing classes (`RidingState::Direction`), kpp's names of the built-in types
  (`i32`, `u8`, `f32`, `f64`, `bool`, `char`), a template's arguments (`std::Vector<ActionData::Kind>`, `Box<i64,
  3>`), `const` and `*` as written. Its operand is read as typeid's: a type or an expression, not evaluated, whose
  type without its reference and top-level const it names. A type with no such name is an error: one local to a
  function, a lambda's closure, an anonymous struct alternative, one declared in a class template, a function type.
  `requires { qualifiednameof(T); }` is false for such a type, so `if constexpr (requires { qualifiednameof(T); })`
  guards a generic writer. `typeid(T).name()` stays the short name.
- **An instance an alias names is written by the alias** in qualifiednameof (`using EntityID =
  ID<EntityPrototype>;` gives `EntityID`), inside other types too (`std::Vector<EntityID>`), with the alias's
  namespaces and classes. Of several aliases the one closest to the global scope is the name: a top-level alias before
  one in a namespace or a class, one level deep before two; two names at that closest depth decide nothing, and the
  template and its arguments stay. An alias counts when it is a `using X = ...;` at namespace or class scope that code
  outside may name: not an alias template, not one in a function or a class template, not private or protected, not
  private to its file. An alias of a type that is no template's instance changes nothing (`using Number = i32;` leaves
  `i32`). The table (GlobalScope::aliasNameOf) is made at the first qualifiednameof codegen writes, and made again when an
  edit can change it: declarations added or taken out, an alias's type forgotten (a compile server's edit of a constant
  that its arguments read makes it name another instance). **Error messages
  name instances the same way:** the build's errors and warnings have each aliased instance's printed name replaced by
  its alias, but where another class's instance prints alike or the name is part of a longer one
  (GlobalScope::withAliasNames).

**8.4 Real enums.** The values go in a brace block of their own, the enum's members after it:
```
enum class Direction : u8
{
  { North, East, South, West, None }

  bool isVertical() const { return this == North || this == South; }
};
Direction::count                          // 5
for (Direction d : Direction::values)     // iteration, in declaration order
d.str()                                   // "North"; a hand-written str() replaces the generated one
Direction::fromStr("North")               // Optional<Direction>
Direction::UnderlyingType(d)              // its number, as u8: the underlying type, written or i32
switch (d) { case Direction::North: ... } // exhaustive, no default; a value outside the enumerators aborts
```
An `enum class` written as C++ writes it, without the values' own block (`enum class BuildMode : u8 { Normal = 0,
Forced = 1 };`), is the same kpp enum, with all of the above. An unscoped `enum`, C's, an imported header's or one
whose enumerators a macro writes is not. Comparison, copying and `switch` work on the value; a switch on an object that
converts to an enum, or on a variable declared in its parentheses (`switch (Gear held = gear)`), follows that enum's
rules: its labels are of that enum, and a kpp enum's are all there. `fromStr(const char*
text)` is the library's `enumFromStr<E>(text)` (stdlib/core/Optional.kpp), which walks `E::values` comparing `str()`;
a `String` passes its `c_str()`, and a hand-written `fromStr` replaces it.

Inside the enum's methods `this` is the value and the enumerators are in scope unqualified. A method that is not
const changes the value it is called on, as a class's method changes its object (`void turn() { this =
Direction(...); }`, then `d.turn()` changes d); a const method's `this` is const, and a method that is not const is
not called on a const value. In a member function template too, `this` is the value. A static data member or a
method declared in the enum and defined after it (`const std::Array<Dir, 2> Dir::vertical = {...};`, `i32
Dir::code(i32 k) const {...}`) is that member, as a class's is, and a definition that matches no declaration in the
enum is an error; such a method's body does not name `this` yet (an error).

In the enumeration's own values an enumerator is a number, as in C++ ([dcl.enum] 5): of the fixed underlying type (i32
for an enum class without one), else of the type its value has, and of another enumeration's enumerator of that one's
underlying type. So `Both = First | 2` calls no `operator|` that the program declares for the enumeration. A bare name
there is an enumerator before it or what is around the enumeration (`A = count` beside a `constexpr i32 count`), never
one of the members that every enum has: that is `Color::count`. An enumeration without a type written has the size that
its values need, so none of them can ask for it: `enum Kind { Bytes = i32(sizeof(Kind)) };` is an error, as in C++
([dcl.enum] 6), and so is a value that measures a class with a `Kind` in it or names a specialization that the size
alone decides. An `enum class` and an enumeration with a type written (`enum Kind : i32`) have their size there.

An enum may declare constructors, as a class does (`Direction() { this = None; }`). Its default constructor makes
every value of it that has no initializer, wherever kpp would make it zero: a local, a global, a static, a member, an
array's elements, `E()`, `E{}`, `return {};`, new and new[], a container's new elements, the members of an aggregate
its braces leave out. One with parameters makes `E(args)`, `E x(args);`, `E x{args}` and a member initializer's
`m(args)`. `this` is the value made, and it starts as the zero, so a constructor that assigns it on some paths only
makes the zero on the others. `E(x)` of one number or enumeration value stays the conversion, so a constructor taking
one is an error at its declaration, as is a member initializer (an enum has no members). An enum that declares
constructors and no default one keeps its implicit default constructor, which makes the zero value (29); `E() =
default;` writes it out; a value made without an initializer of an enum whose default constructor is deleted is an
error. A conversion operator converts the value as a class's converts its object (`operator bool() const`, explicit
unless marked implicit). What the language reads of the value itself is its number, whatever the enum's conversion
operators give: a `switch`, an array's index, a bit field, `==`, `<` and `<=>` with a value of its own type and, of an
enum without `class`, every built-in operator's operand and an argument for `...`. Such an enum also keeps C++'s
conversion to a number where no conversion operator marked implicit gives that type (`i32 n = value;` is the number
beside an unmarked `operator i32()`, `i32(value)` and `i32 n{value}` are what the operator gives). An enum's member
operators are its operators, as a class's are: binary, compound (`a += b` changes a) and unary, ranked with the free
ones as a class's are. The constant evaluation runs an enum's constructors, methods, conversion operators and
operators as a class's, `this` the value: `E()`, `E(args)`, `{}` and a member without an initializer are constants,
and a constant global holding one is constant data.

Every kpp enum has these generated, each replaced by a hand-written one of its name:
- `const char* enumeratorName() const`: the enumerator's name, or null for a value that is none (`str()` gives "?").
- `bool isValid() const`: true when one of the enumerators has the value (gaps and enumerators of one value too; a
  value of an enum with no enumerators never). `E(x)` stays the plain conversion that checks nothing, as code makes
  values outside the enumerators on purpose (sentinels such as `LuaEventType(-1)`, enums used as typed numbers).
  `[[c]]` and imported C enums have none: under C's rules every number of the type is a value.
- `template<class X> E checkValid() const`: the value when it is one of the enumerators, else a throw of
  `X("Invalid <qualifiednameof(E)> value: <its number>.")`, so a loader writes `Distraction mode =
  Distraction(value).checkValid<RuntimeError>();`.

A typed union's Tag has isValid() and checkValid() too.

An enumerator of a scoped enum is named through its enum outside the enum, in a case label too: `case
Direction::North:`, no bare label on a switch over the enum and no `.North` shorthand. Inside the enum's own methods
`North`, `Direction::North` and `This::North` (23c) all name it. A bare one outside is the error "'North' is not
declared (...): write `Direction::North`, not `North`".

**Every enum is scoped** (not built yet): kpp code has no plain enums. First every enum written in kpp becomes an
`enum class`; then whether the keyword `class` goes, `enum` and `union enum` alone keeping today's class rules. Either
way an enumerator is `E::X` (in a case label too), a typed union's alternatives `U::Tag::X` outside its subscript,
with no implicit conversion to an integer, no arithmetic and no comparison with one; a bitmask enum becomes `flags`
(27); a class holding only an enum (`class X { enum Enum {...}; }`) becomes the enum; underlying types stay as they
are, since enums are saved. Imported C headers keep C's enums. `--plain-enum-warnings` lists each plain enum in kpp
code and each use of its enumerators by kind ("Solid of Flags used in a bit operation (the enum at PATH:LINE)"),
skipping `[[c]]` enums and a typed union's `u[Name]` and `u == U::Name`.

*`[[c]]`*: `[[c]] enum Mode {...}` or `enum [[c]] Mode {...}` written in kpp keeps C's rules, as an imported C header's
enum does: its enumerators in the scope around, converting to integers. On an `enum class` it is an error ("[[c]]
gives an enum C's rules, which an enum class does not have").

*An enum indexes an array*: a value of a scoped enum indexes a built-in array (`int counts[Color::count];
counts[Color::Green]`), read and written, in a constant too, as its number does; a debug build checks it against the
array's bound ("the enum index is outside the array"). std::Array and std::Vector take one by their `operator[](E)`,
with their own assert; a C enum converts to the index. A pointer is not indexed by one, nor is any other container:
a cast says what the number means there.

An enumeration of a class template belongs to its instance: the type carries the instance's arguments, so `enum :
T`, `sizeof`, promotion, overload ranking, a bit field, `count`, `values`, the enumerator names and `UnderlyingType`
read the argument's type and the instance's enumerators. One in a function's body is a copy of that instance's. Off
Windows one without a fixed type is as wide as that instance's enumerators; on Windows it stays int, as MSVC's is.
Its methods, `str()` and `fromStr()` are the instance's, typed and emitted per instance.

An enumeration may be a template (`template<class Tag> enum class NamedBool : u8`, in place of a class wrapping an
enum), which C++ has not. Each instance is a type of its own, as an enumeration of a class template's instance is, so
`NamedBool<A>` and `NamedBool<B>` overload, neither converts to the other without a cast (`DragBuild d =
PlaySound::True;` is an error), a static method called through an instance or its alias (`DragBuild::fromBool(b)`)
is that instance's and returns it, and a function template deduces Tag from `const NamedBool<Tag>&`. Inside its body
the name alone is the instance it is in. Named without arguments outside it, or with the wrong number, it is no type.

An instance's enumeration, a class template's or an enumeration template's, is checked as an instance of a class
template is, once something looks into it ("A class's instance where something looks into it"): an enumerator of it, its
underlying type, a member. What is checked are its static_asserts and the declarations of its members: the names in
them, the access to those and the arguments that they give templates (section 3). One that is only named (`Slot<T>*
slot;`) is not checked, nor where `--debug-info` describes it.

**8.5 Typed unions**, `union enum`: an enum whose every value carries a typed payload, stored as the tag plus storage
for the largest alternative.
```
union enum Property : u8
{
  { {Integer, int}, {Double, double}, {Text, std::String}, {Comment, std::String} }

  std::String describe() const;
};
Property p;
p[Integer] = 5;                                  // sets the tag and the value
if (p == Property::Integer) use(p[Integer]);     // p[Integer] on another tag: release_assert
switch (p) { case Integer: return std::toString(p[Integer]); case Text: return p[Text]; ... }
```
An alternative is written `{Name, type}`, the tag first as an enum's enumerator is; `{type, Name}` is an error
("expected the name of the alternative: an alternative is written {Name, type}"). It is of any type but a reference,
which no union holds (an error, [class.union.general] 2: write a pointer). It may have the name of its type,
`{Circle, Circle}`: in the alternatives' types a name that is a tag's and a type's around the union is the type's. A
union may have methods. `switch (p)` is exhaustive, as for a kpp enum; copying, assignment and destruction follow the
tag. A default-constructed union holds its first alternative, default-constructed. The tag's type is the nested kpp
enum `Property::Tag` (so `tag.str()` and `Property::Tag::count` exist), and in a `union enum` the alternatives' names
are in the union's scope, as unscoped enumerators. `u.tag()` is the `U::Tag` value held; the tag data member itself is
internal. Not built yet: a generated `str()` of the union.

*`union enum class U`*: the alternatives' names are in `U::Tag` alone, as an enum class's enumerators, so U's own
members may take them. `U::Tag::Count` is the tag (`u[U::Tag::Count]`, `u == U::Tag::Count`, `case U::Tag::Count:`,
`U(U::Tag::Count, 3)`), and an alias (`using InputActionType = InputAction::Tag;`) may name it.

*The subscript names its alternatives first*: in `u[Name]` a lone name that is one of u's alternatives names that
alternative before any other lookup, in a `union enum` and a `union enum class` alike, as a case label of a switched
plain enum names its enumerator. A class, function or another enum's enumerator of that name in scope does not take
it; a variable or parameter of that name is an error ("'Hub' in the subscript of the typed union Pin names its
alternative Hub and also a variable in scope: write `Pin::Tag::Hub` ..."). The subscript takes a tag of the union's
own (`U::Tag::Name`, the name alone, `a` of `alternatives(U)`, a constant of type U::Tag), and anything else is an
error ("the typed union Pin is indexed with a value of type int32 ..."); a tag known only at run time (`this[type] =
void()`) is an error naming the switch to write. Case labels and `U(Tag, ...)` keep the scoped rule: a union enum
class's tag is written `U::Tag::Name` there, as an enum class's enumerator is.

*From a value.* `U u = x;`, `u = x;`, `return x;` in a function returning U, and x passed for a `U` (or `const U&`)
parameter set the alternative whose type is x's type without references and `const`, when exactly one alternative
has that type: `AIState next() { return Patrolling(...); }`. No other conversion takes part (an `int` does not set a
`double` alternative), and a type two alternatives share is an error naming both ("a String is ambiguous for the
typed union D: its alternatives Text and Comment both have that type"; write `u[Text] = x`), as is a type no
alternative has ("the typed union D has no alternative of type int32"). A function's value is its pointer, as `auto`
takes it: `Callback c = isEven;` sets the alternative of type `bool(*)(i32)`. Overload resolution ranks the
conversion from a value like a converting constructor's. When no alternative has its type, a value of another type
converts to the union by the union's own converting constructors or the value's conversion operators (`implicit
operator InputAction()`).

*From a tag and a value*: several tags may carry the same type, told apart by the tag. `U(U::Text, x)`, `U
u(U::Int2, 7);` and `return U(U::Comment, s);` construct that alternative directly, with no default construction of
the first alternative first, so they work for a union whose first alternative is not default-constructible.
Constructor arguments are taken in place: `U(U::Pos, 1, 2)` constructs the alternative from them, and a pack of one
element (`U(U::Tag::X, forward<A>(a)...)`) builds it from that element. The tag is a constant (a tag read at run time
is an error), unless a constructor of the union's own takes it.

*`alternatives(U)`*, as `members(T)` (8.3): U's alternatives in declaration order, for `for constexpr`. An
alternative `a` has `a.name` (a string literal), `a.type` (usable where a type is written: `a.type value;`,
`a.type()`, `Vector<a.type>`), `a.tag` (its `U::Tag` value; `int(a.tag)` is its index) and `a.boxed` (inline(N)
below); `u[a]` and `u == a.tag` are `u[Name]` and `u == Name` for it. Setting an alternative by its index needs
nothing more: `for constexpr (auto a : alternatives(U)) if (index == int(a.tag)) { a.type value; load(value); u[a] =
move(value); }`. `VariantAlternative<I, U>` is the type of the I-th alternative (a built-in, as
std::variant_alternative_t).

*A switch over the alternatives*: `a.tag` is a constant expression, so it labels a case of a `for constexpr` in a
switch's body (8.2), decides an `if constexpr` and initialises a constexpr variable or a template argument:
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

*Every alternative: `u[]`*. `u[]` repeats the statement it is in once per alternative of the typed union u, in a
switch on u's tag, `u[]` being that alternative's value (`u[a]`):
```
void save(Serialiser& output) const { output << this.tag(); this[].save(output); }
const PrototypeBase* getPrototype() const { return this[].getPrototype(); } // each alternative's pointer converted
std::String describe() const { return ::describe(this[]); }                // the overload of each alternative
```
- *Where:* an expression statement and a return are each case's statement. The initializer of one variable of a
  written type (`i64 w = u[].weight();`) and an if's or while's condition are a lambda's switch called in their place,
  the variable's type (or bool) its return type, so each alternative's value converts to it. An `auto` variable is an
  error ("write the variable's type"). Anywhere else (a for's header, a switch's condition, a default argument, a
  member's initializer) is an error. One statement is for one union: `u[].a + w[].a` is an error, `u[].a + u[].b`
  reads one alternative twice.
- u is evaluated once, before the switch (`get()[].bump()` calls get once), bound as `auto&&`; const follows it, so a
  const u's alternatives are const and overloads are chosen per alternative and constness.
- A void alternative is the void value (`out << u[]` takes an `operator<<(Out&, void)`); a member of it is an error.
- *Ends a path* (section 7, item 8: control reaching the end) where its statement does in every alternative:
  `return u[].f();` and a throw end it, `u[].f();` does not, so `int value() const { this[].get(); }` is "control can
  reach the end of value". A call that is `[[noreturn]]` per alternative is not judged.
- *One error* when the statement is not valid for some alternatives, never the switch's: "not all of UpgradeID's
  alternatives have the member save: Fluid (FluidID) and Nothing (void) have none; Entity (EntityID) and Item (ItemID)
  have it" when a member is missing, otherwise "u[] is not valid for every alternative of U: Second (B): <its error>
  (valid for First (A))", ten alternatives named at most. `x[]` of a value that is no typed union is an error.
- The parser writes the statement as `{ auto&& __kpp_unionN = u; switch (__kpp_unionN.tag()) { for constexpr (auto
  __kpp_alternativeN : alternatives(__kpp_unionN)) case __kpp_alternativeN.tag: S } }`, S the statement with each u[]
  `__kpp_unionN[__kpp_alternativeN]`, and reads it again; the checker gathers each alternative's errors of that loop
  into the one error. Its code is the hand-written switch's. Format mode keeps `u[]` as written. Not built yet: `u[A,
  B]`, some alternatives alone.

*An alternative of type void*: `{Stop, void}` carries no value. It is built from its tag alone
(`Action(Action::Tag::Stop)`, a tag read at run time too) or as the first alternative's default, and is held,
switched on, copied, moved, assigned and compared like any other (two unions holding the same void alternative are
equal). `u[Stop] = void()` sets it, the alternative held destroyed and the union's own members kept, as `u[Move] =
value` keeps them (`this[a] = void()` in generic code). Its descriptor's `a.type` and `VariantAlternative<I, U>` are
void. `u[Stop]` read is the void value, so `out << u[a]` over every alternative takes an `Out& operator<<(Out&,
void)` and generic code needs no `if constexpr`; `std::isSame<a.type, void>` still tells it. A value assigned to it,
and `void()` assigned to an alternative that has one, are errors. It is stored as an empty class of the union's own
(one byte in the storage the other alternatives share).

*void as a value* (docs/differences-from-cpp.md). `void()` is the one void value. A function may take a parameter
of type void beside others (`int count(int a, void, int b)`, `Out& operator<<(Out&, void)`), and an argument of type
void (`void()`, a call of a void function, a void alternative) is passed to it, evaluated first; a lone `(void)`
still means no parameters, as in C. Codegen passes LLVM's empty struct; lambdas and function pointers take one as
functions do. No reference to void exists: a void argument fails the deduction of a `const T&` or `T&&` parameter, so
a `template<class T> operator<<(const T&)` beside an `operator<<(Serialiser&, void)` leaves the void to the latter.

*Comparisons* are std::variant's. `a == b` holds when both hold the same alternative and its values are equal (`!=` is
its negation); `a < b`, `>`, `<=`, `>=` and `<=>` order by the alternative held, in declaration order, then by the
values of it (their `<=>`, or their `==` and `<`, each of which the union may call: one private to an alternative's
class is an error at the comparison). A union's own operator takes precedence; a class whose defaulted `==` or `<=>`
has a typed union member compares it so. A union whose alternatives are each void or one integer compared by value (an
integer, an enumeration over one with no operators of its own, a class with no base whose one data member is such and
fills it, compared by a defaulted `==` and, for an order, a defaulted `<=>` and unsigned), none kept on the heap,
compares as one integer, `((tag + 1) << W) | value` with W the widest alternative's bits, a narrower one's value its
own low bits of the storage, a void alternative's value 0 and a valueless union's key 0: the same answers, with no
branch, so a hand-packed integer of a type and an index can be a union enum without a slower `<=>`.

*Assignment.* `u[Name] = x` and `u = x` are std::variant's assignment ([variant.assign]):
- x is evaluated first, a temporary `T(...)` included: it may read what the union holds, directly or through a
  reference, and if that throws the union keeps its alternative.
- The alternative held takes x by its operator= (for x of another type the one the checker chose for it, as `get<T>(v)
  = x`), a class that only moves by its move assignment. An alternative that is const, or whose class has no operator=
  for x (a const member, a deleted operator=, one that takes no const object where x is one), is destroyed and built
  anew of x, so the union stays copy and move assignable (the traits say so).
- Another alternative goes, and the new one is built in its place from x. Where building it from x can throw and the
  class's move cannot, a temporary of the class is built before anything goes, and moved: such a throw leaves the
  union as it was.
- x is taken as it is given: an object of the class, of one derived from it, or what the conversion function of
  another object refers to, by the operator= or the constructor that takes a const object, one that is not, one that
  ends. x of another type makes the alternative as `Item item = x;` does, by a constructor marked `implicit` alone
  (std::variant builds another alternative by an explicit one too), and as `Item(x)` where an operator= of the class's
  own takes x.
- An alternative that is a typed union itself takes x of the type of one of its own alternatives as `inner = x` does,
  and keeps its data members.
- An alternative that is an array has no operator= that takes x: x makes a temporary array, whose elements move to
  the place. `a = b` assigns, copies or moves its elements one by one.

A constant runs the same, in the same order. The traits, `noexcept` and a requirement (`requires { u[Name] = x; }`)
ask for all that the assignment may run: the constructor that builds another alternative and the destructor of the one
that goes, beside the operator= of the one held.

As for std::variant, an x that refers into the alternative held is gone when x goes to the place itself: `u[Name] =
move(u[Other].member)`, a copy that cannot throw, a class whose move can. A class with no copy or move constructor
cannot be assigned a value of its own class (an error; std::variant refuses it too). `a = b` of two unions is
std::variant's too: the same alternative by its operator=, another by the rule above, for b's alternative as a value
to copy or move. `u = u` keeps u.

*Built in place.* No assignment builds an alternative where it stays, as the value comes first. A class that must
not move (one registered by its address while it loads) is built by the union's destructor and placement new from a
tag, which is std::variant's emplace: `u.~U(); new (&u) U(U::Name, T(input));` or `new (&u) U(U::Name, a, b);`, with
no move, whichever alternative was held, which goes first (the arguments must not refer to it).

*Valueless.* A union whose new alternative's construction throws once the held one has gone (`u[C] = x` or `a = b` by
the rules above) holds none, as std::variant's valueless_by_exception: its tag is `Tag::count` until an alternative
is built, it is destroyed as holding nothing, a copy of it is valueless too, it equals only a valueless union and
orders before every other, and `switch` on it aborts as on any invalid enum value.

*Data members of its own*: data members declared in the union enum's body are built by their default member
initializers before the alternative, copied, moved and assigned before it, and destroyed after it, as any class's
members; traits (trivially copyable, default constructible, nothrow) count them. `u[Name] = x` and `u = x` of an
alternative's value keep them. One that is const or a reference leaves the union no assignment, as it does any class:
`a = b` is an error that names it, `u[Name] = x` still sets the alternative. They are laid out first, then the
tag, then the alternatives' storage, so members and tag share one head as a hand-written tagged union has them:
`union enum InputAction : u16 { {...} u64 updateTick; u16 playerIndex; }` with 112 bytes of alternatives is 128
bytes. The debugger shows them before `[tag]`. A constructor of the union's own (not a copy or move constructor)
builds the members by its initializers, then the first alternative, default-constructed, before its body, which may
set another (`this[Text] = ...`); a delegating one builds the whole union by the one it names (`: Action(Action::Count,
n)`); from the body on, an exception destroys the alternative held then and the members. A constructor of its own
taking the value comes before the alternative of the value's type, and one taking a tag read at run time is called as
any constructor. What is not decided yet is an error:
- A copy or move constructor, destructor or assignment operator declared in a union enum ("the typed union X
  declares a destructor: ..."): the union's own copies, destruction and assignment are the compiler's, which would
  never call them.
- The built-in `==` and `<=>` of a union with members of its own ("... which the built-in == would leave out:
  declare its operator=="), as std::variant's compare the alternative alone.

*Creators*: a `union enum class U` makes a static creator per alternative, `U::Name(args...)`, which builds that
alternative from the arguments as `U(U::Tag::Name, args...)` does (a value of its type, by copy or move, or its
constructor's arguments, in place), and `U::Name()` for a void alternative. A plain `union enum` makes none: its
alternatives' names are its own. A member the union declares with a creator's signature takes its place, as a class's
own default constructor or operator= takes the compiler's: `Name()` for a void alternative, a function of one
parameter pack for one with a value. Any other function of that name is an overload beside the creator; a data member
or alias of that name leaves no room for one. A creator with a value is constrained on its alternative being
constructible from the arguments (`requires (std::isConstructible<VariantAlternative<U::Tag::Name, U>, Args&&...>)`),
so a wrong argument is an error at the call naming the alternative ("no ResourcePatch takes (MapPosition, EntityID):
the creator builds the alternative ResourcePatch of type ResourcePatchData, and no constructor of it takes them").
isConstructible of a typed union takes its own constructors, a value of exactly one alternative's type (or converting
to it by an operator) and a tag with an alternative's arguments, never a tag alone.

*An anonymous struct alternative*: an alternative's type may be a struct written in place, `{Close, struct { Browsing
browsing; Sound sound = Sound::Off; }}`.
- *No name to write*: code reads it as `const auto& data = u[U::Tag::Close]`, `VariantAlternative<U::Tag::Close, U>`
  or `a.type`. Every printed name (messages, the IR, debug info, the language server's hover and outline) shows it as
  the alternative's: `U::Close`. Completion leaves it out. Two alternatives' anonymous structs are two types, even
  when written alike.
- *Data members alone, one per declaration*: a function, constructor, static member, nested type, alias, friend or
  bit-field in it is an error ("the anonymous struct of the alternative Sized holds data members alone: a function is
  not one (name the struct to give it one)"), as are `int x, y;` and a member its creator could not take as written
  (an array: std::Array). A payload that needs more stays a named struct. It is a struct, so `std::isStruct` holds
  and `members(T)` reads every member.
- *Its creator takes the members as parameters*: in a `union enum class`, `U::Close` is a function whose parameters
  are the members as written, in order, those whose initializers end the list with them as default arguments (`= x`
  as written, `{x}` as `= T{x}`): `U::Close(Browsing::Yes)`. With no arguments, where some member has no default, it
  builds the struct default-constructed, as a named struct's forwarding creator does. The struct itself keeps
  member-wise construction's rule, a value for every member (30), so `U(U::Tag::Close, a, b)` and `isConstructible`
  never build it from fewer.
- *Format*: on the alternative's line with a one-line body's spaces; a body written over lines is kept as written.

*inline(N)*: `union enum InputAction : u16 inline(112)` keeps an alternative of at most N bytes in the union and one
larger on the heap, its storage holding the address; N is a constant expression (a class template's may use its
parameters). Which alternatives are boxed is decided at layout, by sizeof; the union is as large as its members, tag
and largest inline alternative (at least a pointer). The program never names the box: `u[Big]` is the value (a
`T&`), `a.type` is the value's type and `a.boxed` tells whether it is on the heap. Building it allocates (malloc,
freed if its construction throws, the union holding none meanwhile); a copy allocates a copy of the value; a move
takes the allocation (the value's address stays, nothing is allocated) and leaves the source holding none, so that
reading the source's alternative stops on the alternative check ("the typed union's alternative was moved from"),
never at null; assignment of the same alternative assigns the value (a source moved from replaces it), `u[Big] = x`
assigns the value held or allocates a new one; destruction destroys the value and frees it; comparison compares
values. A union with a boxed alternative is neither trivially copyable nor trivially destructible (a Vector copies it
element by element), its copy may throw and its move of that alternative does not, whatever the alternative's class
does, and it is no constant (it is made at run time). Not built yet: a boxed alternative aligned to more
than 16 bytes (an error), and the debugger shows a boxed alternative as its address.

The converter's union for a std::variant has std::variant's API for the code it does not rewrite: `get<T>()`,
`holds<T>()`, `getIf<T>()`, `emplace<T>(args...)`, `index()`, `size` (its number of alternatives) and `get<I>()`
(`&`, `const&` and `&&`), what the stdlib's visit, variantSize and get<I> read, so a std::visit whose variant the
converter cannot tell (it writes the others as a switch over the alternatives) visits the union as std::visit does. A
union written in kpp has none of them, and visit or get of it is an error. A std::variant that no union can be declared
for, a template's of its own types or of a pack, is the library's `std::Variant<Ts...>` (docs/stdlib/variant.md), a class
with the same API, and so is one whose alternatives are an instance of such a template's.

**8.6 Tests in the compiler.**
```
test directionIsVertical
{
  check(Direction::North.isVertical());
  check(Direction::East.str() == "East");
}
```
A `test name { ... }` declaration may appear at namespace scope, in a suite (8.7) or inside a class, where it sees
private members. `check(expr)` records a failure with the expression text, the location and the operand values and
continues; `require(expr)` ends the test. `check` and `require` are statements inside test code only (elsewhere
`check` is an ordinary name); a comparison's operand values are printed when they can be (8.7). A failing `require`,
or an `assert` inside a test, ends the test by throwing, so destructors run.

Tests are compiled only into a test build, so a build without them costs nothing: `kpp --test FILES [-- runner
arguments]` builds and runs them, `--tests` builds them (with `--exe`); a project's tests are its build.kpp's (the
runner's details: "Running and testing kpp code", the user's guide [testing.md](testing.md)). The runner selects with
`--filter TEXT` (repeatable, `*` matches anything), lists with `--list` and writes `--report FILE`. A test build has
the constant `config::tests`, and the program's own `main` is renamed `__kpp_program_main`. `--test` and `--run` run
nothing when the build printed an error, whatever its exit code, as a test the parser could not read would otherwise
silently not run.

**8.7 Suites, fixtures, dependencies and the rest of the checks.** Suites, fixtures, dependencies, generated tests
and the checks of a UnitTest++, Catch2 or GoogleTest test suite are kpp's own, so such tests convert to native tests
instead of their expanded macros. The parser writes each test, fixture class and suite registration as tokens it then reads;
the runner (compiler/src/tests.cpp) orders the suites when it starts.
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
- **Names.** A suite's and a test's name is an identifier, case-sensitive as every kpp name; there is no quoted form.
  Suite names are a name context of their own: they are found only after `suite` and `depends` (and by the runner),
  never by ordinary lookup, so `suite Beacon` beside `class Beacon` hides nothing. A test's name is scoped to its
  suite: two suites may each have a test `Empty`. A test's full name is `Suite.Test`; a test outside a suite keeps
  `file > test`. Compile errors: two suites of one name (a suite is one block in one file), two tests of one name in
  one suite, a `depends` naming no suite, a dependency cycle (the error lists it).
- **Suites.** `suite Name [depends A, B] [tags t1, t2] { ... }` at namespace scope. Its other declarations (helper
  functions and classes) are in a scope of the suite's own, seen by its tests only: one named outside the suite, bare
  or through the suite's name, is "runGrid is a helper of suite TransportBelt, seen only by its tests: write the test
  inside the suite". Only a friend declaration names one, through the suite's name with `Suite` before it: `friend class
  SuitePump::PumpAccessor;` in the class that suite Pump's PumpAccessor looks into. Dependencies are between suites only.
  Without `--tag`, the runner runs the untagged suites; `--tag t` runs those tagged t.
- **Order.** Suites run in dependency order (Kahn's algorithm; of the suites that are ready, the first by name); the
  **tests of a suite run in the order they are declared in it**, then the tests outside suites. The runner computes
  the order when it starts, the same every run, and `--list` shows it. `--shuffle [SEED]` alone changes it: it
  shuffles within the dependency order and prints the seed.
- **Fixtures.** `test Name : Fixture` or `test Name : Fixture(arguments)`: the body is a member function of a class
  derived from `Fixture`, so it names the fixture's members unqualified. The fixture is constructed before the body
  and destroyed after it, also when the body fails; a failure or exception while constructing it fails the test with
  `test failed: creating fixture Fixture: <what>` (the body does not run), one while destroying it with `tearing down
  fixture`.
- **Generated tests.** `generate Name { ... }` in a suite runs when the runner starts and adds tests with
  `addTest(name, function)` (a `String` and a `Function<void()>`): one test per save file, per entity pair. They take
  the generator's place in the suite's order, in the order added; their full name is `Suite.Generator.name`.
- **Checks.** `check(expr)` continues after a failure and `require(expr)` ends the test. `check(expr, arguments...)`
  and `require(expr, arguments...)` print the arguments after the failure as `println` prints them, C text and a
  `str()` method too, and `?` for a value with no text; `fail(arguments...)` fails and ends the test;
  `requireThrows<T>(expr)` evaluates `expr` inside a try, fails and ends the test unless a `T` (or a class derived
  from it) is thrown, and is the caught exception; `checkThrows<T>(expr)` is an `Optional<T>` and continues. These
  are statements of the language, as `check` is: kpp has no lazily evaluated arguments.
- **Values in a failure.** Besides a top-level comparison's two operands, a top-level call shows its arguments'
  values, `!call` too, each after its text unless it is a literal (a number, a string or character literal, true,
  false, nullptr): `check failed: isClose(x, 1.5, 0.01) (x = 1.52, 1.5, 0.01)`, so checks such as closeness, a range
  or containment are ordinary functions. The values are the ones the function took, after their conversions, so the
  check means what the call alone means and each argument is evaluated once; `--report` lists them as `values`. The
  compiler keeps them where the call has them, and a check that passes runs nothing for them, except that a class by
  value is copied bytewise first (the callee may change it). So what a reference parameter shows is the object as the
  call left it; a class by value with a destructor has no value (the callee destroyed it), nor has an
  `InitializerList`; a null pointer shows `null`, an argument left to its default is not listed, and a `char*` is
  read as C text. A call of a function or a member function has them; a call through a pointer or of a closure has
  none. The checked call is not inlined by kpp.
- **Values are shown only when every one prints**: a value prints through kpp's toString convention (its type's
  `appendTo` (14), or else its `str()`; a number, a bool, a character, text, a null pointer). When one of a
  comparison's operands or of a call's arguments cannot print, or has no value, the failure shows the expression and
  its location alone: `check failed: takesOpaque(o, nullptr, nullptr)`, never a `?` or one side. Not built yet: the
  standard library's containers print (they have no `appendTo`).
- **Integers in a check compare by value.** Inside `check` and `require`, a comparison of a signed and an unsigned
  integer compares their values (`std::cmp_equal`'s rule): `check(-1 == 4294967295u)` fails, which outside a check
  (the signed side converted) is true. The rule covers the comparison that is the check's whole expression: nested in
  one (`check(!(a == b))`, `check(a == b && c)`) it is C++'s.
- **Char pointers in a check.** Inside `check` and `require`, `==` or `!=` between two char pointers (`const char*`,
  `char*`, or one of them and a string literal) is a compile error, "compares addresses: write StringView(a) == b, or
  cast to (const void*) to compare the addresses": a converted `CHECK_EQUAL` compared their text, and the error
  points out such sites.
- **Test functions.** A function or class declared `test` (`test void requireBuildable(...)`, `test class
  GameViewFixture { ... }`) is compiled only in a test build and may use `check`, `require` and `fail`. A failure
  there names the check's location, then one `called from` line per test function up to the test
  (`file:line:column: called from here`). A lambda inside a test is part of the test. The line is the call's, the
  place `CallerLocation` gives it, for constructors (copying and moving too), operators, conversions and virtual calls
  too. A destructor has no call site, and a call through a function pointer or a `Function` has none either: they add
  no line, never a wrong one. Nor does a virtual call whose named function has no body (a pure one), a constructor
  while its member initializers run, a function-try-block's function, or an assignment of a part that the one of the
  object around it makes. Frames carry the sites, so no signature changes: before a call of a test function in test
  code the call site goes to a per-thread variable, and the body's first statement, a frame the parser writes, takes
  it onto a per-thread list that its destructor leaves; a constructor holds it while its member initializers run, and
  a virtual function without a frame that overrides a test function drops it on entry. A test function is therefore
  not inlined; code that is no test function and overrides none pays nothing.
  Every function and class declared in a suite is a test function implicitly; `test class X` makes all its member
  functions test functions, and an out-of-class body writes `test` itself, in another file too: a file's parser
  cannot know the class, and a build without tests must skip the body. Omitting it is a compile error. A function's
  first declaration decides, so later declarations may repeat or omit `test`, and adding it later is a compile error.
  Both rules hold for function templates, members of class templates and member templates, where `test` comes first
  (`test template<typename T> void f(T);`).
- **After a failure**: the failed test ends, and the run goes on, dependents included. `--exit-on-failure` (off by
  default) stops after the first failed test has finished; the rest count as not run (`3 tests, 1 failed, 1 not
  run`), and since dependencies run first, a failure in a dependency stops the run before its dependents. With
  `--jobs N` it starts no further suite. A failed test of a suite whose dependency, directly or further back, had a
  failure, prints `failed: B.x (after failures in: A)`. Whenever a test failed, the summary names the root failures,
  those no failed dependency explains, **the most fundamental first**, so that when something basic breaks the
  simplest failing test comes first: a root of a suite with fewer dependencies before it (its longest chain, 0 for
  none) comes before one with more, then the run's order; at most 20 names, then `and N more`; and when some failures
  came after failed dependencies, how many: `3 tests, 2 failed (root failures: A.y; 1 after failures in their
  dependencies)`. The order of the output, the marks and this list do not depend on how the tests ran: serially, or
  under `--jobs` and `--durations`, where tests run at once and in any order but are reported in the suites' order.
- **The runner's options**: `--suite NAME` and `--skip-suite NAME` (repeatable), `--with-dependencies` (adds the
  suites the selection depends on, whole, whatever selected the others; `--skip-suite` still wins), `--from NAME` and
  `--after NAME` (start the selection in the order at a suite, a test's full name or a test's name when one selected
  test has it, or just after it; an unknown or ambiguous name is an error, exit code 2, and so are both options
  together), `--tag TAG`, `--exit-on-failure`, `--shuffle [SEED]` (an unsigned number; without one the runner picks
  it; it prints `shuffle seed: N`, and one seed gives one order on every target) and `--jobs N` (worker processes;
  without it, one per hardware thread, `--jobs 0` one after another in the runner's process). Names on the command
  line match case-insensitively; `--filter` matches the full name. A `--filter` no test matches, a `--suite` or
  `--skip-suite` no suite has, and a `--tag` no suite has are errors, exit code 2: each would run nothing, or skip
  nothing, and pass. `--filter` and `--suite` together select the tests that match one of the filters and are in one
  of the suites; options that together select no test are the same error, `no test matches --suite X and --filter
  Y`. `--report` lines have `"suite"`, `"seconds"` and `"status": "not run"`, and the summary line is
  `{"summary":{"tests":N,"failed":N,"notRun":N,"seconds":S}}` (notRun: the tests `--exit-on-failure` left). `--help`
  prints the runner's options, then calls the program's `void testsHelp()` (its own options), and runs no test. A
  test that ran longer than 5 minutes gets a line when it ends, `slow test: Suite.Test ran longer than 300 s`
  (`--slow SECONDS` sets the limit). A test that runs longer than 10 minutes is failed by name, `failed: Suite.Test
  (timed out after 600 s)`, its worker process ended, and the run goes on (`--test-timeout SECONDS` sets the limit, 0
  none; there is none under `--jobs 0` and `-i`). When it happens the runner says so at once, with what the other
  workers are in (`timed out: Suite.Test ran longer than 600 s (worker 3)`, `still running: Other.Test for 12 s
  (worker 1)`), and on Ctrl-C it says what every worker is in (`interrupted`, then the `still running` lines; a run in
  one process says `interrupted in Suite.Test`) and ends with exit code 130.
- **Hooks.** If the program defines them, the runner calls `void testsSetup(const Vector<String>& arguments)` before
  the first test, with the arguments it does not know itself (without it an unknown argument is an error, exit code
  2), `void testBeforeEach()` before each test (a failure that ends it leaves the test's body out), `void
  testAfterEach()` after each test (a failure in it fails that test), and `void testsTeardown()` after the last. `void
  testRun(Function<void()> run)` wraps a test: `run` builds the fixture, runs the body and destroys the fixture, and
  the hook may call it again (a rerun to gather a report). Without the hook the runner calls `run` once. A failure's
  `TestEnded` passes through the hook; a hook that catches everything must let it go. `void testAssertFailed(const
  char* file, int line, int column, const char* text)` replaces what a failing assert does in a test build (it fails
  the test).
- **What a test build adds for the program.** `StringView currentTestName()` is the running test's full name, empty
  outside a test. `bool runTest(StringView name)` runs a registered test in place, through `testRun` and without
  `testBeforeEach` and `testAfterEach`, and `bool runCaptured(Function<void()> body)` runs a function the same way (a
  test that builds an inner test on the spot). Both return true when it passed; its failures are not printed and do
  not fail the caller, which writes `require(runTest(name))` if they should. `name` is `Suite.Test`, or `Test` when
  one test has that name (exact, case-sensitive); an unknown or ambiguous name, or the running test itself, fails and
  ends the caller. `TestEnded` is what a failed `require` throws, for a destructor that must not let it out.
- **A name that the statements hide.** In test code `check`, `require` and `fail` are statements, so `check(a, b)` is
  a check with a message. When a call of that name there would find a declaration (a local lambda, a member, a
  fixture's member, a function of an enclosing namespace, a member of a base that depends on a template parameter,
  which the instance reports, or a function of an argument's namespace) the statement is a compile error, "rename the
  declaration": the call would otherwise silently be read as a check. Elsewhere they stay ordinary names, and a test
  may call one qualified (`math::check(1)`, `::check(1)`). A global `check` is no exception, and a member named check
  stays fine: `obj.check(x)` and `this.check(x)` are member access, never the statement.
- **Catch2's tests** convert to these too: in a file that includes Catch2's header the converter writes its macros in
  kpp's syntax (Converter/CatchTests.inl). `CHECK` is `check` and `REQUIRE` `require`, a test's name its words as an
  identifier, each `SECTION` a test of its own (Catch2 runs the test once per section): the statements outside
  sections and the section's, whose block stays where one of its names is declared outside it too (a scope declares a
  name once, "The core language"), a `GENERATE` a loop over its values, and `INFO` and `CAPTURE` the messages of the
  checks after them; what has no counterpart stays Catch2's macro, a compile error. `kpp --test --this-pointer` builds
  such tests before the passes convert `this`.
- **GoogleTest's tests** convert likewise (Converter/GoogleTests.inl), in a file that includes GoogleTest's or
  GoogleMock's header, itself or through a converted one, and in a header that uses its macros and leaves the `#include`
  to such a file: `TEST(Suite, Name)` is `test Suite_Name`, `TEST_F(Fixture, Name)` `test Fixture_Name :
  testing::Running<Fixture>`, an `EXPECT` `check` and an `ASSERT` `require` (which ends the test, where GoogleTest's
  returns from its function), and what is streamed into one its message. A fixture's `SetUp()` and `TearDown()`, the
  numbers compared within a tolerance and `GTEST_SKIP` are of kpp's library [testing](../libraries/testing/README.md),
  which the converted program uses (`use("testing")` in its build.kpp, or `--library-root testing DIR`, with
  `--this-reference-library testing` beside `--this-pointer`). A `TEST_P` or `TYPED_TEST` is a suite whose `generate`
  adds a test for each value or type, and its body a member function of a test class derived from the fixture;
  `EXPECT_THAT` is `check(testing::matches(value, matcher))`, a `MATCHER` a class and a function (a source file's
  `private`), `EXPECT_DEATH` and `EXPECT_EXIT` `check(testing::dies(...))` and `check(testing::ends(...))`: in the copy
  of the process that runs such a body a failing assert writes its text to stderr and aborts, instead of throwing.
  `TYPED_TEST_P` and GoogleMock's mocks stay macros, compile errors.

### 9. Exceptions and RTTI
- kpp has exceptions, with C++'s `throw`/`try`/`catch` semantics, implemented on LLVM's unwinding: Windows SEH on
  Windows, the Itanium model on the other targets ("Targets and hosts"). The path that throws nothing costs nothing.
- `dynamic_cast` and `typeid` work for the whole hierarchy: a type descriptor behind the vtable names the class and
  lists its direct bases with their offsets, so a downcast or a cross-cast through any base finds its target. No
  virtual bases: a `virtual` base specifier is an error. A non-virtual base reached along two paths is two
  subobjects, as in C++: a qualified name (`b.Right::id`, `b.Right::get()`) goes through its own path, and a
  conversion to the repeated base itself is an error, ambiguous. `dynamic_cast` follows [expr.dynamic.cast] 8 and a
  handler [except.handle] 3: a base there twice or not public is no target (a descriptor says which base is public; a
  class with every base public and none twice takes the first hit, the fast path nearly every class is on). A failed
  cast to a reference throws BadCast, `typeid(*p)` of a null p BadTypeid. `typeid(x)` is an lvalue: the library's
  `TypeInfo` of the type, its name and its identity, an object that lives as long as the program. A class's descriptor
  begins with it.
- The vtable is MSVC's and COM's: the object's first word points at the first virtual function's slot, the slots
  follow in declaration order (an override takes its base's slot), `this` is the first argument and a class result
  goes through a hidden pointer after it. The type descriptor is the slot just before the first function (where MSVC
  keeps its RTTI locator), and the slot before it holds the offset of the subobject whose vtable pointer it is within
  the whole object (0 for the first one). So a COM interface (ID3D11Device) can be declared as a kpp class with its
  virtual functions in the header's order, and a C table of functions called through one. Not MSVC's: a virtual
  destructor's slot is a plain destructor (MSVC's takes a flag; COM interfaces declare none), overloaded virtual
  functions keep declaration order (MSVC groups them; COM has no overloads), and a class argument is passed as a
  pointer to a copy where MSVC passes 1, 2, 4 and 8-byte structs in a register.
- Multiple inheritance is C++'s, without virtual bases, laid out as MSVC does: the polymorphic bases first, in
  declaration order, then the other bases, then the members (bases are still built in declaration order and destroyed
  in reverse). The first polymorphic base is the primary base: at offset 0, its vtable pointer is the class's own, and
  the class's new virtual functions extend its vtable. A polymorphic class without a polymorphic base has its own
  vtable pointer at offset 0, before its bases. Every other polymorphic base keeps its vtable pointer in its
  subobject, pointing at a vtable the class has for that subobject: the base's slots in the base's order, each holding
  the final overrider, or a thunk that moves `this` from the subobject to the overrider's class and jumps to it. A
  virtual function that overrides only a secondary base's function also gets a slot in the class's primary vtable (the
  Itanium ABI's choice; MSVC adjusts `this` in the overrider instead), so a call through the class itself needs no
  thunk. A call moves `this` to the subobject of the class that declares the function and calls through that
  subobject's vtable pointer. A call that no override can change is a direct call, as C++ compilers make it: through a
  final class, or to a function marked final, where the slot holds the function itself (no thunk), so LLVM may inline
  it. A covariant override whose result does not start with the class the slot gives back takes a new slot in the
  primary vtable (both C++ ABIs' choice), which calls through its class use; the slots it overrides keep their callers
  through a thunk that moves the result to the base they expect, a null pointer staying null. Constructors point every
  vtable pointer at the class's vtables once the bases are built, and a destructor points them back at its class's on
  entry, so virtual calls during construction and destruction reach the class being built or destroyed, as in C++. A
  copy gets its own class's vtable pointers and an assignment keeps the target's. `delete` through a base frees the
  whole object (found with the offset in slot -2), and `catch` takes any base of the thrown class.
- Bit fields are laid out as MSVC does on Windows (the MSVC and the GNU dialect alike): consecutive bit fields share a
  storage unit while their declared types have one size and their widths fit (`u8 x : 5; bool on : 1;` share a byte,
  `i32 a : 3; u32 b : 4;` four bytes); a type of another size starts a new unit, aligned to that type. An unnamed bit
  field of width 0 (`i32 : 0;`) right after a bit field ends that unit: the next field starts at a boundary of its
  type's alignment, which the class takes too; anywhere else it is nothing. Off Windows bit fields are laid out by
  SysV's rules, the target's C: a bit field starts at the next free bit unless it would straddle a boundary of its
  type's size, then at its type's alignment; a zero-width one pads to its type's alignment; bit fields share bytes
  with each other whatever their types, and a member that is no bit field starts at the byte after them; a named one
  gives the class its type's alignment (an unnamed one does not). Under `#pragma pack(N)` and in a `[[packed(N)]]`
  class, whatever N is, a bit field is at the next free bit, across its type's boundaries, and a named one gives the
  class its type's alignment, at most N. So is one that GCC's attribute packs, its class's or its own, and without a
  pack it gives the class no alignment; an `aligned(N)` attribute on it is its first bit's and the class's, a pack at
  most. A union gives each of its bit fields bytes of its own from its start. Bit fields that share bytes are one
  storage unit, a byte array at its exact offset, read and written as an integer of its bytes, align 1; where it is
  longer than 8 bytes, each field as an integer of the bytes it touches. A member between two bit fields ends the unit,
  a `[[no_unique_address]]` one without storage too. A [[packed]] class keeps MSVC's rules. A struct shared with C has
  C's size, alignment, offsets and fields on each target.
- Every empty base takes no storage (Itanium's rule), on every target: MSVC gives only the first empty base none
  unless the class says `__declspec(empty_bases)`, so a class with two empty bases (`struct T : Empty, Empty2 { char c;
  };`) is 1 byte in kpp and 2 with MSVC. kpp shares classes with C alone, which has no bases. The class has at least
  the alignment written on an empty base (`struct alignas(16) Vector {};`), also a packed class.
- A base's padding holds nothing of a class derived from it, on every target: the derived class's own parts start
  after the base's whole size. MSVC lays them into the padding an alignas base's alignment adds (`struct alignas(16)
  B16 { char x; }; struct S1 : B16 { i32 y; };` is 16 bytes with y at 4, in kpp 32 with y at 16), and Itanium (Linux,
  FreeBSD) into a non-POD base's tail padding. So a copy of a base subobject, its size in bytes, never touches the
  derived class's members.
- `[[no_unique_address]]` on a data member of an empty class: it takes no storage, on every target, as an empty base
  (MSVC ignores the attribute), at offset 0 as Itanium's layout has it, and a class holding only such members is empty
  itself. Two objects of one type have two addresses, so a member whose class another part of the class holds (a
  base, another member, inside either) keeps its byte; so does one aligned to more than a byte. Itanium gives such a
  member an address inside the class without a byte of its own, so `struct { [[no_unique_address]] Empty a, b; i32 x;
  }` is 8 bytes in kpp and 4 with clang: sizes alone differ, every address differs. On a class that is not empty the
  attribute changes nothing: a member's padding holds nothing of the class around it, the rule for a base's. Anywhere
  but on a non-static data member that is no bit field it is an error, as clang's. `[[msvc::no_unique_address]]`,
  MSVC's spelling, is the same attribute.
- On Windows a class with a vtable pointer of its own lays its bases and members out from their largest alignment
  after it, as MSVC does: `class Over { virtual ~Over(); char c; alignas(16) f64 d; }` has c at 16 and d at 32 (48
  bytes), where Itanium's layout (the other targets) puts c right after the pointer, at 8.
- A pointer to a data member is the member's offset in its class, -1 when null: 4 bytes on Windows (MSVC's ABI), 8 on
  the other targets (Itanium's). A pointer to a member function is its function, and beside it the adjustment of
  `this` (16 bytes) where the class has a base at an offset (MSVC's multiple inheritance model). The code generator's
  layout and the compile-time sizeof and alignof follow one rule, so `Size<sizeof(i32 A::*)>` and a run-time sizeof
  agree. MSVC's unknown inheritance model (24 bytes, for a pointer to a member of a class incomplete where the
  pointer's type is written) has no counterpart: symbols do not depend on order, every class is known, so such a
  pointer has its class's size. Zero-initialization makes a pointer to a data member null, -1, wherever it zeroes one
  (C++'s [dcl.init] 6.1): a value-initialized one (`Data d{};`, `Data()`, `new Data()`, `new Data[n]()`, `T{}` and
  `T()` in a template), a member without an initializer or a base of a zeroed class, an array's elements after its
  list, a union's first member, and a global's or static local's image. The null member pointer is a constant:
  nullptr given to one and its type's value-initialization.
- A bit field's value promotes by its width, as C++'s [conv.prom] 5 has it, on every target (MSVC keeps the declared
  type): an operand of arithmetic, a comparison or `?:` that designates a bit field of an integer type is an i32 when
  i32 holds every value of its width, a u32 when only that does (32 bits of an unsigned type), and as its type when it
  is wider; one of an enumeration or bool promotes as its type. So with `u32 u3 : 3` and `u64 w3 : 3`, `u3 - 2` is the
  i32 -1 and `(w3 - 3) / 2` is 0, where MSVC computes 4294967295 and 9223372036854775807. An operand designates the
  field through parentheses, an assignment, a prefix ++ or -- and a comma's right operand, as clang's. The checker,
  codegen and the compile-time interpreter all follow it, a class template's width by its instance's arguments.
  Overload resolution ranks a bit field argument's conversion to the type it promotes to as a promotion
  ([over.ics.scs]): `f(s.u3)` with f(i32) and f(i64), or f(i32) and f(f64), calls f(i32); its declared type stays an
  exact match (h(u32) over h(i32)), and a 32-bit unsigned field, which promotes to u32, takes n(u32) over n(i64). A
  structured binding of a bit field promotes as the field does ([dcl.struct.bind] 5): `auto [a, b] = s;` over `u64
  w3 : 3` makes `b - 3` the i32 -1.
- On Windows, `throw` builds the object on the heap and raises an SEH exception (code 0xE0000001) carrying the
  object, its type descriptor and its destructor; every `try` gets a filter function that searches the descriptor's
  bases for each handler's type in order (so `catch (const Base&)` works, with the base-subobject offset applied);
  destructors between the throw and the handler run in cleanup funclets; a handler owns the object and destroys it on
  exit unless it rethrows. Calls that may throw become `invoke`s only where something has to happen on the way out, so
  code without destructible locals and without `try` is unchanged. An uncaught exception prints `unhandled exception
  of type T: message`, calls the terminate handler `setTerminate` installed (one for the program, kpp's own on every
  target), and aborts; the search ends the program before anything unwinds, the throw site on the stack.
- Rules that follow: a destructor is noexcept unless it or a base's or member's says otherwise, as in C++ ("A
  destructor's exception specification"), and a `noexcept(false)` one throws to the scope that ran it. C functions do
  not throw (calls to them stay plain calls), but an `extern "C"` function that a kpp body defines is kpp's own and
  may throw, whichever of its declarations a call names (a C library converted to kpp keeps C's names, and its
  `lua_error` throws). An exception cannot pass through a C callback frame that was not compiled for unwinding. A
  handler of a pointer by value or by const reference takes a thrown pointer that converts to it, as C++'s
  [except.handle] 3.3 and 3.4 have it (a derived class's, a less qualified one, any object pointer for `void*`,
  nullptr), and `catch (Base*&)`, a reference to a non-const pointer, its own type alone (3.1), as the standard says.
  When what a new-expression makes throws, a class's constructor or the value that `new i32(count())` calls for, the
  memory goes back, through the class's operator delete where it declares the one matching its operator new ([expr.new]
  26-27).
- `new T[n]` allocates n elements and builds each in order (a class by its default constructor; a scalar is left as
  it is, or zeroed by `new T[n]()`; `new T[n]{a, b}` builds the first ones from the list and value-initializes the
  rest). When T needs destroying, the block starts with a cookie holding n in its last 8 bytes, right before the
  elements, as MSVC's runtime lays it out (16 bytes for a T aligned to 16, malloc's alignment; more alignment is an
  error), and `delete[] p` reads n back, destroys the elements the last first, and frees the block; for a T that needs
  no destroying there is no cookie and `delete[]` only frees. The elements' destructors are T's own: `delete[]`
  through a pointer to a base of the elements' class is undefined, as in C++. An element's constructor that throws
  destroys the elements built so far, the last first, and frees the block. `new` throws BadAlloc when the memory
  cannot be had, and for a `new T[n]` whose size does not fit in a usize. An array type of another name makes an array
  too: `new Row` with `using Row = i64[100];` allocates 100 i64 and is an `i64*`. The array of `new i32[]{1, 2, 3}` has
  the length of its values; one without a length and without values is an error.

### 10. Draft types for forward references

When the resolver encounters an unresolved type name during Phase 2 (e.g. a class used before
its definition is indexed), it creates a *draft* `ClassDecl` marked with `ATTR_Draft` instead
of returning `Unknown`. All references to the same name in the same namespace share the same
`Ty*` pointer (a `TyKind::Class` pointing at the draft Decl), so when the real definition
arrives the Decl is filled in and every use sees the resolved type without patching.

**Mechanics.** Drafts live in a separate sharded map (`DraftShard`s in `GlobalScope::Impl`,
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

Drafts give a type that is used before its definition is indexed a stable `Ty*` identity, which the later phases
(template instantiation, codegen) use once the definition is there.

### 11. Evaluation order: C++17's rules

kpp evaluates operands in the order C++17 sequences them, so that converted code means what it meant:

- An assignment, `=` and every compound one, built-in or a class's or a free operator function, evaluates its right
  operand before its left ([expr.ass] 1, [over.match.oper] 2): `table[key] = *value` reads `*value` before
  `table[key]` inserts. The right operand keeps its value category: a temporary or an xvalue is still moved from, an
  lvalue copied. An operator function's by-value parameter is made of it before the left operand is evaluated.
- A subscript `E1[E2]`, a shift `E1 << E2` and `E1 >> E2`, and `E1.*E2` and `E1->*E2` evaluate their left operand
  first; a call evaluates the callee (and a member call's object) before its arguments ([expr.sub], [expr.shift],
  [expr.mptr.oper], [expr.call] 8). Overloaded operators follow the built-in operator's order.
- A parameter is made of its argument right after the argument is evaluated, before the next argument is
  (`take(std::move(x), x.size())` sees x moved from where the parameter is a value, not where it is a reference). An
  operator that C++ rewrites, `a != b` as `!(a == b)` and `a < b` by b's own function, makes the parameters of the
  function that it calls in that function's order.
- `new` allocates before it evaluates the initializer's arguments ([expr.new] 19).
- Otherwise C++ leaves the order unspecified (a call's arguments among themselves, the operands of `+`), and so does
  kpp: code must not depend on it.

An assignment used as an lvalue (`i32& r = (a[i++] = v);`) is the place it stored to; its left operand is evaluated
once.

**Allocation functions.** `new T` of a class with its own operator new (a member, or a base's) calls it with the size
and the placement arguments, `new (args) T` choosing among the class's by overload resolution, and a
delete-expression calls the class's operator delete after the destructor: its `operator delete(void*)`, else
`operator delete(void*, size_t)` with the class's size, never for a null pointer. `new T[n]` and `delete[]` call the
class's operator new[] and operator delete[] alike, those of the innermost elements' class for an array of arrays, with
the size the elements and the cookie take; a sized operator delete[] gets the size operator new[] was asked for, which
a cookie keeps for an element type without a destructor too (as the Itanium ABI has it), whichever operator new[]
allocates. A delete through a virtual destructor calls the operator delete of the object's own class, which slot -3 of
its vtable holds (a function calling it, null for free). When the constructor throws, the memory goes back through the
class's usual operator delete for `new T`, and for a placement form through the one whose parameters after the first
are its operator new's, or none. A class's operator delete is looked up on its own ([expr.new] 27, [expr.delete] 9): a
class that has one and no operator new gives back with it what the global operator new allocates, and one that has
none but a placement form gives nothing back when its constructor throws. They are static members whether or not they
say so; the type checker chooses them and records them on the node. A class's operator new hides the global ones (`new
(p) T` it does not take is an error), and `::new` and `::delete` pass the class's by.

The library declares the global ones, `::operator new(n)`, `operator new[](n)`, `::operator delete(p)` (sized or not:
stdlib/core/Sizes.kpp), malloc and free with BadAlloc, calling each other as C++'s do (new[] is new, a sized one the
unsized one, delete[] delete), and their aligned forms taking a std::align_val_t after the size
(stdlib/clib/AllocationFunctions.kpp), which take and give back a block of that alignment and call each other alike.
For a type aligned to more than 16 bytes, new and new[] call the form taking its alignment, a class's own or the
global one, and a placement form's too when there is one, as C++17's do ([expr.new] 19); the memory goes back through
the forms taking it: delete through the sized one, delete[] through the sized one with a cookie and the unsized one
without, a throwing constructor's unwinding through the unsized one (as clang and g++ do), a class's own the unsized
one first ([expr.delete] 10). A program may replace any of them by defining it ([replacement.functions]): its
definition is that function (the library's is never a candidate, nor emitted), and it may declare placement forms of
its own. When a program declares any global allocation function, every new-expression and delete-expression without
a class's own calls the global ones (a delete the sized one, as clang's sized deallocation; delete[] the sized one
when there is a cookie; a virtual destructor's through slot -3 with the whole object's size); otherwise new and
delete allocate with malloc and free themselves. An allocation function that is noexcept says it has no block by
returning null ([basic.stc.dynamic.allocation] 3): a new-expression calling one, a class's own or a global one, is then
null, nothing built and its initializer not evaluated, and new[] of a count that is bad is null without the call
([expr.new] 8, 17). The library declares std::nothrow_t, std::nothrow and the non-throwing forms, which take a `const
std::nothrow_t&` after the size (and the alignment), give what the throwing ones give and null where they throw, and
their operator delete ([new.delete.single] 5-8): `new (std::nothrow) T` calls them in every program, one without
allocation functions of its own too. The library's containers allocate with malloc either way
(docs/stdlib-conformance.md). Not built yet, and an error: an operator new that is a template.

**Const and volatile.** A const object is never modified: a built-in assignment, compound assignment, increment or
decrement of a const value, and the implicit copy or move assignment of a const class object, are errors ([expr.ass] 1,
[expr.pre.incr]), in a template's instance only when its function is emitted. `volatile T` alone is volatile, not
const. A non-const member function is no candidate for a const object ([over.match.funcs] 4-5): calling one, or the
class's own operator, on a const object is an error. A read or a write of a volatile scalar is `load volatile` or
`store volatile`: through its name, a pointer, a reference, an element, a member of a volatile object, whose members
are volatile as a const object's are const. Its value is no constant, a const one's neither, nor is that of a `mutable`
or volatile member of a const object, which the program may have written since the object was made ([expr.const] 5.9):
no array bound, template argument or static assertion takes it, and a variable whose initializer reads or copies it is
initialized where the program runs (`GlobalScope::Impl::asRead`). In a volatile member function `this` is a volatile
object, so its members are volatile, a mutable one too. Volatile overloads as const does: it is part of a member
function's identity, its name in the IR and its out-of-line match, a `volatile` object takes volatile members only, and
a qualification more is the worse conversion. Not built yet: a volatile class copied whole, and a volatile bit field,
are plain accesses.

**Copies and moves.** What makes an object from another one of its class, or a closure from a closure, is one
decision, which the checker, the traits, code generation and the interpreter ask (`GlobalScope::objectCopy`), by how
the other one is given: an lvalue, or an object that ends or is moved from, each const or not. Of the copy and move
constructors that the class declares, those with default arguments for further parameters among them, it is the one
overload resolution takes, as in C++ ([class.copy.ctor], [over.match.best]): `T(T&)` before `T(const T&)` for an
object that is not const, of two alike the more constrained, none whose requires clause is not satisfied (which still
leaves the class no implicit one), and a constructor template only where it takes the object better. An implicit copy
constructor takes a const object only where every part's class copies a const one, and gives a `mutable` member as not
const. An implicit or defaulted move constructor that a part's class makes deleted is none: the object is copied, all
of it. Two that take the object equally well are an error, for an object of a derived class too. A part whose class has
a constructor template that takes the part better than its copy or move constructor is made by the template, marked
`implicit` or not, as every part is initialized directly.

An assignment decides alike, by how the other object is given (`GlobalScope::Given`): the class's operator= that
overload resolution takes for it, one that takes its parameter by value among them, or the implicit one, which assigns
each base, member and element as `part = other.part` does ([class.copy.assign] 12): by the copy or move assignment of
its class, or by a function made of a template where that takes the part better (`operator=(Pointer<U>&&)` beside
`operator=(const Pointer&)`, for a part that ends). No conversion function of the part's makes what an operator= takes
there. The implicit one takes a const object only where every part's class has a copy assignment that takes one: that of
a class with a part whose class has an `operator=(Part&)` alone is `operator=(X&)`, and `x = constant`, `x = X()` and
`x = move(y)` are errors ([class.copy.assign] 2), as they are for a class that declares such an operator= itself.

**Smaller rules of C++**, each as clang and g++ have it:
- `c ? throw x : a` is `a`, its value category too.
- An object no call operator of which takes it and the arguments is called through a conversion to a pointer or a
  reference to a function, chosen among its marked conversions by how each takes the object and by how its function
  takes every argument, two alike being an error ([over.call.object] 2); std::isInvocable, std::InvokeResult and
  std::Function ask the same. A call operator that takes the arguments is used first, where C++ can call the two
  ambiguous (`t(4)` with `operator()(long)` and a conversion to `int (*)(int)`: kpp calls the operator).
- A lambda holds a copy as the variable's own type, const only where that is; the body of one that is not `mutable`
  sees it as const, and a lambda in it that captures it copies a const object. `[&w = e]` declares `auto& w = e`.
- An array captured by copy is copied element by element.
- A variable template is one object for each arguments, linkonce, const or not: constant data where its initializer is a
  constant, else built at startup as any other global (its instances before the globals whose initializers name them, an
  explicit specialization in its place in the file, whether anything names it or not), and a `thread_local` one by each
  thread at its first use there. One that is a reference is what it refers to, whose address is a constant, or is bound
  at startup. A constexpr one that is no constant is an error.
- The built-in subscript takes the pointer on either side: `2[a]` is `a[2]`, its left operand evaluated first.
- A constructor has one initializer for each member and each base, one for an anonymous union's members, and none beside
  the constructor of its own class that it delegates to ([class.base.init] 5, 6, 9), whatever a template's arguments
  make the bases. An initializer's name is looked up in the class, never among the parameters:
  `Call(Args... args) : args(args...) {}` initializes the member args.
- A character literal of two to four characters is an `int`.

**SSE, MMX and AVX vectors.** `_mm_srli_si128` and `_mm_slli_si128` take the instruction's byte as their count, zero
from 16 on. A brace list of an SSE vector gives its lanes in order and zeroes the rest, as clang's vector literal and
MSVC's union do: `__m128 v = {x};` is (x, 0, 0, 0), in a local, a functional cast, a return, a member initializer, an
assignment and a global; one value of a vector, or of a class converting to one, is that vector. More values than
lanes are an error, as clang's "excess elements in vector initializer": kpp's `__m128i` has 4 lanes of int32, where
MSVC's union takes 16 chars and clang's vector 2 int64; a lane's value narrowed is refused as an element's is.
- An operator on SSE vectors works lane by lane, as clang's GCC vectors: a float vector's `+ - * /` of two of its
  type, or of it and a scalar converted to the lane's type and given to every lane, its `-` and `+`; an integer
  vector's `& | ^` of two of its type and `~`; the result is the vector. A scalar converts where nothing is lost, as
  clang's "implicit conversion would cause truncation" has it: a float to a double lane, an integer of no more bits
  than the lane's mantissa (24, 53), another only as a constant the lane holds exactly (`v * 2`, `v - 0.5`; not `v *
  0.1` or a double variable with float lanes).
- An integer vector's other operators, and any with a scalar, are errors: kpp's `__m128i` has 4 lanes of int32 and
  clang's 2 of int64, so `i + j` and `i & 1` would work on other lanes than clang's, and MSVC has no operators on
  vectors; an intrinsic names its lanes. So are a comparison (clang's is a vector of masks, not built), two vector
  types (clang reads the right one's bits as the left one's lanes), a float vector's `% & | ^ << >> ~`, and `++` and
  `--`. A conditional of an SSE vector and a scalar is the vector, the scalar given to every lane as an operator's
  is, and a scalar beside an integer vector is an error.
- A vector converts to a vector of its size by its bits (clang's lax vector conversion, and its cast), to none of
  another size, and to or from no scalar, implicitly or by a cast, as clang has it: an intrinsic gives the lowest lane
  (`_mm_cvtss_f32`) or a value in every lane (`_mm_set1_ps`), and MMX's `__m64` and a 64-bit integer convert by their
  bits.
- MMX's `__m64` is one int64 lane, as clang's; its operations are LLVM's on the 64 bits as 8, 4, 2 or 1 lanes, and
  SSE2's shifts, packs and products on the low half of a register, as clang 20 builds them: no MMX register is used,
  and each gives what clang 19's mmintrin.h gives. `_mm_empty` is emms, and gives its function MMX, as clang's has
  `__target__("mmx")`, so a ThinLTO link that compiles it for LLVM's generic CPU can select it. An `__m64` given to an
  `__m128i` is an error, a vector of another size.
- GCC's target attribute (`__attribute__((target("sse4.1,avx2")))`, before a function's declaration or after its
  result's type) gives the function the instruction sets it names, as GCC and clang do: GCC's names are LLVM's
  features, added to the definition's "target-features" beside those its operations give it (section 5, "MSVC's
  intrinsics that are instructions") (`sse4` is SSE4.2, `no-X` takes X away); a name x86 has not, `arch=` and
  `tune=` are errors, and so is the attribute on a variable; on arm64 it gives nothing, as clang ignores x86's names
  there. kpp's inliner leaves a function with the attribute alone (LLVM's inlines it where the caller has its sets).
- AVX is the exception to section 5's rule: AVX decides how a function passes a 256-bit vector (one register, where
  SSE passes it in two), so it comes from the attribute alone, and AVX's and AVX2's `_mm256_` operations in a
  function without it are an error, as clang's "requires target feature", a lambda's too (a lambda has not its
  function's attribute, as in clang). `__m256i` is eight int32 lanes, as `__m128i` is four. A call that gives or
  returns a 256-bit vector by value is an error where one of the caller and the function called has AVX and the other
  not, as clang's "changes the ABI": the two would look for it in different places; so is such a call through a
  pointer or a virtual function, where kpp cannot tell which the function called is. Two functions without AVX pass
  one as SSE passes it, as clang does. The operations built give what clang 19's give; another `_mm256_` one is an
  error until it is built.

### 12. The build description: build.kpp
A project's builds are described in `build.kpp` at its root: kpp, run by the compile-time interpreter, so it can
compute but only describes (no I/O, no processes, no C). The project's code is in `src/`, its own libraries and its
copies of registry releases in `libraries/` (copies it may change: section 35); registry libraries it keeps no copy of
stay in a shared cache, and `build.lock` pins every registry library. One project may build several executables from
shared sources, a target leaving files out rather than having its `main` replaced. With no build.kpp, `src/` is one
executable with debug and release. Writing `project.use("json")` adds a library: the next build finds it
(`libraries/`, cache, registry) and records it in build.lock; a release of kpp brings the official libraries in its
`libraries/`, found after the project's own copy, so the installed kpp alone is enough. In the project's directory
the compiler alone builds it (`kpp`, `kpp --release`). A kpp library is a project without an executable: its
build.kpp says `project.library(NAME)` with its version, licence, minimum kpp, source roots and test roots, its
sources join the program of whatever uses it, and `kpp --test` runs its tests ([build.md](build.md), "kpp
libraries"). The details: [build.md](build.md), "The build description".

**Targets and configurations.** Two axes: targets (executables, libraries) and configurations (debug, release, a fast
release, a sanitizer build ...), each named configuration a list of `config::` constants (mainly) that define it;
what is built is a target and a configuration. build() runs once and declares the matrix: named configurations
(`project.configuration("fastdebug", "debug")`, debug and release built in) hold `config::` constants, `optimize`,
`debugInfo` and compiler options; constants are set for the project, a configuration, a target and a cell, the command
line's `--config` over them all. `kpp TARGET CONFIGURATION` builds one cell into build/<configuration>/<target>.exe,
with its own compile server and cache. For a cell that needs something special (a configuration's build of one
target), an optional `void configure(Cell& cell)` runs once per cell on copies of its target and configuration.
Visual Studio gets one project per target and one solution configuration per named configuration; the language
server checks the chosen cell. Details: [build.md](build.md), "Targets and configurations".

**Library options.** A project that adds a library learns which config values the library takes, with their
defaults. A library's build.kpp declares each option with a type, a default (none: required) and a description
(`zlib.option("debug", false, "...")`); its code reads `config::zlib::debug`. Users set it through
`use("zlib").config(...)`, a `zlib::NAME` constant of the project, a configuration, a target or a cell, or `--config
zlib::NAME=VALUE`. An unset required option, an undeclared one and a value of the wrong type are errors; `kpp
options` lists each cell's values and who set them. Details: [build.md](build.md), "Library options".

**config:: defaults in source.** A file declares one at its top level, first on its line: `config bool finalRelease =
false;`, `config i32 level = 6;`, `config StringView mode = "fast";`, `config Platform home = Platform::Linux;` (an
enumeration named as from the global scope); `config i32 port;` has no default and is required. A library's is
`config::LIB::NAME`, the program's `config::NAME`, so a library can be used without filling many values, and its user
can still set them. The default is the lowest value: anything that sets it (build.kpp's project, configuration,
target, cell, use(), `--config`) wins, its value checked against the declared type. Errors: a required one nothing
sets, two declarations of one name that differ, a value of the wrong type, a declaration of kpp's own (debug,
platform, mingw, tests), a library's name declared both in source and by build.kpp's option(), and a `config`
declaration anywhere else (in a namespace, a class, a block). A top-level `config` followed by a name is always one: a
type named `config` there is an error. kpp reads the declarations from the tokens (src/config.cpp) before any file is
parsed, since the parser's declaration-scope if constexpr, `when` and `requires` read config:: values; the parser
never sees one. kpp takes a library's as its options (`kpp options` shows the default and where it is declared). Open:
whether source declarations replace option(). Details: [build.md](build.md), "config:: defaults in source".

**What build.kpp can run.** build.kpp itself cannot run anything (the interpreter has no I/O), and checking or opening
a project runs only kpp and the compilers, never a command or program the project names. What projects used commands
for, kpp does itself, typed:
- the build number and revision from git, and a file's text: `buildInfo()` ([build.md](build.md), "Build
  information");
- copying or linking the executable and writing a missing config file after the build: `linkAfterBuild`,
  `linkAfterBuildIfThere`, `writeAfterBuildIfMissing` ([build.md](build.md), "Steps after the build");
- kpp options and clang flags a configuration or a cell gives (`argument`, `clangFlag`, `cFlag`) are an allowlist, as
  Go's cgo flags are (Project/Describe.cpp, allowedKppOption and allowedClangFlag): kpp's own options that name no
  program, sysroot, standard library or output (not `--clang-flags`, `--sysroot`, `--std`, `--exe`, `--emit-llvm`,
  `--cinclude`, `--lib`, `--exclude`, which have their own build.kpp calls where they are needed), and clang flags of
  one word that change only how code compiles (-O, -D, -U, -W, -g, -f and -m but -fplugin=, -fpass-plugin= and
  -mllvm, -std=, clang-cl's /O /D /W /EH /Zc: /arch: /std:); anything else is an error naming it, since a flag that
  loads a plugin would run code under `--check` and in the editor too;
- `beforeBuild` and `afterBuild` (a shell command line around every build) are errors naming what replaces them.
  kpp's own `--before-build` and `--after-build` of `--generate-visual-studio-files` without a build.kpp stay: a
  person types them.

**Command steps.** A build that replaces every other build tool runs programs after the link (`dsymutil`, `lipo`,
`actool`) and generates files before it, each only when its inputs changed, so the project being built may declare
commands, as steps of a target, as make, CMake, MSBuild, Xcode and Cargo do:
- A step is a program and a list of arguments, with no shell between; the files it reads and writes; and the steps
  it comes after: `game.step("dsym").run("dsymutil", {"{exe}", "-o", "{exe}.dSYM"}).input("{exe}").output(...)`
  ([build.md](build.md), "Command steps").
- **A library may not**: a build.kpp that declares a kpp library and a step is an error, for a library inside the
  project's repository too, so using a library still runs none of its code on your machine. The root project declares
  the steps its libraries need.
- **Only a build runs them.** `--check`, the language server and the generation of IDE files run no command; a step
  that is wrong (a circle, an output outside the project) is still an error under `--check`.
- **Only when out of date**, by size and time of the files it reads, a missing file it writes, a changed command, or a
  step before it that ran: a build with nothing changed starts no process.
- **No prompt** before the first build of a clone, as no build tool has one. kpp prints each command as it runs it.
- Not built yet: a step over several cells (a universal binary's `lipo` of the arm64 and the x86-64 builds), steps
  run in parallel, and a typed step that copies a directory.

Beside the steps, `debug(...)`'s command names the program F5 and `--run` start (the person starts it), and `kpp
measure`'s compare commands run only when a person types `kpp measure --compare`.

**build.kpp.user: each person's own settings.** `build.kpp.user` beside build.kpp holds how this machine runs the
project's builds, never committed (`kpp new`'s .gitignore names it; `*.user` is in most already). A project's command
writes it, with every setting at its default and a comment saying what it does, when the project has none. Its lines
are `NAME = VALUE` and `//` comments, read by kpp itself: it describes no build, so it is no kpp code for the
interpreter as build.kpp is. A name kpp does not know, a setting given twice and a value out of range are errors, and
the command builds nothing until it is fixed. `maxConfigurationsInMemory` (default 2) bounds the memory the compile
servers take: a configuration is the compile servers of its cells, one per target, and when one more is built, the
servers of the configuration used least recently exit, each server checking itself between its builds, never during
one. build.kpp's description's server and `kpp --test`'s (built in kpp's run cache) are not counted. Details:
[build.md](build.md), "build.kpp.user".

**What a library's build.kpp can do.** A library added to a project must not be able to do anything unexpected on
the computer through its build.kpp. A build.kpp runs in the compile-time interpreter, in a kpp process of its own
(Project/Describe.cpp, describeCommand), compiled with projectlib and the settings kpp writes: it cannot read or write
a file, start a process, reach the network or the environment, or call C (a function without a body is no constant;
the interpreter runs memcpy, memmove, memset, memcmp, memchr, strcmp and strlen itself, on its own values), and its
steps and memory are bounded. Its one output is the description text, which kpp parses; a used library's description
is untrusted, since its build.kpp may overload projectlib's helpers and write any text. Of a used library's
description kpp takes only its library section (name, version, licence, minimum kpp, roots, use(), system libraries,
options, unscoped, thisReference, and its C include directories, `cInclude`: section 35): its executables,
configurations, steps, debug commands, compiler and linker arguments, the project's C include directories and `kpp
measure` commands are the project's own build.kpp's alone, and a used library that declares C libraries is an error.
What it could still point kpp at is checked (Project/Describe.cpp; tests/project.ps1, section libraries):
- A library's roots and test roots are inside its directory, after links and junctions are followed; one outside is
  an error before any file of it is read (it would put any directory's .kpp files into the program).
- A library's C include directories (`cInclude`) are inside its directory too, checked the same way: the C import
  reads headers from them for every program that uses the library.
- A system library (`systemLibrary(NAME)`) is a name: letters, digits, `_ . + -`, not starting with `-`, optionally
  after one `:` (`:libssl.a`); kpp passes it to the linker as `-lNAME`, and a path or a name read as an option is an
  error, for a project's own too.
- A used library's `use(NAME, local(PATH))` names a directory inside the one holding the library, its own or a
  sibling's (`../zlib`); the project's own build.kpp may name any.
- A used library's `extern "C" import` (a file under a `--library-root`) names a header of the include directories: a
  relative path without `..` or a drive, which clang finds only in the target's system directories and the project's
  own `--cinclude` ones; an absolute path or one with `..` is an error before clang runs (Driver/CImport.cpp). A used
  library cannot give clang C text of its own, so it has no `#include` or `#embed` of a path either.

What it cannot be kept from: a used library's code runs natively wherever the program or its tests run, as in every
language's packages, and its build.kpp sees the command line's `--set` values.

**DEBUG as config::debug.** The converter makes a C++ program's configurations one kpp text. Each conditional on
DEBUG, _DEBUG or NDEBUG becomes `if constexpr (config::debug)` (NDEBUG `!config::debug`) at the scope it stands at:
function bodies, class bodies (debug-only members) and namespace scope. A condition's platform parts fold first
(`defined(WIN32) && !defined(DEBUG)` is `!config::debug`). A discarded config branch in a function body is not
name-checked, so it may name what only the other configuration declares.
- `kpp --convert --convert-marks [--convert-release]` converts the program as its debug or its release build
  preprocesses it, each #if group marked where its first and last directive stood, and each use of a macro of the
  file marked too (a macro may be defined otherwise in the other configuration). `kpp --convert-merge DEBUG RELEASE OUT
  CHOICES` makes the two one text. A group whose two texts are the same is written once, whatever its condition: so
  the platform parts of a condition fold, and a macro that a configuration's #if defines is followed to its uses, with
  no condition parsed.
- A group whose texts differ, where a statement, member or declaration stands, is written by section 19: each
  declaration of one configuration as `when (config::debug)` (`when (!config::debug)`), a local, member, static or
  namespace-scope one alike, so it is the enclosing scope's (a later group's use sees it, an object lives to the end of
  its block, a member is in the layout where the configuration has it); one declaration in each that differs only in
  its initializer as one choosing, `static constexpr u32 ITERATIONS = config::debug ? 16 : 128;`; and the statements
  between as `if constexpr (config::debug) { ... }` blocks, in order. A declaration ends at its `;` or at the `}` of its
  body; the braces of its value are inside it (`int more = Pair{n, 7}.second;`, a lambda's). Comments alone, no code in
  either text, of one configuration or the same in both (white space aside), are the comment, once, in no block;
  comments that differ keep their conditions. A macro's use as a statement is `if constexpr (config::debug) { debug; }
  else { release; }`; one that is nothing in both, as the statement of an `if`, an `else` or a loop, is `{}`. A
  difference anywhere else is reported, never chosen silently.
- A group that is the statement of an `if`, an `else` or a loop without braces is chosen in braces, `if (n > 0) { if
  constexpr (config::debug) a(); if constexpr (!config::debug) b(); }`, so that every choice is the `if`'s: each text's
  first statement is in them, and what a text has after it follows the closing brace. Where one text alone has a
  statement there (the other's `if` has the one after the group), and in a `switch` without braces, the difference is
  reported.
- A group whose debug text is its release text with asserts (`(lua_assert(c), (e))` in debug and `(e)` in release) is
  written as the debug one: kpp's assert is the configuration's own (nothing, its expression unchecked, where
  config::debug is false).
- A choices file takes a group no `if constexpr` can choose between from one configuration for both, with the reason.
- The converter's own rewrite of a header's macro stands over the header's definition: ALWAYS_INLINE, nothing under
  DEBUG and `__forceinline` otherwise, is `[[forceinline]]` in both. It is for the macro that the converter knows, by its
  text, or where a header outside the program has it (Windows' TEXT and CALLBACK, `<cmath>`'s M_PI). What a program has
  of its own under such a name, a macro of another meaning (`#define LOG_DEBUG(x) std::cerr << x`) or a declaration (a
  class RGB, an enumerator NEAR), is converted as its other names are, in its file and in those that C++ reads after it.
- A function-like macro that is nothing in one configuration is expanded to nothing at its uses.

**A final release as config::finalRelease.** A release that ships (FINAL_RELEASE, PACKAGED_BUILD, ALL_IN_ONE, which
come and go together) is one more configuration: `kpp --convert-final` converts it (with --convert-marks), and
`--convert-merge DEBUG RELEASE OUT CHOICES FINAL` merges the three under one constant, `config::finalRelease`,
declared in source with its default (`config bool finalRelease = false;`), set true by the final configuration:
- A group whose release and final texts are the same is chosen by `config::debug`. One whose debug and release texts
  are the same, but whose final text differs, is chosen by `config::finalRelease` the same way: `when`,
  `config::finalRelease ? a : b`, `if constexpr`. A final build is never a debug one.
- One whose three texts all differ has its debug and release texts merged first, and that text against the final one.
  A `when` inside reads `when (!config::finalRelease && config::debug)`.
- Links of an if-else chain that one configuration alone has (`#ifndef FINAL_RELEASE else if (b) {...} #endif`) keep
  their places, each condition joined with the configuration's: `else if (!config::finalRelease && (b))`, `else if
  (!config::finalRelease) x;`. A static_assert of one configuration is `static_assert(!config::finalRelease || (c),
  "...")`.
- A group inside an expression is taken from one configuration (the choices file, with the reason).

**Build variants as config constants.** A program shipped as several builds by defines (STEAM, DEMO, HEADLESS,
SPACE_AGE) has a config constant per define, declared in source (`config::steam`, `config::demo`, `config::headless`
false by default, `config::spaceAge` true); a define that only some variants' builds set and that goes with them
(DISABLE_UPDATER with STEAM or DEMO) has none of its own. The program is converted for each combination of the
defines (`kpp --convert-define NAME`, `--convert-undefine NAME`), and the conversions made one by `--convert-merge-flag
OFF ON OUT CONDITION`, a constant at a time, as two platforms are (programs/factorio/variants.ps1). The two sides of
each merge differ in that constant alone, every other one's choices made alike in both, so a group one define decides
is chosen by its constant alone, and one that several decide is chosen by each in turn, right for every combination.
build.kpp's configurations set the constants.
- A link of an if-else chain that a variant alone has is joined with its constant, as a configuration's is (`else if
  (!config::demo && (...))`), not the whole if statement written once per variant; links on both sides of a merge are
  joined each with its own side's constant, one chain. Such a link's code then compiles in every build, so a link that
  calls what a variant alone declares calls a function every build has instead (a source edit).
- A merge's two sides line up again where an earlier merge widened a statement on one side alone, and a class's `{` is
  told from a list's by its code, its comments left out.
- Where a merge writes a constructor once per variant for one member initializer, the program writes it once, the
  initializer choosing: `nextUpgrade(config::demo ? IDConnector<EntityID>() : IDConnector<EntityID>(input,
  "next_upgrade"))`.

**One spelling on every platform.** The program is converted for each platform too (`--convert-platform linux`,
`freebsd`, `mac`: clang's predefines for the target and the build's defines), each configuration's texts made one by
`--convert-merge-platform` as the configurations are (`config::platform == Platform::Windows`, `== Platform::Linux`,
each named, never an `else`), then the configurations by `--convert-merge`. Code that differs between the platforms
outside an #if group cannot be merged, so a name spelled per platform is one spelling, declared per platform:
- Strings are UTF-8 on every platform; kpp has no wide or native string literal. Wide strings (`L ## x`, wchar_t
  program arguments, a native string type) are UTF-8 Strings on Windows as on Linux, converted to wide only where the
  Windows API takes them: wmain's arguments (converted to UTF-8 before the program's main, which takes `char**` on
  every platform), ShellExecuteW's parameters and CreateProcessW's command line. A path's text in them is its
  `string()`, UTF-8.
- Hand edits of the C++ before the converter reads it are a source edits file (`@ FILE: why`, the old lines after `-
  `, the new after `+ `; every occurrence is replaced, on every platform and configuration, and an old text the file
  no longer has fails the conversion, so an edit is never silently stale).
- A C header's macro with a known kpp spelling is that spelling on every platform: errno is
  `(*platform::errnoLocation())` (the stdlib's accessor: `_errno()`, glibc's `__errno_location()`, FreeBSD's
  `__error()`), alloca is the builtin `__builtin_alloca`, which the C import declares on every target.
- A string macro written out at its uses is marked there with the literals it joins, and a use whose literals differ
  is one expression choosing: `"left-" WIN_KEY_NAME` is `(config::platform == Platform::Windows ? "left-" "windows" :
  "left-" "super")`. A declaration whose initializers are literals that differ, strings included, chooses its value as
  a configuration's does: `const auto PLATFORM = config::platform == Platform::Windows ? "win64" : "linux64";`, also
  where a group holds several declarations of which some are the same.
- A use of a macro that is another name (ftello64: `_ftelli64` or `ftello`) is marked too, and differs as a group
  does.
- A group whose platforms' texts differ where no statement or declaration stands (a link of a call chain, an entry of
  a brace list or an enum, a constructor's initializer, `|| condition` in an `if`) is widened, on both alike, to the
  statement or declaration around it, which each platform then has whole: `if constexpr (config::platform ==
  Platform::Windows) { ... }` and `... Linux) { ... }` blocks, or a `when` declaration for each (a constructor, an
  enum, a variable). So is a group whose text closes a bracket of the code before it, or leaves one open, on either
  platform: `...; } else {` is widened to the whole if statement, `do {` to its `} while (...);`. So is the statement
  of an `if`, an `else` or a loop without braces that one platform alone has: the whole `if` is each platform's. A
  text whose brackets still have no end in it is an error. The statement's other groups are inside it with their
  marks, and the configurations' merge after it merges them there. The platform merge writes each group's marks back
  as they stood, so that the configurations' merge after it cuts each configuration's text alike.
- The forward declarations a converted file keeps at its top (a class no file of the platform defines) are all
  platforms' together, one platform's own `when` that platform.
- A file of one platform's build alone, or whose code is all in #if groups the other platforms leave out, is that
  platform's: its files `requires config::platform == Platform::Windows`, its text as converted.
- C libraries are converted for every platform too (--c-sources with --convert-platform: the build's defines and
  clang's predefines as C) and merged by config::platform, each C macro's use marked as a C++ file's are. Their own
  differences are source edits. Texts that differ in comments alone are Windows'. A port's merged text is checked
  against each platform's own conversion (tools/ports/check-merge.py): with its choices made for the platform, each file
  is the platform's own, token by token, braces around the one statement of an `if`, an `else` or a loop aside, and any
  other is an error.
- The POSIX and Apple headers a platform's code includes are imports by their paths, that platform's alone; a header
  only another platform's #if branch includes is no file of this one; each platform's build leaves out the other's
  files.
- Member macros are each platform's (winsock2.h's s_addr and s6_addr on Windows; glibc's s6_addr, sa_handler, st_mtime
  and ifa_broadaddr on Linux, FreeBSD's and macOS's their own, macOS's sys/stat.h times `st_mtimespec.tv_sec`), marked
  so a statement using one is each platform's; an if-else chain whose links differ by platform is each platform's
  whole if statement; SIG_DFL is nullptr; intrin.h is imported on every platform (immintrin.h off Windows).
- macOS's sys/select.h FD_SET, FD_CLR and FD_ISSET call the SDK's inline functions, which check the descriptor against
  the set's size; its htons, ntohs, htonl and ntohl, macros alone there, are libkern's swaps,
  `((__uint16_t)_OSSwapInt16(x))` and `(_OSSwapInt32(x))`. CoreFoundation's CFSTR("text") is CFString.h's own
  function where clang's builtin is not, `__CFStringMakeConstantString("text")`: the same immortal string for the same
  text, the C import having no function-like macro.
- FreeBSD runs the POSIX code a program has for Linux, so it is converted with Linux's defines. Linux's and FreeBSD's
  conversions are merged first (`--convert-merge-platform LINUX FREEBSD OUT Linux FreeBSD`), then that with Windows'
  (`... Windows Linux,FreeBSD`: the second platforms' condition `config::platform == Platform::Linux ||
  config::platform == Platform::FreeBSD`), the C libraries alike. In the second merge, a `when` or an `if constexpr`
  block of the first one keeps its own condition where its platforms are among the second side's, and a declaration
  or a run of statements that Windows has as it is and the second side as its first item, the same text, is written
  once, of both; statements the first merge wrote whole for each platform line up with Windows' text of them. An asm
  statement (`__asm__ __volatile__ (...)`) is a statement, not a declaration that a `when` takes.

### 13. Integer types and sizes
Distinct fixed types, with names that say their size, and every size unsigned.

**The rule.**
- **kpp's integer and floating types are the built-in names** `u8 u16 u32 u64 i8 i16 i32 i64` and `f32 f64`, and
  `usize`, which is `u64`. They are the standard way to write a number in kpp. Each is one of C++'s types under another
  name (`u32` is `unsigned int`, `i64` is `long long`, `u8` is `unsigned char`, `f64` is `double`), so C interop,
  layouts and overloads are C++'s: a converted `f(int)` beside `f(int32_t)` is one function.
- **The names are built in, as C++'s `int` is.** What a bare name finds may not take one of them, `usize` included: a
  typedef, an alias, a class or enum, a class's own type, a function or variable of a namespace, a parameter, a template
  parameter or a local of that name is "`i32` is built in: it names a kpp number type, and only a data member, a member
  function or an enumerator may take its name (design.md 13)". Those three may, as `this.`, an object, the class or the
  enum names them (`p.u32`, `Format::u8`; a bit-field `unsigned u32 : 32`). A lookup from kpp code finds no declaration
  of one, so a bare name of one is kpp's type in every file, beside such a member or declaration too (`sizeof(u32)` in
  a class with a member u32 is 4). Imported C keeps its own typedefs (a header's `typedef uint8_t u8;`, kpp's u8 where
  the two agree), and so does the C++ the converter reads. The converter drops a C or C++ alias of a number name for
  that same type (`typedef uint8_t u8;`, `typedef int32_t i32;`), keeps one for another type (an error), and renames a
  local or parameter of such a name (`size_t i16` is `usize i16_`).
- **C's names are for C interop.** These are `int`, `unsigned`, `short`, `long`, `long long`, `signed char` and
  `unsigned char` as numbers, and `int8_t` ... `uint64_t`, `size_t`, `ptrdiff_t`, `intptr_t`, `uintptr_t`, `intmax_t`
  and `uintmax_t`. They are kept, with C++'s meanings, for the imported C headers and `extern "C"` declarations and
  blocks (a binding's aliases and C struct mirrors go there too). Elsewhere they are deprecated: `kpp
  --c-type-warnings` warns at each one, naming kpp's type. Open: whether the warning goes on by default, and whether it
  becomes an error.
- **The types are C++'s, distinct.** `char`, `signed char` and `unsigned char` are three types, and `int`, `long` and
  `long long` are three ("The core language", "Types", has the rules). `long` is as wide as the target's C `long`: 32
  bits on Windows, 64 on LP64 targets; kpp has no other name for it, nor for `unsigned long` and `long double`.
- **Plain `char`** is the text character type (a UTF-8 code unit: String's element, literals), which is no C integer
  name and gets no warning. Code that computes with bytes as numbers writes `u8` or `i8`.
- **`bool` stays. `float` and `double`** are C's spellings of `f32` and `f64`, which the converter writes. Open:
  whether they are deprecated as the integers' C names are, or kept as plain synonyms.
- **Not built yet:** `u128` and `i128` (LLVM's `i128`; division and remainder call compiler-rt, through clang's
  lowering only, as on Windows x64 clang passes an i128 argument by pointer). Later: `f16`. Not planned: `bf16` and
  `f128`, storage or soft-float types on every target kpp has.

**What the converter writes.** `uint32_t` is `u32`, `int32_t` `i32`, and so on for each fixed C type; `int` is `i32`,
`unsigned char` `u8`, `unsigned int` and `unsigned` `u32`, `long long` `i64`, `unsigned long long` `u64`, `unsigned
short` `u16`, `short` `i16`; `size_t` is `usize`, `ptrdiff_t`, `intptr_t` and `intmax_t` `i64`, `uintptr_t` and
`uintmax_t` `u64`; `float` is `f32` and `double` `f64`. `long` and `unsigned long` stay: C's long is a type of its own,
so writing `i32` would change the type (an overload, a `long*` for InterlockedIncrement). C's names stay inside
`extern "C"` declarations and blocks, in literals and comments, for plain `char` and `long double`, in the C libraries
(converted by C's rules) and in bindings, which are C interop. The names the converter writes itself and macro
expansions are renamed too: it is a pass over the converted text. Each rename changes no type, so the IR is unchanged.
The standard library writes kpp's names; C's stay in stdlib/clib (the C library's own interface), in `extern "C"`, and
for `long`, `unsigned long` and `long double`.

**Sizes are u64.** Containers' sizes and indices are unsigned, and 64 bits wide on every target, with no switch: one
String and one Vector everywhere, `usize` is `u64`, and C++'s `size_t` maps to `usize` with no type change (section
4's "Container sizes are u64" has the library side). Every desktop, console and phone kpp targets is 64-bit. A
Vector is {pointer, size, capacity}, 24 bytes, a third more than with u32 sizes, and indices stored in data stay
u16 or u32 whatever the containers use; in exchange there is no 4G limit and no narrowing where a `size_t` meets a
size. Measured on a large program against u32 sizes, u64 was no slower: an `i32` index becomes a u32 there and is
zero-extended for each address, which LLVM cannot hoist out of a loop (u32 wraps), where at u64 it is sign-extended
from a counter that cannot wrap, which induction-variable widening removes.

### 14. Text output: arguments in sequence, `Text`, `appendTo` and `<<`

Format strings (`printf`'s `%d`, `format`'s `{}`) are fragile, because a text that is not a literal can contain `%` or
`{}` (`printf(someText)`), and C++ streams are not ideal either. kpp takes the form most languages chose (Pascal's
`writeln`, Python's and Lua's `print`, Go's `fmt.Print`, Nim's `echo`, Abseil's `StrCat`): the pieces as arguments,
one after another, with nothing parsed.

- **Calls:** `print("Hello ", name, " you are ", age, " years old");`. `print(someText)` prints the text as it is,
  always. `println` is `print` with a line end. There is no `printf` in kpp's standard library; C's `printf` exists only
  as the imported C function that C code calls.
- **`Text`, the parameter type:** a function that takes text from its caller declares `void log(Text text)` and is
  called as `log("Hello ", name)`, with no `log(format(...))` and no variadic template per function. A `Text` refers
  to the caller's arguments, like `StringView`: it is valid during the call only, and storing it (a member, a global, a
  return value, a capture that outlives the call) is a compile error. Its interface is `text.appendTo(out)` and
  `toString(text)`; it cannot be iterated, as its pieces can be of any type.
- **`Text` among overloads:** each argument packed into a `Text` ranks as one C's `...` takes, below every standard and
  user-defined conversion, so an overload taking the arguments as they are wins. A `Text` that takes no pieces ranks
  below an overload that matches the same arguments without one: `make(String)` beside `make(String&&, Text)` given
  one String takes `make(String)`, where C++ would call the pair with a `...` taking nothing ambiguous.
- **`appendTo`, the one conversion a type defines:** `void appendTo(String& out) const`. Every other form comes from
  it: `toString(x)` (a new String), `out << x`, `a + b`, `print`, `Text`. There is no second, String-returning method
  to write: one method, so a deep hierarchy is written in O(n) into one buffer, never O(n^2) through intermediate
  strings.
- **`<<` chains appends**, as a serialiser's saving does (`>>` stays the reading direction): `out << left << " = " <<
  right;` calls each piece's `appendTo` on `out` and returns `out`. **`<<` is the only append**: String has no `+=`,
  so `s += 65` cannot be read as a character or as "65"; the converter writes C++'s `std::string +=` as `<<` (`out <<
  char(x)` where C++ appended an integer as a character), and as a call, `std::operator<<(out, x)`, where an
  `operator<<` of the program's takes a string on its left too, which C++'s `+=` never calls. A `<<` chain into a String
  mixed with `&`, `|` or `^` without parentheses is a compile error, since `&` binds looser than `<<`.
- **`a + b` stays** for one-liners: a new String, when one side is a String or StringView and the other has `appendTo`
  (`String s = "x = " + equation;`), or when both sides are C text: string literals, char arrays or char pointers
  (`"names." + kind.str()`, `p + q`), so joining two strings never depends on whether one is C text. The library's
  kppJoinCText makes it, a null pointer stopping at its release_assert; C++ adds no two pointers, so nothing it
  compiles changes meaning, and in a requirement or a substitution (`decltype(a + b)`) two pointers still do not form,
  as in C++. Any other pointer plus a pointer is an error.
- **Built in and in the standard library:** every integer, float, `bool`, `char`, `String` and `StringView` has
  `appendTo`; formatting options are small objects with it, one for every printf specifier and {fmt} field the
  converter meets: `hex(x)`, `hex(x, digits)`, `hexUpper(x)`, `hexUpper(x, digits)`, `octal(x)`, `binary(x)`,
  `binary(x, digits)`, `fixed(x, decimals)`, `significant(x, digits)` (C's `%g`), `scientific(x, digits)` (C's `%e`),
  `withSign(piece)` (C's `%+`), `alignRight(x, width)` and `alignLeft(x, width)` (fill optional; a negative width
  aligns the other way, as printf's), `alignRightColumns(x, width)` and `alignLeftColumns(x, width)` (in display
  columns, as {fmt} counts a field's width), `zeroPadded(x, width)` (the sign first, as C's `%05d`), `address(p)` (16
  uppercase hex digits, as MSVC's `%p`), `pointer(p)` (0x and lowercase digits, as {fmt} writes a pointer),
  `codePoints(text, n)` and `columns(text, n)` (a text's precision, `{:.50s}`, as {fmt} 11 and 12 count it), `join(range,
  separator)` and `utcTime(seconds, pattern)` (`{:%Y-%m-%d %H:%M:%S}`, its pattern checked when compiling). `out << 65` appends the text "65"; a character is
  appended only from a `char`. A float or double prints, by default, the shortest text that reads back to exactly the
  same value (`0.1` is "0.1", `0.1 + 0.2` is "0.30000000000000004"), so nothing is lost; `fixed(x, n)` is for a chosen
  number of decimals. Not built yet: the containers' `appendTo`.
- **One form, the member, for every type:** `x.appendTo(out)` is valid for every built-in type (integers, f32, f64,
  bool, char), written once in the stdlib as the built-in's member, so a template needs no special case for a u32
  against a class. An enum's `appendTo` is provided too and writes its enumerator's name (`Direction::North` is
  "North"; a value that is no enumerator writes `Direction(7)`). There is no free `appendTo` for users: a struct
  imported from a C header or a class of another library is printed field by field or wrapped.
- **No silent fallback:** printing, `<<`, `+` or `Text` with a type that has no `appendTo` is a compile error naming
  the type; a pointer prints only through an explicit `address(p)` or `pointer(p)`, but a char pointer, which is C text
  to its first zero.
- **A pattern known only when the program runs** (a translated text, where the order of the parts changes per
  language, or one a user types) is the one text that is parsed: `formatRuntime(pattern, values...)`
  (stdlib/core/FormatRuntime.kpp, docs/stdlib/text.md "Run-time formats"), {fmt}'s grammar, checked when it runs: a
  pattern that does not fit its values throws FormatError. `format("{}", ...)` (stdlib/core/Format.kpp) takes only a
  compile-time literal pattern, its `{}` counted against the pieces when compiling; `formatTo(out, pieces...)` writes
  the pieces through an output iterator, as std::format_to does.
- **Converted code is kpp too:** the converter rewrites every printf-family and {fmt} call, in C++ and in converted C
  libraries, into `print`/`println`/`toString`/`<<` with the formatting objects for the specifiers; where C++ read a
  value narrower than its type (`%u` of a 64-bit value) it writes the narrowing (`u32(x)`), so the text stays
  identical. So **no format-string checking exists in the language**. C's `...` stays only at the C boundary: calling a
  C variadic function, and a converted library whose own interface is variadic (trio's printf implementation, zlib's
  `gzprintf`, stb's `writef`); such a call is an ordinary variadic call, never format-checked.
- **Later:** `appendTo` may take a general writer (a file, a socket) besides `String`, so that a large save streams
  to its destination; nothing above changes.

**printf as pieces.** A call of a format function with a literal format (ssprintf's) is `toString(pieces)`, a
`printf` statement `print(pieces)`, an `fprintf(stderr, ...)` `print(stderr, pieces)` (the stdlib's print(FILE*,
Text), as C++23's std::print(FILE*, ...)): the format's text between its conversions as literals (raw ones for a raw
format), each conversion its argument as the piece that writes it:
- `%u` is `u32(x)`, the 32 bits printf read; `%lu` is `(unsigned long)(x)`, C's long, 32 bits on Windows and 64 on
  Linux and FreeBSD, and a value that prints the same on the platform as it is, so that glibc's PRIu64, `%lu`, and
  Windows', `%llu`, make one text. No cast where the value already prints the same: a `%u`, `%d` or `%i` whose
  argument's declared type prints the conversion's text as it is (an unsigned type no wider than the conversion's, a
  signed one no wider for `%d`, an unsigned one narrower for `%d`; never char or bool) is the value itself; an `int`
  read by `%u` keeps its `u32(x)`.
- `%s` is the String a `.c_str()` came from, C text the pointer itself (a `.c_str()` or `.what()` call's whatever the
  class), and an unknown type's `(const char*)(x)`, as printf read it. `%5.2f` is `alignRight(fixed(x, 2), 5)`, `%08x`
  `hex(x, 8)`, `%#x` `withPrefix(hex(x))`, `%#010x` `zeroPadded(withPrefix(hex(x)), 10)`, `% d` `withSpace(x)`, `%.4d`
  `minDigits(x, 4)`, `%.8s` `counted(p, 8)`, `%c` `char(x)`, `%lc` `wideChar(x)`, `%p` `address(p)`. A `*` width or
  precision is the argument before the value, any expression, which the piece takes after it: `"%*s", depth * 2, name` is
  `alignRight(name, depth * 2)`. A flag that C ignores for the conversion (`+` of `%u`) writes nothing. In a program with
  trio the ` ` and `#` flags, a precision of an integer or a literal one of text, a `*` one of a number, `%0*d`, `%lc`
  and `+` of an unsigned conversion stay calls of ssprintf, whose text is trio's. `::` goes before a library name that a
  member, local or parameter hides.
- std::to_string, written so or found by a using-declaration or using-directive, is chosen by the overload C++ calls
  for its argument: an integer's is `toString(x)`, a floating value's `toString(fixed(x, 6))` (std::to_string writes C's
  `%f`). For a value whose type the converter does not know it is `toStringAsStd(x)`, a template that picks among those
  by the type the compiler knows: the overrides' where they have one, else the one that the conversion writes into
  `to-string-as-std.kpp`, beside the first file that calls it.
- A program's own format functions (C-variadic, their last named parameter `format`, giving it to vsnprintf) take
  `Text text`, their bodies `toString(text)` where they called vsnprintf, so the text is still written only where the
  C++ wrote it; their calls, in macro expansions too, are pieces (a text-level rewrite of the expansion, each value
  with its type written). A function of such a name and shape whose definition gives its format to no vsnprintf stays
  C-variadic, its calls too, and so does one declared with C's linkage (`extern "C" int printf(const char* format,
  ...);`). A format chosen at run time passes as one piece of a run-time formatting call, or the
  format alone as C text.
- Left as C writes them, each counted in the conversion report: a write into a buffer (`snprintf`, `sprintf`), a
  conversion without a piece (the `'` flag, `#` of a floating conversion, `%E` `%G` `%a`, `%Lf`), and calls inside
  macros whose expansion the rewrite does not see.
- An argument after a text in a call or a construction that stays one is what C++ passes, whatever the callee does with
  it (it may be no printf, and go by its arguments' types). Where a 64-bit conversion of the text (`%zu`, `%lld`) reads
  it, a container's size, an `int` in kpp's library and a size_t in C++, is `usize(x)`, an integer of fewer bits its
  value in 64, `i64(x)` of a signed one, and a value whose type the declarations do not tell (a template parameter's)
  one of the two by the conversion; an integer of 64 bits, a floating value and a pointer stay as they are.

**{fmt} as pieces.** A `fmt::format` call with a literal format, `FMT_STRING(literal)`, `fmt::runtime(literal)` (whose
fields the pieces check when compiling, where {fmt} checks them when it runs) or a macro that is its one argument
(`N_(literal)` of `#define N_(msgid) msgid`), is `toString(pieces)`, a `fmt::print` or `fmt::println` statement
`print(pieces)` or `println(pieces)` (its `FILE*` first where it names one), `fmt::format_to(out, format, values...)`
into an output iterator `std::formatTo(out, pieces...)`, the iterator kept as it is (a copy of a
`std::BackInsertIterator<std::String>` still appends to its string), and `fmt::format_to_n(out, n, format, values...)`
`std::formatToN(out, n, pieces...)`, whose result's `out` and `size` are {fmt}'s. Such a call in a macro's text, a
function-like macro's expansion or an object-like macro written out at its uses, is written so too.
`fmt::to_string(x)` is `toString` of the piece that writes a `{}` field of x. A `fmt::memory_buffer` (and a
`fmt::basic_memory_buffer<char, N>`) is a `std::String`, and `fmt::appender` the `std::BackInsertIterator<std::String>`
that appends to one. The format's text between its fields is literals (`{{` and `}}` one brace; a format of literals
and string macros is the text they join, a raw literal's beside ordinary ones written as an ordinary literal's), each
field its argument as the piece that writes it:
- `{}` and `{N}` read the arguments, each argument where its fields read it, every argument by one at least. Each
  argument is evaluated once, in the pieces' order; an argument read twice is written twice only where its text is a
  name, a member, a literal, a cast or a condition choosing between them; a call whose fields read the arguments out
  of order, or one twice, is written whole once the rewrites inside its arguments are known. A field's `{}` width or
  precision is the argument after the value, as {fmt}'s.
- `{:x}` `{:X}` `{:o}` `{:b}` are `hex`, `hexUpper`, `octal` and `binary`, `{:08X}` `hexUpper(x, 8)`, `{:#x}` `"0x",
  hex(x)`; of a char, and its `{:d}`, they are its number as an unsigned char, as {fmt} writes a char (`{:02X}` of
  '\xC3' `hexUpper(u8(c), 2)`); `{:02}` is `zeroPadded(x, 2)`, `{:4.1f}` `alignRight(fixed(x, 1), 4)`; `{:e}`, `{:g}`
  and a float's `{:.3}` are `scientific` and `significant`, `{:+}` `withSign`, a number's `{:<4}` and `{:>4}`
  `alignLeft` and `alignRight` with the fill, any other value's `alignLeftColumns` and `alignRightColumns`, which count
  display columns as {fmt} counts a field's width (a wide character two, a number's text as many as its bytes); with no
  alignment a number goes right and text left, as in {fmt}. A fill is one code point, as in {fmt}: a char, or the text
  of its bytes that `alignLeftColumns` and `alignRightColumns` take (`{:\xe2\x80\x87>3}`, a figure space, is
  `alignRightColumns(x, 3, "\xe2\x80\x87")`). `fmt::join(range, separator)` is `std::join`, each element
  written as a `{}` field of it (`std::join(modes, ",", [](const auto& x) { return i32(x); })` of enumerations, as {fmt}
  wrote their numbers, where std::join alone writes their names), `fmt::ptr(p)` and the field of a `void*`
  `std::pointer(p)`, a text's precision `std::columns(text, n)` where the program's {fmt} is 12 or later, which counts
  display columns, and `std::codePoints(text, n)` where it is older, which counts code points
  (`kpp --convert-fmt-version N`), and `fmt::gmtime(t)`'s time fields `std::utcTime(t, pattern)`.
- An enumeration's field is its number, `u8(x)` by its underlying type, as a program's formatter of every
  enumeration writes it; a value whose type the converter does not know is `fmtText(x)` where the program has that
  formatter, which the conversion writes in the formatter's place: an enumeration's number, a value of the concept of
  a formatter through a base (below) the fmtText of the number that formatter writes, any other value as it is.
- A program's format functions (a function template whose parameters after a `fmt::format_string` one are forwarding
  references to its own template parameters, the last a pack; a class's member function too, called through its
  object, a pointer or bare in a member function of the class or a derived one) take `std::Text text` in their place
  and are no templates: `fmt::format(format, values...)` in the body is `toString(text)`,
  `fmt::format_to(std::back_inserter(out), format, values...);` and `fmt::format_to(fmt::appender(out), ...);` are
  `out << text;`, and `fmt::format_to(it, format, values...)` of another iterator `std::formatTo(it, text)`. A call
  with a format and no value, of a function overloaded with one that is no template (ErrorMessages::add(std::string)),
  stays as it is: C++ calls that one, with the literal's braces as written, and so does kpp. A call the pieces do not
  write has its format written `fmt::runtime(format)`, a compile error, where the function taking a Text would print
  the format's braces.
- A program's formatters are their types' text: one that writes a member's value through its base formatter (`return
  parent::format(t.base(), ctx);`) gives each class it formats, by a specialization's name or by the concept its
  parameter is constrained by, `void appendTo(std::String &out) const { out << this->base(); }`, and goes. A field of
  such a class whose options are more than its text writes (a presentation type, `0`, a sign, `#`, a precision, a
  width with no alignment) is the member's value, as {fmt}'s base formatter wrote it: `{:x}` of a TileIndex is
  `hex(tile.base())`.
- A program's `format_as` of a class (`std::string_view format_as(StringRef str)`), which {fmt} finds by the namespace
  of the value's class, is that class's text too: `void appendTo(std::String &out) const { out << format_as(*this); }`,
  its value a text or a number but a floating one. A class of its namespace that a public constructor of that class
  takes, not explicit, gets `out << format_as(StringRef(*this))`, as {fmt}'s call converts it, unless it has a
  format_as of its own.
- A format chosen at run time is the library's run-time format, which reads {fmt}'s grammar when the program runs
  (docs/stdlib/text.md, "Run-time formats"): `fmt::format(fmt::runtime(text), values...)` is `std::formatRuntime(text,
  values...)` and `fmt::format_to(out, format, values...)` of a fmt::runtime_format_string `std::formatRuntimeTo(out,
  format, values...)`; `fmt::arg(name, value)` is `std::namedArgument(name, value)`, a fmt::runtime_format_string a
  `std::StringView`, `fmt::runtime(text)` that a parameter of one takes (in every function of the name) `std::StringView(
  text)`, and fmt::format_error `std::FormatError`. Any other `fmt::runtime(text)` stays as it is, an error: a parameter
  of another type would take its braces as text. A format that names a constant of a literal's text (`constexpr const
  char *format_string = "unnamed.{:0>3}";`), which {fmt} read when compiling, is the run-time format too,
  `std::formatRuntime(format_string, values...)`: the library reads the same text when the program runs, and the
  constant stays, read. Each value is the one {fmt} formatted, whatever the fields' options: an
  enumeration's number (`u8(x)`, as the pieces write it: the run-time format refuses an enumeration), the member's value
  of a class whose formatter writes one, and a value of unknown type fmtText(x) where the program has the formatter of
  every enumeration.
- {fmt}'s functions that take their values as one argument read their format when the program runs too, and are the
  run-time format: `fmt::vformat(format, fmt::make_format_args(values...))` is `std::formatRuntime(format, values...)`,
  `fmt::vformat_to(out, format, ...)` `std::formatRuntimeTo(out, format, values...)` and `fmt::vprint(format, ...)`,
  after a stream too, `std::print(std::formatRuntime(format, values...))`. A program's own format functions whose format
  is any text (OpenImageIO's `template<typename Str, typename... Args> std::string format(const Str& fmt, Args&&...
  args)`) pass theirs on so: they stay the templates they are, `values...` the pack, and their calls as written.
- {fmt}'s names are read after a leading `::` too (`::fmt::format`, where a namespace around the call has an `fmt` of its
  own, whose functions are the program's).
- Left as they are, counted in the conversion report: `{:x}` and `{:b}` of a signed value or one of unknown type (a
  negative value prints its bits, where {fmt} wrote `-ff`), a floating `{}` and a fmt::join's floating element (the
  library's shortest text, positional to 1e16, where {fmt} chose the shorter form), options on a fmt::join's field,
  another time field, fmt::localtime (kpp has no time zones), a text's precision where the conversion is not given the
  program's {fmt} version, a format chosen at run time that fmt::print or a program's format function takes, and a
  vformat, vformat_to or vprint whose values are made elsewhere (a parameter of type fmt::format_args) or that takes a
  locale.

**How a Text is built.**
- **What a Text is:** stdlib/core/Text.kpp, which the compiler builds directly as it does InitializerList: a pointer to
  the pieces and their count, each piece the address of its argument and the function that appends it. The called
  function is compiled once; each piece type has one small appending function (`appendMemberPiece<T>`,
  `appendFreePiece<T>`, `appendCTextPiece`).
- **Which arguments:** a parameter of type `Text` is the last one. It takes every argument from its position on, zero
  or more, in order, evaluated left to right. A single argument that is already a Text passes through. Calls, member
  calls, calls through a lambda or a function pointer, constructors (`Problem("bad ", point)`, `throw`, a variable's
  `(...)`, `new`, a member's initializer), a brace list constructing a class (a variable's `{...}` and `= {...}`,
  `T{...}`, `new T{...}`, a member's or base's `{...}`, `return {...}`) and an operator's right operand (`out << a`)
  pack.
- **Lifetime:** the arguments live to the end of the caller's full expression, as a reference parameter's temporaries
  do.
- **The type's conversion (an error naming the type otherwise):**
  - a class: its own or a base's `void appendTo(String& out) const` (a class converting to something printable has no
    appendTo of its own);
  - a built-in type: its `appendTo`, which `x.appendTo(out)` calls as for a class, in a template too (`t.appendTo(out)`
    with T = u32). The standard library writes it as a free `void appendTo(T value, String& out)` per built-in type in
    stdlib/core/Text.kpp, and the checker rewrites the member call on a built-in into a call of the library's function
    taking exactly T, so no promotion makes a u8 print through the i32's. An enumeration gets its enumerator's name the
    same way, or `Direction(7)` for a value that is no enumerator (through the compiler's intrinsics kppEnumeratorName
    and kppEnumTypeName); one with its own appendTo method uses it;
  - a free `appendTo` the program writes is an error, as it would never be called;
  - a string literal or an array of chars: C text, to its first zero. A literal's prefix or an array's element says
    which text: `"..."` and `u8"..."` UTF-8 as written, `L"..."` and wchar_t the target's wide text (UTF-16 on Windows,
    UTF-32 elsewhere), `u"..."` and char16_t UTF-16, `U"..."` and char32_t UTF-32 on every target, each written as
    UTF-8; in UTF-16 and UTF-32 text a surrogate pair is its code point and a unit with no UTF-8 form (a lone
    surrogate, a value past U+10FFFF) U+FFFD;
  - a char pointer (`const char*`, `char*`): C text, to its first zero, as C++'s `out << p`. A null one stops at a
    release_assert, in every build;
  - a wchar_t, char16_t or char32_t pointer (`const wchar_t*`, `const char16_t*`): that text, to its first zero,
    written as UTF-8 as its array's. A null one stops as a char pointer's;
  - any other pointer is no piece (the error points to `address(p)`). Its error is the call's only one.
- **Compile errors (the lifetime rule):**
  - a Text anywhere but a parameter or a local initialized from a Text;
  - a data member, a global or static, a function's result, a pointer to one, `new`;
  - a class template argument (`Vector<Text>`);
  - a lambda capturing a Text (or such a lambda) given to another type (a `Function`, a class parameter, an
    assignment). As its own type it may be called, kept in a local and passed to a function template;
  - a Text not last, defaulted, or a parameter of an `extern "C"` function.
  - Errors inside the library's code are reported at the program's line that asked for it.
- **Text in `+` and `<<`:** a string literal plus or minus an integer is C++'s pointer arithmetic, never text, so it is
  an error (`&"abc"[n]` writes the pointer). A literal plus C text is text (above); a literal plus another pointer is
  an error, and so is a literal minus a pointer. A `<<` chain into a String mixed with `&`, `|` or `^` without
  parentheses (`out << flags & mask`, which is `(out << flags) & mask`) is an error.
- **`format` with a literal format:** through C++20 `consteval`, which kpp enforces. A call of a consteval function
  outside another consteval function, including an implicit consteval converting constructor, is evaluated where it
  is written. One that is no constant (a run-time argument, a throw) is an error naming the function. The library's
  `consteval implicit FormatString(const char*)` makes `format(runtimeText, x)` an error, and its constructor rejects a
  malformed pattern.
- **Pieces against the format:** a parameter whose class has `consteval void checkPieces(ContainerSize pieces) const`,
  right before a Text parameter, is checked at every call: checkPieces runs at compile time on the argument's constant
  value with the call's piece count (a pack expansion counts its elements, per instantiation), and a throw is an error
  at the call naming the class, the count and the message. So `format("{} {}", a)` never compiles. An argument that is
  no constant there (a FormatString parameter passed on to format) is not checked again: the call that built it was.
  This keeps format no template, where C++'s `format_string<Args...>` makes every format call a template instance. A
  consteval conversion to a deduced function template's parameter (`CountedFormat<sizeof...(A)>`) is evaluated for the
  call's deduced arguments.

### 15. Visibility: who sees a name

Every name has one audience, the code that may name it, and `private(AUDIENCE)` before its declaration says which one.
With nothing written a name is the program's (a scoped library's name its users', as `zlib::name`, section 16), and a
class's member is its class's, as in C++. Bare `private` is the narrowest audience of its place: the file's at namespace
scope, the class's on a class's label. So each audience beside these is one more word, and code written without it
means the same.

| Audience | Written | Who may name it | |
|---|---|---|---|
| program | nothing | every file; a scoped library's users as `zlib::name` | built |
| library | `private(library)` | every file of the declaring library, its tests included; in the program, the program's files | built (below) |
| package | `private(package)` | the files of the declaring file's directory and of its subdirectories (its package and their packages, "Code packages") | built (below) |
| namespace | `private(namespace)`, in a named namespace's block | code in that namespace and in the namespaces inside it, in any file | not built yet |
| file | `private`, or `private(file)` | the declaring file's code | built (below) |
| class | `private:`, or `private(class):` | the class's members and friends; with an audience on the label, `private(package):`, that audience's code too | built (C++), the label's audience (below) |
| derived classes | `protected:` | the class and the classes deriving from it | built (C++) |
| functions or classes | `private(Inserter::update, Belt)` | those functions' bodies (every overload of a name) and those classes' members; on a class's label, the class too | built (below) |

- An audience stands on a declaration that declares names or brings them in (a using-declaration, a using-directive),
  and in a class on an access label (`private(package):`). A declaration has one audience, and every declaration of one
  entity states the same one: `private` and `private(file)` are one audience.
- Outside a class, a name is hidden from code outside its audience: it is not found there, and it clashes with nothing
  there. When nothing else is found, the error names the nearest hidden declaration ("'helper' is private to PATH"), for
  `ns::helper`, argument-dependent lookup and what a using-declaration names (`using ::helper;`) too. Within one
  namespace, two declarations of a name clash only where their audiences overlap. Along file, package, its parent
  packages, library and program, the narrower one hides the wider one within its own audience, and functions join as the
  file's do (below): the narrower function is a candidate beside the wider ones and hides the one of its parameters. The
  namespace and function-list audiences hide nothing: an overlap with one is the clash error.
- An audience hides a name, not its entity: a global function may take or return a type of a narrower audience, and a
  global class may derive from one. A template is made once for the program, and its body sees what its definition's
  place sees.
- Inside a class, C++'s access stays: a member is found by lookup and overload resolution first, then refused where the
  code may not name it. An audience on a label makes the members below it visible to the class and to that audience; a
  member is never hidden from its own class. A struct is all public: a `private(...)` label in it is the struct rule's
  error, as `private:` is ("struct and class").
- `friend` stays as C++ has it, for converted code; kpp code says the same with a function-list audience on the members
  the friend needs (`private(Belt):`), member by member. Open: whether `friend` in kpp code becomes a warning.
- In the IR a symbol narrower than the program carries its place: the file's tag (below), the package's path, the
  library's name, the declaring file's tag with its list's for a list of functions and classes. The compile server
  rebuilds in full when an audience is added, removed or changed.

The whole syntax is read; an audience not built yet is an error that names what to write instead:
- `private(file)` is `private`, and `private(class):` is `private:`.
- `private(namespace)` is "private(namespace) is not built yet: write private for a name of its file, or nothing for
  the program's"; an operator or a using-directive of a package, a library or a list is "an operator of a package or a
  library is not built yet: write private for an operator of its file, or nothing for the program's" ("an operator of
  a list of functions and classes ...", "a using-directive of a package or a library ...").
- An unknown audience is an error ("private's audience is file, package, library, namespace, class (on a class's
  label) or a list of functions and classes"), and so are several ("a declaration has one audience"),
  `private(class)` before a namespace's declaration, `private(namespace)` in the global namespace ("the global
  namespace is the program's") or on a class's label, an audience on a base ("a base is public, protected or
  private"), and an audience before a class's member or a local, as bare `private` there is (below).

Not built yet, in this order, each a change of its own:
1. The namespace audience.
2. A package's, a library's and a list's operators and using-directives, as the file's are.
3. The converter writes a C library's names outside its interface headers (interface.txt) `private(library)`, so the
   language refuses a user's use of them, which only the converter knows of now.

**Audiences on a class's label: `private(file):`, `private(package):`, `private(library):`, `private(Belt, Crane::lift):`.**

- The members below such a label are private, and the code of that audience may name them beside the class's own code
  and its friends': for `private(file):` the code of the file the class is written in, for `private(package):` that of
  the files of that file's package and of the packages under it, for `private(library):` that of its library's files
  (the program's files, for a class of the program), for a list that of the functions and classes it names (below).
  Code is where it is written: a function's body, a member's, a lambda's, a global's initializer, in any class or none;
  a template's body where the template is written, in each of its instances, whichever file's code makes them. A derived
  class's members are no audience of their own: they name such a member where their file, or a list, is of the audience,
  as any code does.
- Naming one outside its class, its friends and its audience is an error that names the audience: "Inserter::lift is
  private to its class and to package src/entity, named in the function crate" ("to src/entity/Inserter.kpp", "to
  library zlib", "to the program's files", "to Belt and Crane::lift"). Lookup and overload resolution are C++'s: the
  member is found and chosen first, and refused after.
- A class's implicit or defaulted copy, move and default constructor and assignment call a base's or a member's private
  one under such a label where the class is written in the audience, as they call one of a class that declares them its
  friend: a class of the file holds a member whose copy constructor is under `private(file):`, and is copied. A trait
  asks from outside every class and audience, as C++'s asks from a context unrelated to the class ([meta.unary.prop]
  9): `std::isCopyConstructible` of the member's class is false.
- A using-declaration under such a label makes what it names visible to that audience. The unused private field's error
  passes over a data member under such a label, as over the members of a class with friends: its audience's code, in
  any of its files, may name it.
- `kpp query members` shows each member's access with its audience (`private(package) i32 lift = 4`).
  `--access-warnings` writes each use an audience allows as a note ("..., which that audience allows"), and counts them
  beside the uses friends allow.
- The compile server builds from scratch when a label's audience changes, as when its access changes.

**The package and library audiences: `private(package)` and `private(library)` at namespace scope.**

- A file's package is its directory under the source root it was found in (a file given alone: its directory), the
  root itself the top-level one ("Code packages"); two roots are two packages, also when one's directory is under the
  other's. A package's audience is its files and those of the packages under it. A file's library is the library root
  it was found in, the standard library for its files, and the program for the program's files, the program's own
  roots and all its packages: so `private(library)` in the program's files says a name its libraries do not see.
- The rules of the file audience below hold for them, at their level: such a name is declared in its namespace, seen
  bare, as `geometry::name` and `::name` and by argument-dependent lookup in its audience's files alone, where it hides
  the wider names of its spelling, and naming it elsewhere is "'helper' is private to package src/entity" ("to library
  zlib", "to the program's files"). Lookup asks, from a file, its private names, then its package's, its parent
  packages', its library's, then the namespace's; a package under another hides the other's name in turn. A
  scoped library's name is not found as `zlib::name` by its users either.
- Functions join along the chain: a call in a package's files has the package's functions, its parent packages' and
  its library's beside the program's of the name, and those that a using-directive finds there, each hiding the wider
  one of its parameters, and so has a function pointer that the name is given to; a call that the narrower function
  takes and a wider one takes better is the file's error, naming both ("takes the package's private(package)
  int32(const Base&) ..., and the global int32(const Derived&) ... better").
- A package's or a library's name is one entity in all its files: two of its files that define it are the clash
  error, as for the program's names, and its declarations state one audience ("'limit' is declared private(package)
  here and without private at PATH:LINE: in the files of its audience a name has one audience, which the other
  declaration's would hide or be hidden by: write the same private(...) on each declaration, or rename one").
- A specialization, unmarked, of a package's or a library's template, written in a file of its audience that sees no
  narrower template of the name, is the template's: one in a package under the template's package is an error ("'Traits'
  is a template of package src/entity: a specialization of it is written in that package's files, not in a package
  under it").
- In the IR a package's names carry its path (`src/entity@package::helper`) and a library's its name
  (`zlib@library::helper`, `program@library::helper`), so two packages' or libraries' functions, globals, classes,
  vtables and template instances of one name stay apart. `kpp query` shows the declaration with its audience.
- The compile server rebuilds in full when a package's or a library's function is added or removed, or a declaration's
  audience changes; body edits stay incremental.

**The audience of functions and classes: `private(Inserter::update, Belt)`, at namespace scope and on a class's label.**

- The list names functions and classes: a function's name is all its overloads, `Vec::Vec` a class's constructors,
  `Vec::~Vec` its destructor, `Vec::operator==` an operator, a template's name, without arguments, all its instances
  and specializations. A name is looked up where the list is written (on a label, in the class), as the code of that
  file finds it, whatever the order; a using-declaration's is what it names. One that is none is an error at the name:
  "private's list of functions and classes names 'reach', which is not declared", "which is no function and no class",
  "an alias: write the class it stands for", "which is private to PATH", "which Vec has from its base: write
  'Base::name'", "and Vec declares no constructor". A label's are errors of its class: none in code that a
  configuration leaves out. A name that a false `when` drops is nobody in that configuration (section 19).
- The audience is the code written in a listed function or class, wherever it is written, as a C++ friend's: a
  function's declaration and its definition, with its parameters' types, constraints and default arguments, a
  constructor's initializers, its lambdas and local classes; a class's bases and members, its nested classes, its
  members defined out of it and its static members' initializers, its specializations and deduction guides, the friend
  functions defined in it; and every instance of a listed template. It goes no further: what a listed function calls,
  a class derived from a listed one, and a listed class's friends are not of it.
- What is private to a list may name what else is private to that list, as the same code alone uses both:
  `private(Belt) void advance(State& state) {...}` beside `private(Belt) struct State {...};`. So may it what is
  private to other lists that each of its own list's functions and classes may name, `private(Belt, Crane) struct
  State {...};`. Not what one of them may not: `private(Belt, Crane) void reset(State& state)` of Belt's State is an
  error, as Crane does not see State. A member under a label `private(Belt):` is open to the same code. A declaration
  sees its own name too: a function that calls itself, a class in its members, a variable whose declaration defines
  its class.
- A name private to a list hides no other name of its namespace, and none hides it: the list's code finds it beside
  the others of its spelling, and functions so named are one overload set. So another declaration of the name that
  some of that code sees is an error, but for a function of other parameters: "'limit' is declared private(Belt,
  Crane) here and private(Belt) at PATH:LINE, and some code sees both, as a list of functions and classes hides no
  name: rename one of them, or write the same private(...) on each declaration of one entity". Two lists with no code
  in common may each have the name, in one file too. The declarations of one entity state the same names, in any
  order.
- To other code the name is "'limit' is private to Inserter::update and Belt" ("'game::limit' is private to ..."), and
  a member under a label "Account::balance is private to its class and to Belt::drop and Crane, named in Belt::take".
  Argument-dependent lookup finds a function private to a list for the list's code, and for any code where a class or
  an enumeration of the arguments is private to the same list: a `std::HashMap<Key, i32>` that Belt declares hashes
  `private(Belt) struct Key` by `private(Belt) usize hashOf(const Key& key)`.
- An unmarked specialization, explicit instantiation or deduction guide of a list's template is the template's in the
  list's file. In another file it is an error: "'Traits' is private to Belt (a specialization names its template)".
- In the IR such a name carries its file's tag with the list's (`belt.kpp@<its file's tag>_<its list's tag>::limit`),
  so two lists' functions of one name and parameters in one file stay apart.
- The compile server rebuilds in full when a list changes, when a function or class that it names is added or taken
  out, and when a function private to a list is; body edits stay incremental.

**The file audience: `private` at namespace scope.**

A top-level declaration marked `private` (`private const i32 COPY = 1;`, `private void helper() {...}`, a private type
or variable), or one in a named namespace's block (`namespace geometry { private i32 helper(); }`), is visible only in
the file that declares it:
- inside its file it hides a global name of the same spelling, but for the file's calls a private function is a
  candidate beside the global functions of its name (below); two files' `private` names never clash; naming it from
  another file is a compile error ("helper is private to zlib/inflate.kpp");
- everything not marked stays global and order-independent.

Code ported from C and C++ marks its internal helpers with file-level `static` and anonymous namespaces, and C
libraries reuse such names across files freely, so the converter maps them to `private` instead of renaming them one
by one, again at every upstream update.

- `private` goes before the whole declaration (`private template<typename T> struct Box {...};`) and applies to every
  name it declares: a function, a variable or constant, a class, an enum, an alias, a template. A private
  using-declaration (`private using Tracking::Marker;`) declares its name in its file as what it names, which is never
  itself (`private using ::count;` names the global count); the functions it names are the file's candidates beside the
  global functions of their name, as its private functions are. A private using-directive (`private using namespace
  Sky;`) finds its namespace's names for its file's code alone, as a using-directive written there finds them for the
  whole program: at the level of the namespace around both, beside that level's names (a type both declare is
  ambiguous, the functions of a name are one overload set). A
  using-directive's namespace is looked up among namespaces alone, no variable, member or type of its name hiding it,
  and through the other using-directives that reach it, written before it or after it at namespace scope (`using
  namespace lib;` and `using namespace units;` for lib::units); one that names no namespace is an error ("'units' is
  not declared", "a using-directive names a namespace, and 'Board' is none"), but for one of C++'s namespaces of the
  library's literal operators (`using namespace std::string_literals;`), which has nothing to bring in. A
  member defined out of line (`i32 Packer::add(i32)`) is its class's. Attributes may stand before it as well as after it, as C++ writes
  them before `static` (`[[noreturn]] private void fail(i32 code)`), and are the declaration's either way. So may
  they before `extern "C"` and the one declaration it gives C's linkage, which C++ refuses: they are that
  declaration's. Before `extern "C" { ... }` they are an error, no declaration's.
- In a named namespace's block, a private declaration declares a name of that namespace its file alone sees:
  `geometry::helper` anywhere in the file, `helper` in the file's blocks of the namespace and of the namespaces in it,
  and where the file's using-directive nominates the namespace (`using namespace geometry;`). One in a named inline
  namespace is the enclosing namespace's too, as the inline namespace's other names are. Everything said here of the
  file's top-level private names holds for them, in their namespace, but an operator: a private operator is a top-level
  declaration ("a private operator is a file's top-level declaration, not a namespace's"). `private` in an unnamed
  namespace or a test suite is an error ("private is for the declarations of a file's top level and of its named
  namespaces' blocks"), and so is a private namespace, import or `extern "C"` declaration.
- A declaration at namespace scope is never `static`: `private` says a name of its file. At the top level the word is
  "a top-level declaration is not static: write private for a name of its file (design.md 15), or nothing for a
  global one", in a namespace "a namespace's declaration is not static: write private for a name of its file
  (design.md 15), or nothing for a global one", in an unnamed namespace "an unnamed namespace's declaration is not
  static: its names are the namespace's around it, write nothing (or private outside the unnamed namespace for a name
  of its file, design.md 15)", in a test suite "a suite's declaration is not static: its names are its
  own already, seen by its tests (design.md 8.7), write nothing", and with C linkage "a declaration of C linkage is
  not static: C's names are the program's (write nothing, or private outside extern "C" for a name of its file)", each
  at the word, also after a template header, attributes or a `when`'s condition, and once for a declaration in a
  declaration-scope `if constexpr` or `extern "C"` block. A class's static members and a function's static locals are
  C++'s.
- `private` stands on a declaration that declares a name. On one that declares none it is an error ("private is for a
  declaration that declares a name, and a specialization declares none: it is its template's, seen wherever the
  template is"): an explicit or partial specialization, an explicit instantiation, a deduction guide (it guides its
  class template wherever the template is named), a definition out of its class's or namespace's block (`i32
  Packer::add(i32)`, `i32 geometry::area(i32, i32)`: it is what its declaration there says), a `static_assert`, a
  test, a suite and `main`. A specialization, an explicit instantiation or a deduction guide of a template its file
  declares private, at the top level or in a block of the same namespace, is private as its template is, written
  without the word: `template <> struct Traits<f64> {...}` beside `private template <typename T> struct Traits;`, as
  the converter writes those of a C++ source file's anonymous namespace. In another file it names no template, an
  error in any namespace: "'Traits' is private to PATH (a specialization names its template)". Before a class's member
  the word is an error that names the label (`private:`), before a friend declaration one that says a friend is no
  member, and before an enumerator one that says it is its enumeration's.
- Every declaration of one entity says `private` alike: a file's declarations of one function (the same parameters),
  class, enumeration or variable, in one namespace, one with `private` and one without, are an error ("'measure' is
  declared private here and without private at PATH:LINE"), as C++ refuses `int f(); static int f() {...}`. A private
  function of other parameters beside a global one is another function, which overloads it (below).
- A file's private names are a scope of their own, and those it declares in a namespace one for each namespace. A lookup
  made for the file (from its functions, its global classes' bases and members, its namespaces' functions, and `::name`)
  finds them before the global scope, so they hide a global or standard-library name of the same spelling there, and
  those of a namespace before the namespace's names (also `geometry::name`). A name is looked up for the file it is
  written in, whichever file's code asks: a type, a constant's value, a default argument, a template's body mean the same
  in every file that uses them, also in one that declares a private name of the spelling. So a global class whose base is
  private to its file (a private class, or what a private using-declaration names) has that base's members wherever it is
  used, and a global template whose body calls its file's private helper calls that helper wherever it is instantiated.
- What a file defines out of its class or namespace is that file's code (a member defined out of line in another file than
  its class's, `template <> struct std::Hash<Item>`, `i32 geometry::area(Box box)`): its signature, its body and a static
  member's initializer see the private names of the file they are written in, not those of the class's file, at run time
  and where a constant expression runs them.
- Two private declarations of one name in one file (in one namespace) are the usual clash ("top-level names are
  global"); two files' never meet. Naming another file's private name is "'helper' is private to PATH"
  ("'geometry::helper' is private to PATH").
- A private function is a candidate of its file's calls (`helper(x)`, `::helper(x)`; in a namespace also
  `geometry::helper(x)` and a call that finds it through an argument's namespace) beside the global functions of its
  name (the namespace's) and those that a using-directive finds there, less one of its parameters, which it hides: the
  whole function overloading decides, not the name alone, as C++ overloads a source file's static function with the
  functions its headers declare. The private function is called where it takes the call best, a global one where the
  private one does not take it, and a call the private one takes and a global one takes better is an error ("the call
  of kind with (const Derived&) takes this file's private int32(const Base&) ..., and the global int32(const Derived&)
  ... better: rename the private function, or convert the arguments to its parameters"): C++ calls that global
  function only where the source file includes its declaration, which kpp, seeing every file's global names, cannot
  tell, so neither is called silently. Of a private and a global function that one file declares, the better is
  called, as of any two. A private and a global function that take a call equally well are ambiguous, as any two.
- A function pointer, a reference to a function or a constant template parameter that the name is given to takes the
  one of its type among the same functions: `i32 (*p)(i32) = helper;` is the global `i32 helper(i32)` beside a
  `private i32 helper(f64)`. Where a private function template's instance has the type and another file's global
  function too, it is an error, as such a call is ("`helper` names several functions (...), more than one of them a
  int32(int32) ...: rename the private one"). Where nothing gives a type (`auto p = &helper;`), the private function
  hides the global ones.
- A private function template hides a global one of its template parameters, its parameters and its constraints, so a
  specialization in the file is of the private one. A private function that its file declares and never defines stays its
  file's: a use of it is an error ("plain is used, but no definition of it was found"), never a call of another file's
  function of its parameters.
- A using-declaration names the functions a call written in its place has: `using ::helper;` in a block or a namespace of
  a file with a private helper names that one beside the global ones, and so does a package's `private(package) using
  lib::helper;` beside a private helper of one of its files. A call that finds them through it has the same error where
  the private one takes it and a global one takes it better, in another file too ("takes another file's private ...").
  Outside that file the using-declaration's name is of its own audience: `geometry::helper` of `namespace geometry { using
  ::helper; }` is the program's, whatever the audience of what it names.
- A private operator function (`private bool operator==(const Item&, i32)`) is a candidate for its file's operators
  only, wherever in the file they are written (a top-level function, a namespace's, a member defined there out of its
  class's file, a global's initializer, a constant expression), beside the global ones, as C++ overloads a source
  file's static operator with those its headers declare. Another file's is no candidate, unless the operand is a class
  or enum private to that file too, as a function's argument-dependent lookup has it: a library template's instance
  sorts a private class by its file's private operator<. An operator that a private using-declaration or using-directive
  brings in (`private using units::operator+;`) is no operator of the file's: it is found where the lookup from the code
  gets that far.
  - An instance made in a file does not see that file's private operator for a global class, where C++ finds a source
    file's static operator from a point of instantiation in its translation unit ([temp.dep.candidate]): the instance
    is one for the program, made from its template's file, and its call is an error ("no operator< between const Shown
    and const Shown"). Such code passes the comparison instead, a lambda written in the file, which sees its operators.
  - A private operator whose operands such an instance takes without it is an error at its declaration: by a global or
    member operator (one of its parameters, which it would hide in its file, one of others that takes them, an
    operator<=> a relation is rewritten to), a struct's implicit == (31), a typed union's comparison (8.5), an
    enumeration's, an explicit type's (33) or a conversion's built-in operator. The instance (std::find, std::sort,
    check(a == b)) would call that one and the file's own code this one. It is asked as the instance asks, from the
    global scope with the file's private names out of sight; an operand of a type private to the file brings them
    back, and what is found is then the file's own. A private operator template is an error unless an operand is of a
    type private to its file: what an instance takes without it is known for its instances alone.
- In the IR a private entity's symbols and types carry its file (`inflate.kpp@<its file's tag>::helper`,
  `area.kpp@<its file's tag>::geometry::helper`), so two files' private functions, globals, classes, vtables and
  template instances of one name stay apart. The tag is the one that names the file's lambdas, a hash of its path under
  its root, unique in the program, the same in every checkout. A message, a report and what the program
  itself prints (`caller.function_name()`, a switch's "invalid value in switch on Color") name the entity as code
  writes it, `geometry::helper`.
- The compile server rebuilds in full when a function made private or global is added or removed (the private scope
  comes from a whole index); body edits in a file with private names stay incremental.

**What the converter writes.**
- A `.c` file's top-level `static` functions and variables are `private` (the `static` goes, also one a keyword macro
  writes: `FORCE_INLINE_TEMPLATE` is `private inline`); so are the types it defines that no header of its library
  spells, its anonymous enums, and its functions whose declarations name such a type. A C header given alone (a
  header-only library's implementation): its statics; its types stay global, since they may be its C interface's.
- No forward declaration of what the program defines, where the file sees the definition: a type's or a function's, one
  that a macro's expansion writes (`struct NAME` at the end of a macro that defines functions, for the `;` after its
  use), and one of what a macro's expansion defines. Of those last, a function's stays in C++, where the macro may
  define another overload, and where it says that the function does not return, which the definition may not say. A
  type that no file defines keeps one declaration, which is the opaque type.
- A header's own names stay global: `private` would keep them from the files that include it. A renaming list
  (private-names.txt) stays for those that would clash, renamed with their file's name.
- A source file's alias at namespace scope whose name another file declares as an alias too (each of two files'
  `typedef struct MemHead {...} MemHead;`), or a C++ source file's whose name another file declares as a class or an
  enumeration at a namespace's scope (`using LaplacianSystem = BLaplacianSystem;` beside a header's `struct
  LaplacianSystem`; not an alias of a class of its file of that name), gets its file's name after it
  (`MemHeadOfmallocn_guarded_impl`), wherever the file names it: in its code, bare or behind its namespace's name
  (`debugging::MemHead`, an alias's or a using-directive's namespace too), and in the text its macros write there.
- C++: a source file's class or enumeration at a namespace's scope that another source file defines too, of its name in
  its namespace (an inline namespace's names are its enclosing one's), and that no header declares, is `private`: C++
  keeps each in its translation unit, and kpp's one scope would make the name ambiguous in both files. One a typedef
  declares goes with its alias, renamed.
- The conversion reads the code of each source file by the file's own declarations, as C++ and C compile it, wherever what
  it writes depends on what a name means: a std::to_string or a printf by the type of `item.amount`, a cast, the class
  that a body goes into. So each file has for itself, whatever another one declares under the name: what it declares
  `static` or in an unnamed namespace, its constants, its aliases, its using-declarations and using-directives, and the
  classes, enumerations, functions and variables that no other file declares. What another file may mean is every
  file's: what stands before an #include of a file that spells its name; what a source file has that another one
  includes; an operator; and a name that another file declares and does not define, as a header does, or that it may
  declare (a class's `friend`, `struct Item* next` without a declaration of Item, an `extern` in a block, an argument of
  a macro at a namespace's scope).
- A `.c` file's static that the headers it includes name only as a struct's member or a parameter is its file's,
  `private`, as any other; one a header names otherwise stays the program's.
- C's scopes that kpp has not. The enumerators of an enumeration defined in a struct or a union are the file scope's
  in C, the class's in kpp: a use outside the class is written qualified by it, `connectdata::TRNSPRT_TCP`, by its
  typedef's name for an unnamed struct; one in a class inside another stays as it is, an error where it is used. A
  struct, union or enum tag that a variable or a function of the library names too (C keeps tags apart, kpp has one
  name for both) is written with its keyword after it, `struct Curl_ssl_struct` beside the variable `Curl_ssl`,
  wherever the keyword names it.
- A `.c` file's own object-like macro that is a number the same at every use is a `private const auto` of its file,
  its uses its name: defined once (not #undef'd), at file scope, its body (the header macros it names written out, as
  the preprocessor rescans) a literal, a negative one or parenthesized as a whole, holding a number, no string and no
  name but its file's other such constants and type words (`sizeof(int)`). The rest stay written out at their uses:
  `#define SIZE 1024*1024` (`x / SIZE` would change), strings (sizeof), bodies naming a variable (the use's local in
  C), macros defined twice, and every header's macro (each library's interface: its home is the library's scope,
  section 16).
- C++: clang's nullability qualifiers (`_Nonnull`, `_Nullable`, `_Nullable_result`, `_Null_unspecified`) go, as kpp
  has none and they change no code; so a macro of one (Vulkan Memory Allocator's `#define VMA_NULLABLE _Nullable` under
  clang) is a macro of nothing, which goes at its uses.
- C++: an object-like macro whose text is an operation, an operator between two operands outside any brackets (`#define
  SUM 1 + 2`, `1u << 1`, `a ? b : c`), is written out at its uses, as the preprocessor writes it, so that the operators
  around a use take its operands apart (`SUM * 3` is 7, `~FLAG` of `1u << 1` is `~1u << 1`); so is one whose text names
  such a macro, with that macro's text in it. A sign or another prefix operator before an operand (`-1`, `~0u`), a
  type's `*` or `&` (`Node *`), a template's angle brackets (`Limits<int>::value`) and a parenthesized operation are no
  operation: such a macro is a constant as any other, also one whose parentheses hold a choice (`(a < b ? a : b)`). One
  whose text is a value of type void (`((void)0)`, `static_cast<void>(0)`), which no constant holds, is written out too,
  and so is one that the conversion makes no constant of: a comparison (`(LEVEL == 3)`), a remainder (`(17 % 5)`), a
  choice between strings, an element or a cast of a literal (`("abc"[1])`, `((const char*)"abc")`).
- C++: an object-like macro that #if lines alone name, a condition by its look (`#define HAS_MSVC (_MSC_VER > 1900)`,
  `(defined(X) && X)`) or a value that an #if line asks for, whose text names `defined` or what no code of the program
  has (`__GNUC__`), in its own words or another macro's, is no constant, which would name what nothing declares: the
  conversion has read the #if lines.
- An object-like macro whose text is case labels (`#define ANY_STRUCT_CASE case CURVE: case BAND: case PROFILE`, used as
  `ANY_STRUCT_CASE: {` among a switch's labels) is written out at its uses, in C++ and in C: where a use is a label, its
  labels side by side are one label listing their values (`case CURVE, BAND, PROFILE:`), as a switch's own are, and a
  label beside them that shares their statements gets `fallthrough;`. Left as a label of its name, no case would jump
  to it: its values would run the switch's default, or nothing. So is one whose text goes on from a label (`#define
  TOKENS Ampersand: case Not: case Colon`, used as `case TOKENS:`): `case Ampersand, Not, Colon:`.
- C++: a macro that one of its definitions at least gives statements (`#define CHECK_TYPE static const Policy& checked
  = *(T*)1; (void)checked;`, nothing in another build), a statement's head (`#define IF_GPU if (onGpu)`, `if
  constexpr`, or a function-like one's `if constexpr ((mask & (FEATURE_##f)) != 0U)`) or initializer items that carry
  their own comma (`#define LEFT {1, "left"},`) is written out in code where C++ reads it so, with the text the build
  gives it there: at a statement's start, a head before the statement it heads, items after an initializer's `{` or an
  item's `,`. Its name alone there would be read as an expression or a declaration, and the code after it with it. A
  function-like head's text keeps the macros it names (`FEATURE_EMISSION` stays a constant), and a use whose text closes
  a brace that no use before it opened stays as written.
- C++: an object-like macro that the lines of its file which the configuration keeps define with more than one text, one
  of them outside a function's body (`#define SORT_FUNC sort_ints`, `#undef SORT_FUNC`,
  `#define SORT_FUNC sort_ints_reversed`), is written out at each use with the text of the definition that holds there,
  as the preprocessor writes it, a declaration's name too (`static int SORT_FUNC(int x)` defines sort_ints), and so are
  its includers' uses of the text it leaves them: a constant of each text would be another declaration of the name, and
  a function's own would hide the redefinition from the code after the function. A name the file #undefs before it first
  defines it has its includes' text before that, outside any function's body (a header's `#define LIMIT 4`, which a
  function's `#undef LIMIT` and `#define LIMIT 8` replace for the code after it). A macro whose text names such a macro
  (`#define TOTAL (LIMIT * 2)`, `#define HEADING "title " TITLE`) is written out at its uses too, that name kept in its
  text, so that each use has the text of that macro which holds there: a constant, or literals joined where it is
  defined, would have one of them at every use. Texts each in a function's body of its own are that function's
  constants; one whose other definitions are in #if groups the configuration drops is a constant as any other.
- C++ and C: a macro that the files of the program give each other with more than one text is, at each use, the one
  whose line C++ read last there: a header's `#undef CHECK` and `#define CHECK(x) ...` after the header that defines it
  first, a header's `#ifndef LIMIT` read with the LIMIT of the file before it, a file's `#undef` of a macro that a
  header included after it defines again, and the macros that a file defines for the headers that it includes next and
  #undefs after them (a library's helper macros, toml++'s `#undef TOML_NODISCARD` in its last header), which its headers
  read there. The conversion reads each translation unit in the order of its #include lines, a header with a guard or
  `#pragma once` the first time alone, and converts a file whose own lines do not say what such a name is at a use as if
  the #define or the #undef stood in it: after the #include that changes the macro, or at the file's start where its
  includer's line does. The macro is written out at its uses in every file, through other macros' texts (`#define TOTAL
  (LIMIT * 2)`) and under another name too (`#define NOTE CHECK`); one with a single text, which no code names after its
  #undef, stays a constant. A header that C++ reads with two texts of one, each at another #include, is an error that
  names both places, as a header is converted once: in-place-includes.txt writes such a header at each of its #includes.
- C++: a macro constant (`const auto NAME = value;`, `private` in a source file, at its top level and in its namespaces'
  blocks, as no other file sees its macros) is the rest of its file's and its includers', as the preprocessor makes it
  every later line's, not its scope's alone. One defined in a namespace or among a function's statements, whose value is
  literals (numbers, characters, strings, `true`, `false`, `nullptr`, `NULL`, the built-in types' names in a cast, the
  file's constants written so before it and the headers' macros of such values, each of one text in the program; as
  its function-like macros' uses leave it, OpenImageIO's `DDS_MAKE4CC('D', 'X', 'T', '1')`), is
  written before its outermost namespace where the code after that namespace names it, or the code after the function
  (one the file defines once and names nowhere before its #define); a header's in a namespace is written so where no
  file of the conversion gives its name another text, its includers naming it in other namespaces, and one in the body
  of a header's function outside any namespace, which the code after the function names, before that function on the
  same conditions. One that only its scope's code names stays there, unless it is defined among a switch's statements:
  before the first label a label after it would jump past its initialization, and in a case it would be that case's
  alone, so it is written before the switch (the outermost one whose body holds it), where its value is literals, the
  file defines it once and its block names it neither from the switch to the #define nor after the macro's #undef. A
  `NULL` in a constant's value is `nullptr`, as in code. A number that the build defines (`-DCORE_DEFAULT=1`, which the
  source defines only where the build does not) and `__cplusplus`, the one the conversion reads the #if lines with, are
  written out, in code and in a constant's value: no converted file declares them.
- C++: an object-like macro that stands for string literals, through other macros' texts too (`#define INTRO "Tool "
  VERSION_STRING`, whose VERSION_STRING a function-like macro makes of numbers by `#a "." #b`, macros of nothing among
  them), its file's and those of the headers it reaches (Blender's `#define UI_MENU_ARROW_SEP
  BLI_STR_UTF8_BLACK_RIGHT_POINTING_SMALL_TRIANGLE`), in parentheses too (`#define SUFFIX (".kpp")`), is those literals,
  as the preprocessor writes them: the value of its constant, and at its uses, where it may stand beside another
  literal. The constant is an array as the literal is (`const char SUFFIX[] = ".kpp";`) where a use may not be known as
  a literal, so that a `sizeof` or a template that takes the array has its size.
- A string that a macro makes of its argument (`#a`) is the literal that the preprocessor makes. An argument that
  another macro hands on (`#define SPELL(a) TEXT_OF(a)` before `#define TEXT_OF(a) #a`) has the macros in it written out
  first, the converted files' and those that none of them defines: the system headers' as the overrides'
  system-macros-PLATFORM.txt has them, the compiler's and the build's as --convert-predefines' file has them, and in C++
  `NULL`, `EOF`, `errno` and `<limits.h>`'s as the platform and the compiler have them: `"%" SPELL(PATH_MAX) "s"` is
  `"%4096s"`. One of the C library's or the compiler's whose text none of these says is an error of the conversion,
  which names it.
- C++: an object-like macro whose text is a name and that a file names after `namespace` (gflags'
  `#define GFLAGS_NAMESPACE google`; glog's and gflags' MUTEX_NAMESPACE, each its own library's namespace) or after `::`
  (Blender's `#define RAYTRACE_RADIANCE_FORMAT UFLOAT_11_11_10`, named `gpu::TextureFormat::RAYTRACE_RADIANCE_FORMAT`)
  is written out after `namespace`, before `::` and after `::`, in the code and in other macros' bodies, as the
  definition the file reads there gives it: by its own #define, #undef and #include lines, as their #if groups say C++
  reads them (`#if 0` never, a condition it does not decide maybe, `#ifndef NAME` `#define NAME body` where the name is
  undefined), a source file reading every name undefined but the build's -D flags; or, for a namespace's name in a
  header whose includer gives it, as the macro's one definition, where no #if group may give another. The namespace or
  the member is the one C++ names, and the macro is no constant: its other uses, in its file and its includers, are
  written out too. A use where none of these says is left as it is written.
- C++: a source file's `static` functions, variables and operators at the global namespace's scope and its anonymous
  namespaces at that scope, unwrapped, their declarations each `private`, and its using-declarations there (`using
  libmv::Marker;`, which C++ keeps to its translation unit), but std's, which go, and an operator's or an enumeration's,
  which stay the program's. So are its `static` functions and variables and its using-declarations in a named
  namespace's block and the declarations of an anonymous namespace there, unwrapped, but for operators, which stay the
  namespace's, their `static` gone. A named namespace inside an unwrapped anonymous one keeps its block, its
  declarations each `private` in it. (An anonymous namespace that holds an unnamed or inline namespace, or a
  using-directive that stays, keeps its braces.) A constant
  without `static` at namespace scope (`const int DECIMALS = 7;`, `constexpr`), which C++ keeps to its translation unit
  too, is `private` where a file that its own does not include spells its name; one that no other file names, and one
  the program declares `extern`, stay global. Not in a header (other files include it; a header's `static` goes), but
  for a header's using-declaration at the global namespace's scope (`using fmtlib::width;`, std's aside), which is
  private too, and each file that the
  translation units read after the header (those its file-scope using-directive reaches, below) declares it private at
  its start: kpp's top-level one would be the program's, and overload or hide another file's names. A function the file
  defines at the global namespace's scope beside a private one of the same name, which C++ overloads with it in one
  scope, is private too where no other file spells the name, so the file's calls see both; one another file names (a
  header declares it) stays global, and the file's calls see it beside the private one.
- C++: a function that a source file defines at a namespace's scope, the global one's too, and that no other file
  declares is `private` where a file that its own does not include spells its name: C++ finds it in its file alone,
  where in kpp another file's bare call would find it before the function that C++ calls, or beside it. All of the
  file's functions of the name in the namespace are, or none: they stay global where another file declares the name
  there (a header, for other parameters too; a declaration in a block; a class's `friend`), or may (a macro whose text
  has the name where a declaration does, or that a use outside a function's body gives it; a declaration in an `#if`
  group that the conversion skips, whose macro the header's includer may define), where a header the file includes
  names it (a template of the header finds it by an argument, `describe(value)`), where another source file defines one
  alike that has a static variable (one variable in C++), and where C++ or its library finds it by an argument
  without its name being written (`swap`, `begin`, `end`, `get`); so do a program's entry point, a function of a C
  library function's name in the global namespace, and one whose name a file spells that is C or that the parse has
  errors in.
- C++: a file's own function that it defines out of its namespace's block (`static int lib::pick(int value) {...}`),
  where the word has no place, is written in a block of it (`namespace lib { private i32 pick(i32 value) {...} }`),
  those after one another in one. It stays the program's where its result names something that the namespace declares
  too, which C++ looks up around the definition, where the namespace is an inline one, and where the file declares it in
  no block of the namespace, which C++ asks for: the conversion does not see what declares it.
- A source file's own name, a `static`, an anonymous namespace's or a using-declaration's, that a header only it
  includes names stays global, its `static` gone, where no other file spells it: C++ compiles the header's text in the
  file, and in kpp the header is a file of its own, from which a private name is hidden. (A header that declares a
  using-declaration's name in the namespace the using-declaration names does not name it: it declares what the
  using-declaration names.) Not for the file's own header (Foo.h beside
  Foo.cpp: one file in kpp, which sees its private names), nor for a name another file spells, which stays private,
  its use in the header an error: global, it would meet that file's name, or overload it, where C++ keeps the two
  apart.
- C++: a source file's `static` function that a template of a header finds by an argument stays global, its `static`
  gone: `Keys<Shared>`, whose hash() calls `typeHash(key)`, takes the `static unsigned typeHash(const Shared&)` of the
  file that has it instantiated, and in kpp the instance, made from the header's file, sees no other file's private
  names. It is a function that a template in a header the file includes, directly or not, calls bare with as many
  arguments as it takes, and that takes a class or an enumeration of its namespace, or an instance of a template for
  one. It stays private where that type is the file's own, whose instances see the file's names; where another file
  declares a function of the name there with the same parameters, or a type of the name; where the C library has a
  function of the name; and for the file's own header (Foo.h beside Foo.cpp). An unnamed namespace's function is private
  as any: an argument finds it by a class of that namespace alone. A global operator stays private too, and an
  instance's use of it is an error. (Another file's call whose argument converts to that type finds the function as
  well, beside those that C++ has there.)
- A source file's own declaration of a function that the program defines nowhere with its parameters, and that the
  file never names after it, goes: C++ sees it in that translation unit only, after it, where nothing calls it, and in
  kpp every file would see it beside the program's function of its name, the file's code before it too (Blender's
  makesrna declares each function its generated file calls again after the calls, with other parameters). One the file
  names after it stays.
- A namespace's name that C++ looks up where it is written (the first name of a qualified name, a using-directive's or
  a namespace alias's namespace) is written as the translation unit finds it, the whole namespace from the global one
  (`lib::anim::key`, `::lib::anim` where a namespace around the code declares `lib`), where kpp finds another namespace
  of that name, or before `::` a type of it, that neither the file nor a header it includes, directly or not, declares,
  before that one or beside it: kpp sees every file's namespaces. Such a one is in a namespace around the code, or a
  using-directive finds it there, one of the function's block too: with `using namespace sound; using namespace front;`
  a `variables::volume` is written `sound::variables::volume` where another file has a front::variables.
- A bare call of a function that the translation unit declares (the file or a header it includes, directly or not) in a
  namespace around the code, or in the global one, that a using-declaration or a using-directive of it brings there, that
  an argument finds, or of a C library function, is written with that function's namespace (`lib::widthOf(3)`,
  `::widthOf(3)`) where another file declares the name in a namespace nearer to the call, or a using-directive brings one
  there that only other files declare, a header's that the translation unit does not read or one that it has, whose
  namespace those files add to: C++ does not see that declaration, and kpp, which sees every file's, would find it before
  the function that C++ calls, or beside it, an error or a call of the other function. The functions of several
  namespaces that C++ has there, one overload set, stay bare below using-declarations of each at the start of the
  block. Where the declaration of the call's one
  argument says its class or enumeration and a function takes that as it is, C++ calls it before one that converts the
  argument: the call is written with that function's namespace, or stays bare where the argument finds the function and
  none of the other file's takes the argument as well. Where C++ may otherwise find another function by an argument, one
  of the argument's namespace, a friend that its class alone declares, or any where the conversion does not know the
  argument's type (a template parameter's), the call stays bare, below a using-declaration at the start of its block
  (`using ::widthOf;`): that hides the other file's function, and an argument's is found beside it. Such a call outside a
  function's body (a constructor's initializer list, a default argument) is an error. A call beside another file's
  function templates that take an instance of a class template of their own file and namespace stays bare: an argument that
  they take finds them in C++ too. One where the conversion does not know what C++ finds (the library's functions beside
  the program's, or none that it sees) stays as it is written, and the report counts it.
- A name that is no call's, a variable's, a type's, an enumerator's or a function's whose address is taken, is written
  the same way with the namespace that C++ finds it in (`sound::volume`, `using enum sound::Level;`) where kpp finds
  what only other files declare of the name before that or beside it, in a namespace around the code or through a
  using-directive. Where C++ finds it in several namespaces (a function's name), or the conversion does not know where,
  it stays as it is written, and the report counts it.
- A bare name in a class is that of a member where C++ finds one: the class's own or a base's, `this->` before a data
  member's and a member function's. A base that the arguments of a template around the class decide is not looked in
  ([temp.dep] 4): `pick(item)` in `struct Box : Base<T>` is the function in item's namespace though Base has a `pick`,
  which a using-declaration of the class (`using Base<T>::pick;`) makes the member. A friend that the class declares is
  no member of it.
- A source file's using-directive at namespace scope goes, and the names it finds are written qualified by its
  namespace as the directive names it, `OIIO::ImageSpec` after `using namespace OIIO;`, an alias of the namespace (those
  of the namespace's inline namespaces too, those that its using-declarations bring there, `tasks::Priority` of `using
  low::Priority;`, and those a use of a function-like macro of the namespace's file declares
  there: Eigen's Matrix2d of EIGEN_MAKE_TYPEDEFS), unless C++ finds a declaration of the name
  before them: a local, an enumerator (a scoped enumeration's in its braces, a function body's enumeration's in its
  block, a `using enum`'s in its block, namespace or class, each after its definition or the declaration), or a member
  of a namespace or class around the code (a nested namespace definition's block, `namespace a::b {`, is a's too, an
  inline namespace's names are its enclosing one's, and the parameters and body of a function defined outside its
  namespace, `void a::f() {...}`, are in a) inside the namespace that the directive's names
  are found in, the one around both the directive and the namespace it names. An enumerator's own name where it is
  declared stays as written. A declaration in that namespace itself counts only where the translation unit declares it,
  the file or a header it includes, directly or not: C++ finds the directive's names beside it, so a translation unit
  that compiles has one of the two, and kpp sees every file's. A directive in a namespace's block is the code's after that
  block too: in every later block of the namespace, and in its functions and classes defined outside its blocks (`void
  a::f() {...}`, from the name on). One in the block of an unnamed or an inline namespace, or in an `extern "C"` one, is
  the namespace's around it. A directive may name its namespace through another (`using namespace lib;`, then `using namespace units;`
  for lib::units): it is looked up as C++ does, after a leading `::` in the global namespace alone, the translation
  unit's namespace before another file's. One in a function's body stays, its namespace written whole where a directive
  that goes finds it, and so is the first namespace of a using-declaration's name (`using lib::limits::most;`). The
  namespace is written after `::` where the code is in a namespace, a class or a template that declares its first name.
  An operator in an expression cannot be qualified: one that the directive alone finds is named by a private
  using-declaration where the directive was, `private using shader::operator<<;`. That is an operator which the
  translation unit declares in the directive's namespace, or in one whose names it finds there, whose operands do not
  bring it (none of its parameters is of a class or an enumeration of the operator's namespace, of a class derived from
  one, or of a template's instance for one), and which an expression in the code that the directive reaches writes. In a
  namespace inside the one around both, a second using-declaration names that one's operators, which C++ finds beside
  the directive's; where a namespace on the way there declares the operator, it hides the directive's in C++ too, and
  none is written. Of two directives that have the name, the one whose names are found at the inner level is C++'s,
  wherever the two stand.
- A source file's using-directive of a namespace of the library stays, and private, the file's own: the conversion does
  not know the names in such a namespace, so it could write none that the directive finds with it. That is one that
  names std::filesystem or std::ranges, or any namespace of the library by a name that the program gives it (`private
  using namespace fs;` after `namespace fs = std::filesystem;`). Of std itself, of std::chrono and of the namespaces of
  std's literal operators the conversion does know the names, and the directive goes.
- The name of a function that C++ finds in several namespaces at that level stays as it is written: the functions of the
  directive's namespace are one overload set with those declared at the level, those of another directive there and
  those that the namespace has by a directive or a using-declaration of its own, and a call's arguments, a pointer's
  type or a template's arguments choose from all of them. So does the name in a call for which an argument brings a
  function from elsewhere, or may (a template parameter's). Private using-declarations where the directive was name them
  (`private using lib::pick;`), the level's own too where they are the program's (`private using ::pick;`). The whole
  file sees such a declaration: where the file uses the name in a place that the directive does not reach too (before
  it, or written with the namespace of the directive's place, `::pick(1)`), or two uses find the functions of different
  namespaces, using-declarations at the start of the use's block name what it finds, and a use in no block (a global
  variable's initializer) is an error.
- The library's functions of a name are part of such a set: at the global level, where C's headers declare theirs and
  a `using namespace std;` finds std's, and in a namespace that has std's by a using-declaration beside functions of
  its own (`namespace jets { using std::sqrt; Jet sqrt(const Jet&); }`). A call of one of them is written with its
  name in kpp and a call of the program's as any other name, as C++ chooses by the types that the translation unit
  declares for the arguments and the parameters: `std::sqrt(4.0)` and `math::sqrt(4.0f)` for C++'s `sqrt(4.0)` and
  `sqrt(4.0f)` beside a math::sqrt(float). Where a template's parameter decides or the conversion does not know a
  type, and for a function's address, using-declarations at the start of the use's block name both, and the name stays
  as it is written (`using math::sqrt; using std::sqrt;`). At the global level that is what the headers declare which
  the translation unit includes: C's functions alone for the <cmath> and <cstdlib> of a program converted for Linux,
  whose library is GCC's, and all of std's overloads for C's own <math.h> and <stdlib.h>, on the other platforms, and
  where a `using namespace std;` reaches; <cctype>'s come by the streams' headers and <locale> too. A namespace's own
  `using std::swap;` stays where a use in no block needs both, an alias's `decltype(swap(a, b))`. The conversion is an
  error where another use needs both and is in no block or has a namespace before it (`lib::max(a, b)` in a template
  or a macro), where one of them is the file's own function, whose name has the file's after it in kpp (`maxOfBelt`),
  and where no header that the file includes is known to declare the library's.
- A header's using-directive at file scope is private, and every file that the translation units read after the header
  writes it private too, at its start: the files that include it, directly or not, and the files that every
  translation unit reading one of those reads after it. Global, it would be every file's in kpp's one program, where
  C++ has it in those translation units alone, and its names would meet other files' names of the same spelling, or
  overload their functions. A source file's directives and using-declarations at file scope reach the files that it
  includes after them the same way (`using namespace lib::shapes;`, then `#include "Shapes_Tests.inl"`): such a file writes
  them private at its start where every translation unit that reads it has them before it.
- A header's using-directive in a namespace's block stays, and kpp finds its names in every file, where C++ finds them in
  the translation units that read the header. In a file that no translation unit reads after the header, a name in an
  expression that the directive finds at the level of the namespace around both it and the namespace it names, where
  nothing closer declares one and no using-declaration of the name is seen there, is written as the translation unit
  finds it: qualified by the first namespace from that level outwards that the translation unit declares the name in
  (a qualified name finds a namespace's own declarations before its directives' names), `::` for the global
  namespace, or, where the program declares none there, as the library's (`std::tan`). Where the conversion does not
  know what the translation unit finds (a using-declaration of the name farther out, a name it declares nowhere that
  is not the library's), the name stays as it is written, and the report counts it. A call that C++ makes of a
  function found by an argument stays as it is written. A directive whose names are found at the global namespace's
  level hides no global name: kpp finds both, as one overload set. In the header after the directive, in a file that
  the translation units read after the header, and in a file after a directive of its own that the conversion keeps, a
  name that the directive finds, where kpp finds a declaration of the name before it that the translation unit does not
  declare (another file's, in a namespace around the code, at or inside that level), is written qualified by the
  directive's namespace; where two directives' names are found at that level, or a using-declaration of the name is
  seen around the code, or a call that C++ makes finds a function by an argument, it stays as it is written, and the
  report counts it.
- A header is converted once, preprocessed with the build's macros, where C++ preprocesses it at each #include with the
  translation unit's macros there. A name its #if lines read that every #include of it in the program's translation
  units has, otherwise than the build, with one value (Eigen's EIGEN_COMP_CXXVER, which Macros.h defines and every unit
  includes before StlFunctors.h) has that value where its preprocessing begins. An #include that preprocesses it
  otherwise, so that its conversion would differ there (a line of a class, a function or an initializer, a macro its
  code uses), is an error; one that only drops top-level declarations is none, kpp having them for every file, unless
  every #include of it drops them: C++ compiles them in no file, and that is an error.
- A header that every #include of it in the program reads inside one namespace (glog's log_severity.h, which logging.h
  and raw_logging.h include inside `namespace google {`) is written inside that namespace, from after its include
  guard's `#define` or its `#pragma once` to before the guard's `#endif`: C++ compiles its text there, and kpp converts
  it once, as a file of its own, whose top level would be the global namespace. An #include in a header so written
  reads inside its namespace too. A header that an #include reads elsewhere (at the global namespace's scope, in another
  namespace, in a function or a class, in an unnamed namespace or in an `extern "C"` block inside a namespace), or where
  the conversion cannot tell (a text whose #if groups' branches leave its braces differently, an #include whose name the
  paths of two of the program's files end with), stays as it is written.
- An #include inside the braces of a function, a class, an enumeration or an initializer of a file with code and without
  an include guard or `#pragma once` (Blender's generated shader descriptions, which gpu_shader_create_info_list.cc
  includes in a function), or of a file that is none of the conversion's input, is an error: C++ reads the file's code
  there, and the conversion writes each file once, on its own. So is an #include anywhere of a file that is there, whose
  extension is no header's or source's (OpenImageIO's table `bluenoise.inc`), and that is none of the conversion's
  input: its code would be missing. A line of an override's in-place-includes.txt (tools/ports/README.md) writes the
  file there.
- C++: an object-like macro that is written out at its uses, no constant (its body names something the program may
  vary: Blender's `#define _BMESH_DUMMY_ABORT abort`, beside its variables named abort), is written out wherever the
  preprocessor writes it, before a `(` in another macro's expansion too (BMESH_ASSERT's text calls
  `_BMESH_DUMMY_ABORT()`: `abort()`), unless a function-like macro of its name is defined there.
- C++: a function-like macro whose text, in each of its definitions, is a name (words pasted with `##`, a parameter
  among them; a parameter alone; a call of such a macro), in parentheses too, after a `*` there, and with GCC's
  attributes before it (Cycles' `#define BVH_FUNCTION_FULL_NAME(prefix) BVH_NAME_EVAL(prefix, BVH_FUNCTION_NAME)`,
  wayland's `#define WL_DYN_FN(a) (*a)`, Blender's `#define UNUSED_FUNCTION(x) __attribute__((__unused__)) UNUSED_##x`),
  one of the program's or of its system headers' (link.h's `#define ElfW(type) _ElfW (Elf, __ELF_NATIVE_CLASS, type)`,
  which pastes Elf64_Half), and an object-like macro of the program whose text is such a macro's name, is written out at
  its uses: before the parameters of the function or of the pointer to one that it names (`bool
  BVH_FUNCTION_FULL_NAME(BVH)(KernelGlobals kg, ...)`), before a call's arguments, and where it names a type (glog's
  `ElfW(Half) sh_num`), as the preprocessor writes it there, with the macros the file has at that line (a header written
  in place, at each #include, its includer's). A use whose text keeps a name the preprocessor gives its line or its
  count (`__LINE__`, `__COUNTER__`) stays as written.
- C++: the program's macros in a statement or a declaration that the conversion's parse cannot read with them, and reads
  with them written out, are written out in it, as the preprocessor writes them there: one of nothing between a
  function's name and its arguments (Eigen's `isnan EIGEN_NOT_A_MACRO(x)`), one that is the parentheses of a cast's
  operand (Blender's `static_cast<float *> POINTER_OFFSET(p, stride)`), one with an argument of nothing
  (`UNPACK3_EX(&, v, )`), one that defines functions or variables (`ProcDef(voronoi);`), a brace of an initializer's
  (`END_DVAR_TYPEDEF, };`), an enumeration's type (`enum Kind KIND_REPR {`), the head of a block (abseil's
  `ABSL_INTERNAL_TRY { ... }`), and with one that closes braces those before it that open them (mantaflow's
  `LOOP_NEIGHBORS_BEGIN(...) ... LOOP_NEIGHBORS_END`), all of a file's where they open and close its namespaces
  (toml++'s `TOML_NAMESPACE_START { ... } TOML_NAMESPACE_END;`, `namespace toml { inline namespace v3` and `}
  static_assert(true)`). A macro that a header has only from the files including it
  (Eigen's `if EIGEN_PREDICT_FALSE (done)` in Visitor.h) is written out where every one of them defines it alike.
  Constants in it keep their names, and so do system headers' macros. A use whose text has a count (`__COUNTER__`) or
  makes a name of its line's number stays, and so does a statement that the parse reads neither way: a parse error,
  converted word by word.
- An assert where an expression stands, in a comma expression, a conditional or a for's step, a macro's or the file's
  own (`(assert(i < n), v[i])`), is written as a lambda that asserts, called there
  (`(([&] { assert(i < n); }()), v[i])`), since kpp's assert is a statement.
- The conversion's last pass over each output file's text drops every `static` at namespace scope the conversion left
  (one a macro's use writes, one in a declaration the C++ parse did not read, one in a named namespace or a header),
  which kpp refuses: the name stays global, and the report counts them.

### 16. Library scopes: qualified by default, a library may be unscoped

Adding a library must not mean changing unrelated code to remove ambiguity, and `zlib::close` says at once what is
going on where `close` does not. So libraries decide, and scoped is the standard:

- **A library's names are qualified by its name by default:** a program or another library writes `zlib::compress`,
  `json::Value`. Inside the library its own names are bare. The qualifier is the library's name
  (`project.library(NAME)`, the registry name), so it is unique.
- **A library may declare itself unscoped** in its build.kpp (`lib.unscoped = true`): its names are bare everywhere.
  An unscoped library's names share the one global scope: a clash with the program, another unscoped library or a C
  import is the compile error of "One global scope, so clashes are errors", at build time, never a silent pick.
- **Adding a scoped library never changes the meaning of existing code**, and never makes it ambiguous: its names are
  reachable only through its qualifier.
- **No per-file imports or aliases** (`using namespace zlib` does not exist for libraries): a snippet means the same in
  every file of the program.
- **Unchanged:** the program's own names, imported C headers (C has no scopes) and C++ namespaces written in code stay
  as they are; `private` (section 15) still makes a name file-local; inside one library, two declarations of one name
  are the global-clash error.
- **For the registry:** scoped is the norm for published libraries; unscoped is shown on the library's page and is
  meant for a project's own libraries.
- **For converted code:** each converted library is scoped by its name, and the converter qualifies its users' calls
  into it (`zlib::inflate`), while its C ABI symbols keep their C names for C callers.

**How it is built.**
- kpp takes `--library-root NAME DIR` and `--unscoped-library-root NAME DIR`, both repeatable (one library may have
  several roots, its tests' among them), which a project's build passes for each library it uses ([build.md](build.md),
  "Library scopes"); DIR may be a file, `--exclude` applies, the positional roots are the program. NAME must be an
  identifier and no keyword; one NAME given both scoped and unscoped is an error. Files are ordered the standard
  library first, then the libraries in the order given, then the program. A build of a library's roots alone needs no
  positional root.
- A scoped library's files are as if their top level were inside `namespace NAME { }`: their top-level declarations
  have that namespace for parent, so lookup inside the library finds its names bare, the program finds them as
  `NAME::name`, argument-dependent lookup finds a library class's functions (a key's `hashOf`), and the IR's symbols
  and types carry `NAME::`, so two libraries' functions, globals, classes, vtables and template instances of one name
  stay apart. An `extern "C"` function keeps its C name. `::name` in a library is the global scope's name, not the
  library's.
- `private` in a library's file (section 15) works as in the program's: its private names hide the library's own of
  the same spelling in that file.
- A bare use of a scoped library's name outside it is "'compress' is not declared; did you mean zlib::compress?". A
  declaration of the program that has a scoped library's name at the top level, or a namespace of the program that
  opens it (`namespace zlib { }`, `namespace zlib::x`), is "'zlib' is the name of the library zlib, which qualifies its
  names"; `using namespace zlib;` and `namespace z = zlib;`, anywhere, are "'zlib' is a library: its names are written
  zlib::name". Two declarations of one name in one scoped library are the usual clash.
- An unscoped library's names are the global scope's, as the program's are; its name is for the diagnostics alone
  (`zlib::x` does not reach an unscoped library). A clash with the program's says "declared here and in the library
  util (PATH)"; the program's declaration is the one reported.
- The compile server rebuilds in full when a scoped library gains or loses a top-level function (its namespace comes
  from a whole index); body edits stay incremental.

**A converted C library's scope.**
- A converted C library is scoped when its `interface.txt` names its interface headers (zstd's zstd.h, zstd_errors.h
  and zdict.h). They are converted with the library, not kept as C imports: their declarations are kpp in the
  library's scope. Its C functions keep `extern "C"` and their C names, so the C symbols are unchanged. A library
  that uses another (minizip uses zlib, through its uses.txt and its build.kpp's `use("zlib", ...)`) writes the
  other's names qualified too.
- **An interface header's macros are the scope's names:** a number is a constant (`const auto ZSTD_CONTENTSIZE_UNKNOWN
  = (0ULL - 1);`) by section 15's rule for a `.c` file's own constant, public, and also when it is a choice
  (`((int)(sizeof(size_t) == 4 ? ... : ...))`), another constant's name or an enumerator's (of the enumeration's
  type). The library's files write it by name where C's code names it, and as its value inside another macro's
  expansion, as the preprocessor rescans. Any other is written once all files are converted, of the text that C's
  preprocessor makes of its use: string literals are an array of their characters, a type is an alias, a function's
  name is a constant of the function, and a macro with arguments is a function. The text may name what the library's
  other files declare, C's names and a used library's, and keeps the names of the interface's constants. Uses inside the
  library stay expanded. A macro beside a function of its name is the function. A #define at the file's scope (a
  header's `extern "C" {` block is the file's scope) or between the members of a type is an interface name; one inside
  a function stays the local macro it was. Each platform may have its own of one #define line: a constant, a function
  or none.
- **A macro with arguments is a function template,** each parameter its own template type, so the arithmetic is the
  macro's on the argument's type: `template<typename T1> constexpr auto ZSTD_COMPRESSBOUND(T1 srcSize) { return ...; }`.
  A parameter that the text writes, or whose address, size or member it takes, is the argument itself (`T1&& name`).
  Text that is an object in C (`((bio)->flags)`, `(*(name))`) is returned by reference (`auto&`), so a use may assign to
  it, and a statement's text is a function that returns nothing. Where the text has the place of the macro's use
  (`__FILE__`, `__LINE__`, `__func__`), the function has its call's: `const char* callerFile = caller.file_name()`.
- **A function takes the value of each argument, once and before its body;** C's preprocessor puts the argument's text
  wherever the macro names it. A program's conversion with the library (`--convert-library`) refuses the arguments that
  tell the two apart: one that changes a variable where the macro does not evaluate it exactly once (`MAX(width++,
  height)`), one of which an operator of the macro would take a part (`HALF(a + b)` of `#define HALF(x) (x / 2)`), one
  that names what the macro writes before it reads the argument, and one that names what another changes, where the
  macro evaluates one of the two before the other. A call in an argument that the macro does not evaluate exactly once,
  or evaluates after another call, is a TODO of the conversion report.
- **What is not expressed is reported, never left out silently:** each such macro is a TODO of the conversion report
  with its reason, "macro of the library's interface not expressed in kpp, its users have no NAME, as it ...": it spells
  an argument out (`#`) or makes a name of it (`##`), takes a type, a member's name or any number of arguments, is a
  list, has an operator outside parentheses (whose operands its neighbours at the use would take), leaves the code of
  its use (`return`), is a value of its use (`#define HERE __LINE__`), or names what neither the library nor C's
  headers have. Guards, linkage words and attributes are no value; C's standard names (SEEK_SET) stay the C headers'.
- **Its users:** kpp `--convert-library NAME DIR` gives the conversion the converted library; its names are the
  top-level declarations that are not private of its interface files, what C's users see by including the headers,
  not an internal header's. The users' uses are written qualified (`zstd::ZSTD_compress`, `zstd::ZSTD_inBuffer`), a
  global written `::name` too, and a name of the library inside a macro's expansion text, except a name the program
  declares itself and a local's name shadowing a library name; the program's own redeclarations of the library's
  names are removed and their uses qualified; casts the converter inserts write the type qualified. An include of an
  interface header imports nothing, but still gives its includer the C headers the library imports; another header of
  the library's directory stays the C import it was. An interface header is the one its users' includes name: a header
  in a directory of the library's `include/` by its path there (`openssl/types.h`; the program's own `types.h` and C's
  `sys/types.h` are others), any other by its name (`zstd.h`).

#### The standard library in `std`
The standard library is the scoped library `std`: `std::String`, `std::Vector`, `std::println`, `std::move`.

1. Every name of it writes `std::`, functions too: no prelude.
2. `using namespace std;` is an error, as for every library.
3. A top-level `using std::String;` or `using IntMap = std::Map<i32, i32>;` is allowed, and reaches the whole
   program; a clash is the usual error.
4. Error messages and the debugger show `std::Map` everywhere.

What is not in `std`: C's names, `stdlib/clib/` (`malloc`, `sqrt`, `INT_MAX`, the C tags the platform layer shares
with a program's C import), the allocation functions (`operator new`, global as C++'s), the compiler's built-in types.
`extern "C"` keeps its C name. The compiler's built-in traits belong to `std` as the library's templates do:
`std::isSame<A, B>`, `std::Conditional<c, A, B>`; and what the language means by a library name is that name, not
whatever the program calls so (`T^` is `::std::UniquePtr<T>`).

A bare `String` is "'String' is not declared; did you mean std::String?". C++'s spelling of a library name, in
snake_case or all lower case, is answered with kpp's where the namespace declares it in lowerCamelCase or
UpperCamelCase: "'std::to_string' is not declared; did you mean std::toString?", `std::string_view` std::StringView,
`std::string` std::String, a bare `to_string` too. Code written without `std::` is brought
over by compiling it and running `tools/std/rewrite.py ERRORS` on the errors, which writes std:: before each name a
"did you mean std::X?" names; again until none is left.

Argument-dependent lookup follows C++ here: a base class's namespace is associated, and with `std` scoped the global
namespace is one (a library template's `hashOf(key)` finds a program's global `hashOf(Key)`).

The converter writes `std::` for what the library declares, the built-in traits too (`std::isSame<T, U>`); what clib/
alone declares stays `::malloc`; `std::remove` is the algorithm. A bare call that C++ resolves to the program's
function by an argument stays bare, where kpp finds it by the argument too: `exp(angle)` beside the angle's namespace's
`exp(Angle)`, `using std::swap; swap(a, b);` of a class whose namespace declares its swap, never the library's
function of the name, which would take the argument only through a conversion. Where C++ finds functions of the
program and of the library together by the name alone, the call is of the one that C++ chooses (section 15). C's
`NAN`, `INFINITY`, `HUGE_VAL`, `HUGE_VALF` and `HUGE_VALL` are in clib/, global as C has them, and C's `isnan`,
`isinf`, `isfinite`, `signbit` and its six comparisons, `isless` and the others, macros C writes bare, are written
`std::isnan`. In a C source (`--c-sources`) C's math functions stay C's, bare, with each float argument converted to
double as C converts it: `std::sqrt` is C++'s overloads, a float for a float.

A name of std or of the C library that a namespace of the program has by a using-declaration (`namespace lib { using
::std::int64_t; using std::sqrt; }`), a source file's own namespaces too, is the library's where the program names it
through that namespace: `lib::int64_t` is `i64`, `lib::sqrt(x)` `std::sqrt(x)`; the using-declaration goes.

A bare call of the program's own function that is named as one of kpp's library alone (`toString`, `eraseIf`,
`durationCast`), with an argument of std's, by which kpp finds the library's too, is written with its namespace:
`::toString(view)`.

### 17. A self-contained release

A kpp release compiles and links a program with nothing else installed: on Windows no Visual Studio, no Build Tools,
no Windows SDK; on a Mac nothing but Apple's Command Line Tools.
- The release carries its own back end: LLVM's clang and lld (Apache-2.0 WITH LLVM-exception, the same licence as
  kpp), and the C headers, import libraries and C runtime a program links against. On Windows that is llvm-mingw,
  MinGW-w64's UCRT variant (headers and import libraries generated from its .def files, linking the ucrtbase.dll every
  Windows 10 and 11 has), as Zig does, so the default target is windows-gnu; the Windows SDK's own files are not
  redistributable. The bundled lld is LLVM's own Windows release's, which allocates with rpmalloc, where llvm-mingw's
  build allocates from the Windows heap, on which a ThinLTO link's threads wait ([build.md](build.md), "The bundled
  toolchain's lld"). A Mac release bundles LLVM's clang and lld. Linux's releases (x86-64 and arm64) bring no
  toolchain of their own: they use the clang on PATH (KPP_CLANG names another).
- An installed Visual Studio stays usable, chosen explicitly (`--toolchain msvc`: its clang and link.exe, which
  `--incremental-link` needs; a list such as `msvc,bundled` takes the first this machine has); never a silent fallback
  from one to the other. On a Mac `--toolchain xcode` takes Xcode's clang and Apple's linker for what is not kpp code.
- Any host builds any target: the bundled lld links every format, and each target's headers and libraries are laid
  out side by side (Windows from MinGW-w64, Linux and FreeBSD from a sysroot, macOS from its SDK), so `--target`
  works from Windows, Linux and a Mac alike ("Targets and hosts"); tests still run on the target.
- Less Microsoft-specific tooling is preferred: the GNU dialect on Windows too (the Itanium exception model and DWARF,
  which Linux and macOS need anyway), reached in steps; a program whose C++ libraries were built by Visual Studio
  keeps an explicit `--toolchain msvc` until they are converted or rebuilt.
- The incremental rebuild time is one of the most critical parts of kpp's advantage over C++, so a toolchain change is
  measured first (edit rebuilds, the release link, run time, executable and debug-info sizes); a slower edit loop
  keeps the incremental link.exe as an explicit debug option, never a silent switch. For x86-64 Linux, whose lld links in
  full each time, the same option has kpp change a debug executable in place ([compile-speed.md](compile-speed.md), "The
  link").
- The check: on a clean Windows (Windows Sandbox), the installer, `kpp new hello`, `kpp hello --run` work with nothing
  else installed; any header the bundled set lacks is listed, not guessed.

### 18. Versions

Every commit adds to the smallest version. kpp's version is MAJOR.MINOR.PATCH:
- **MAJOR.MINOR** is the file VERSION at the repository's root. It changes only by kovarex's decision.
- **PATCH** is the number of commits on master's first-parent history since the commit that last changed VERSION. The
  commit that changes VERSION is X.Y.0 and every later commit adds 1, so no file is edited per commit and parallel
  work never conflicts over it: after 0.0.158 comes 0.1.0, not 0.1.159.
- **Master is a straight line of commits**, as if pull requests did not exist: a pull request lands rebased onto
  master or squashed, never as a merge commit. A merge of master into a branch that master then moves to would make
  the branch's history master's first-parent history, and the number would go back, to one another commit's release
  has already. GitHub's ruleset "linear master" refuses a push to master with a merge commit. A release's tag never
  moves to another commit: CI's publish refuses it.
- The build works it out (compiler/version.cmake) and puts it in kpp, with the commit. A build with uncommitted
  changes adds "+dirty". A build outside git (a source zip) says "unknown" rather than guessing. A shallow clone that
  lacks VERSION's last change is an error, so CI fetches the whole history.
- `kpp --version` prints it. A release is named by it (tag v<version>): package.ps1 takes it from the kpp it packages,
  never from its command line.

[build.md](build.md), "Versions", has the details.

### 19. Conditional declarations: `when (condition) declaration;`

A declaration that exists in the current scope only when a constant condition holds:
```cpp
{
  when (config::timeMeasuring) TimeMeasurer timeMeasurer("buildPhase");
  buildPhase();
}   // when it exists, its destructor runs here
```
- The condition is any constant expression, as `if constexpr`'s: a `config::` value, or a property of a template's
  types (decided per instance).
- **At namespace scope and in a class** it is decided while the file is parsed, before any name is known, as an `if
  constexpr`'s there and a file's `requires`: it consists of config constants, integer literals and the enumerators that
  config constants are compared with (`when (config::platform == Platform::Linux)`), an enumerator told by its name.
  Another constant there (`when (LIMIT == 3)`) is an error. In a class template a data member's condition may be any
  constant expression too, which each instance decides: `when (N == 3) i64 third = 0;`, `when (T::KIND == Kind::Big)`,
  `when (config::platform == T::PLATFORM)`.
- What was decided so is checked once the names are known, in a branch not taken and for a declaration that does not
  exist too: a name that nothing declares (`Platform::Windws`), an enumerator that is another name of the constant's
  value, and a number that the constant's type counts otherwise (`config::count - 1 > 0` of an unsigned 0) are errors,
  never a condition that is silently false.
- When it is false, the declaration does not exist: no storage, no constructor, and its initializer is neither
  evaluated nor checked, as a discarded branch. A false `operator=` leaves the class its implicit assignment, as when
  it is not declared at all.
- When it is true, it is an ordinary declaration of that scope: the same lifetime and the same place of its
  destructor.
- A use of the name is checked in the configuration (and template instance) being built: where the declaration does
  not exist there, the use is a compile error in that build, never a silent fallback to another declaration of the
  same spelling (a `when` declaration that does not exist still hides outer names). Conditions can be complex, so
  errors are reported for the configuration being built, not for every configuration. A use inside a discarded branch
  (`if constexpr` on a false condition, or another `when` that does not exist) is not checked, as any discarded code.
- `if constexpr` keeps C++'s scoping; kpp adds no exception to it.
- It stands wherever a declaration may: in a block, at namespace scope, and as a class member (statistics and debug
  members).
- A `when` member is part of the class only where its condition holds, per configuration and per class template
  instance. An instance without it is the class written without that member: in its layout, its construction (`S<1>{a,
  b}`, `S<1>()`), its copies and comparison, the library's traits, requirements (`requires { x.third; }` is false),
  substitution, structured bindings, reflection (`members(T)`) and the class's other declarations (`decltype(third)
  copy;` is an error there, and `using Third = decltype(This::third);` where the program names `S<1>::Third`). A
  constructor's member initializer for a `when` member exists exactly when the member does, as part of that member's
  declaration: an instance without it does not check it.
- A condition that is no constant in an instance is an error of that instance, said at the member. So is a condition in
  which a template refuses the instance's arguments (`when (Small<N>::value == 44)` of a `template<u8 N> struct Small`,
  for an N of 300), and one that asks about the instance it is a member of what the member itself decides (`when
  (sizeof(S<N>) > 4)`); it may ask about another one (`S<N - 1>`).
- Several `when` declarations may declare one name in one scope, as an `#ifdef`/`#else` pair did: `when
  (config::debug) DebugTimer timer("x"); when (!config::debug) NullTimer timer("x");`. It is decided at compile time:
  where two of them exist at once, in a configuration or a template instance, that is a clash and a compile error
  there.
- `when` is a keyword. It is not one in C++.

Why: `#ifdef DEBUG` written as `if constexpr (config::debug) { }` gives each block a scope of its own, which breaks a
debug-only local used by a later block and an RAII object such as a time measurer, whose lifetime would end with the
block. A constant whose value differs per configuration is one declaration choosing, `constexpr i32 ROW_STEP =
config::debug ? 4 : 2;`; a declaration that exists only in some configurations is a `when`.

### 20. `T^`: the library's UniquePtr<T> written short
`T^` is sugar for the standard library's `std::UniquePtr<T>` (with its default deleter), and nothing else: the
compiler has no owner type of its own, so overloads, templates, deduction, traits, layout, destruction and the C++
guarantees are UniquePtr's (docs/stdlib/uniqueptr.md). `Item^` and `std::UniquePtr<Item>` are one type. Deleters and
arrays keep their library names (`std::UniquePtr<T, D>`, `std::UniqueArray<T>`). It is for reading,
`std::Vector<Item^>` over `std::Vector<std::UniquePtr<Item>>`, and it is no built-in type: Rust's `~T` was replaced by
the library's `Box<T>` because a type built into the compiler (its own deref, move and drop, no allocator parameter,
no methods or impls of its own) made library pointers second-class. That lesson is about where the type lives, not
the spelling; Swift's `[T]` and `T?` are sugar printed back as sugar.
- **Grammar.** `^` is a declarator beside `*`, `&` and `&&`, with the same rules for `const`: `const Item^` owns a
  const Item, `Item^ const` is a const owner (`Item^ const&` for a parameter), `Item^*` a pointer to an owner.
- **A range for's `const Item^&`.** A loop variable `const Item^&` over elements that are `Item^`, const or not
  (`for (const Item^& item : this.items)` in a const function), refers to the element itself: the two owners have one
  layout, so no owner is made or converted, as a `const Item*` reads an `Item*`'s object. The
  parser writes it as `::std::UniquePtr<T>`. It is the declarator only where what follows cannot start an operand: not
  before `(`, a literal, a unary operator, `sizeof`, `new`, `this`, `true`, `false` or `nullptr`, so `a ^ (b)` and `x ^
  3` stay exclusive or. A name may follow (`Item^ item;`); where a type is only tried (a template argument, a cast's
  parentheses) `a ^ b` is then no type and is read again as an expression; as a statement, `a ^ b;` is a declaration,
  as `a * b;` is. There is no functional cast through `^` (`std::UniquePtr<A>(p)` keeps the long name, as C++ has no
  `T*(x)`). Imported C headers keep `^` as exclusive or.
- **Printing.** Errors and the language server's hover print `std::UniquePtr<T, std::DefaultDelete<T>>` as `T^`, and
  so does an error's `(in ...)`, which names the function as the program writes it (`(in owned(Item^&))`, `(in
  sum<int32>(const std::Vector<int32>&), requested by main())`, `(in a lambda in main(), line 29)`), never by its IR
  name. An error in an instantiation is followed by a note per step of the chain that asked for it, innermost first,
  at the requester's statement (`path(line): note: in instantiation of inner<int32>(int32) requested here`, as C++
  compilers' "required from here"; the first 8 and the last 4 of a longer chain). Qualified names (the IR's, debug
  information's) keep the class's own, so the IR does not change. The debug information names the class `T^` (its
  identifier stays the qualified name), so Visual Studio's Watch and Locals show `Item^` as the type (docs/debugging.md,
  "Values in Visual Studio"); its evaluator reads `^` in an expression as C++/CLI's handle, so a cast to `Item^*` does
  not evaluate there.

### 21. Placement new over const objects
A placement new ends the object in its place and starts another there.
- **Over an object declared const: an error.** A const local, a parameter taken by value, a const global or static, a
  member or element of one, where the place visibly names it: `new (&limit) i32(4)`, `new (&pair.b) i32(7)`, `new
  (&table[1]) i32(10)`, `new (table) ...` for a const array. "a placement new over 'limit', which is declared const: a
  const object is never replaced". A const object's value may be folded where it is read, and its storage may be
  read-only; C++ makes replacing one undefined ([basic.life]/10). A reference names an object declared elsewhere and is
  not visibly const; neither is anything reached through a pointer.
- **Over an object with const or reference members: allowed, replaced transparently** (C++20's [basic.life]/8 without
  its exceptions): the old name, an old pointer and an old reference reach the new object, its const members' and
  references' new values included. kpp has no `launder`; the code generator never assumes a const member or a
  reference member unchanged across a placement new (no invariant loads, no folding of a member's value from its
  initializer).
- **Through a pointer, const_cast's included: allowed, as in C++.** The containers of const elements construct into
  their storage through a `const T*` ("The core language", pointer conversions), and `new (const_cast<T*>(view))
  T(...)` over an object not declared const is C++'s rule. Over one declared const it is undefined. Not built: a debug
  check that the address is not in read-only memory.

### 22. A grammar without name lookup
kpp parses every file before any name is known (section 2), so where C++ needs to know whether a name is a type or a
template, kpp decides by syntax alone and the resolver rejects what does not fit, never reading it another way ("The
core language", "Grammar parseable without name lookup").
- **`a * b;` is a declaration.** A statement of a name, `*` (or `&`, `&&`, `^`) and a name, then `;`, `=`, `{`, `(`,
  `,` or `[`, declares the second name, a pointer to (reference to, owner of) the first. With `a` a variable it is an
  error ("'a' is a variable, not a type"), never a product whose value is dropped; `a b;` the same.
- **A type's name is no value anywhere.** Where a value is written, a name that finds a type, a namespace, a concept or
  a template without its arguments is an error: "'Number' is a type, not a value". The parentheses or braces after it
  make an object of the type (`Number(5)`, `Point{1, 2}`), and what takes a type or a value takes its name: sizeof,
  alignof, alignas, typeid, nameof, and a reflection's list (`members(Point)`).
- **A variable's name is no type anywhere.** Where a type is written, a name that finds a variable, a parameter, a
  function, an enumerator, a concept, a namespace or a template without its arguments is an error naming the place: a
  class's base ("a class's base is a class"), an alias or a typedef, a function's result, a cast's target, a
  new-expression's type, a template's argument, as a declaration's above. Only sizeof's and alignof's operand reads it
  as the variable (`sizeof(prefixes)`, `sizeof(nums[1])`): the parser marks that operand, and nothing
  else turns a variable into its type. A subscript there is an element of the variable, an array's or a pointer's, or
  what a class object's operator[] returns for that index (`sizeof(channels[0])`); where that has no type (an operator[]
  that is a template, deduces its result or is not const for a const object) it is an error that names the expression to
  write, `sizeof channels[...]`. The converter writes a macro whose body is a type's name (a name the program declares
  or names as a type and never as a value) as an alias, `using CHAINABLE_OBJ = SQCollectable;`. The declaration's own
  initializer, which the parser makes of `T x(args)` and which shares its type, keeps the declaration's type (`Lock
  Lock(&x);`: the name there finds the local, declared before its initializer, [basic.scope.pdecl] 1). A data member's
  own type names what is around its class in the same way (`OnUpdateFunc* OnUpdateFunc = nullptr;`, `Box<Value> Value;`,
  as clang and MSVC read it; gcc refuses it, -Wchanges-meaning, as [basic.scope.class] makes it ill-formed, no
  diagnostic required); anywhere else in the class the name is the member, in a declaration before it too. Whether a
  base makes a class polymorphic (the struct rule) is read from the bases' scopes, so a struct walked before its base's
  base clause is checked the same.
- **`T(x);` is an expression**, a temporary T made from x (C++ declares x there), and so is `typename T::Type(x);`.
  Parentheses in a declarator only group: `i32 (*twice)(i32)`, `i32 (&row)[4]`; `i32 (x);` is the expression `i32(x)`.
- **No chained comparisons without parentheses.** A relational operator with a relational operand, or an equality
  operator with an equality operand, is an error: `a < b > c` (C++'s `(a < b) > c`, a template-id to a reader), `a <
  b < c`, `a == b != c`. Parenthesised, or a relational inside an equality (`a < b == c < d`), it is as C++. kpp's own
  sources only: the converter's C++ input keeps C++'s reading.
- **`a < b >> c` needs parentheses.** A `<` whose list a `>>` closes reads two ways, C++'s comparison with a shift (`x
  < (y >> 2)`, with x a variable) and the template-id below (`x<y> > 2`, `>>` split into two `>`). Like a chained
  comparison it is an error naming both, never a guess: write `x < (y >> 2)` or `x<y> > 2`. Not when the arguments can
  only be types (`v<const T*>> 1`), and `>>` still closes nested template arguments (`Vector<Vector<i32>>`, in a type
  or in an expression's template arguments, and a list opened inside another list's argument: `EnableIf<!isSame<T, A>
  && !isSame<T, B>>>`). The converter writes such C++ as `x < (source->width >> (mip + 1))`, but not after a class
  template's or an alias template's name, whose `<` C++ reads as its template arguments however it is spaced.
- **Template arguments by the token after `>`** (C#'s rule). In an expression, `name<...>` is a template-id when the
  token after its matching `>` is `(`, `::`, `{`, `)`, `,`, `>`, `;`, `]`, `.`, `->`, `...`, `>>`, `}`, `:` or the
  end, or a binary operator that cannot start an operand (`==`, `!=`, `&&`, `||`, `?`, `/`, `%`, `|`, `^`, `=`, `<`,
  `<=`, `<<`, `<=>`); so `f(a<b, c>(d))` is a call of the template a, and `f(a < b, c > d)` passes two comparisons. An
  argument that can only be a type (`v<const T*>`) makes it a template-id whatever follows; one with `&&` or `||` at
  its top level makes it a comparison (the converter writes such an argument of C++'s in parentheses, `Condition<(a ==
  b && c == d)>::test()`). With the comparison chains an error, the guess can never pick a silent wrong reading: `a < b
  > c` is an error either way. A `<` after the name of a constant parameter of a template being parsed, which is no
  template, compares whatever follows: `Conditional<N < 0, First, Conditional<N == 0, Second, Third>>` with
  `template<i32 N>`; so does one after a constant that a block being parsed declares, `Helper<NEXT < Count ? NEXT : 0,
  Count>::sum(v)` after `constexpr i32 NEXT = At + 1;`. A `>` or `>>` in brackets of an argument is an operator, as in
  C++: in parentheses, `[...]`, the braces of a value, a lambda or a requires-expression (`Pick<requires { requires N >
  3; }>`).
- **The most vexing parse, by scope.** In a body `T x(...)` is always a variable, `T x();` too (value-initialized,
  where C++ declares a function); a body declares no function. At namespace and class scope `T f(...)` is always a
  function, and a variable there is written with `=` or `{}` (`Widget global{1, 2};`). kpp's own sources only: the
  converter's C++ input keeps C++'s guesses, and the converter writes namespace- and class-scope objects `T x{args}`.
  In that input an argument that starts as no parameter does makes an object, as C++ reads it: a lambda (no parameter
  starts with `[` but an attribute's `[[`), `new`, `sizeof`, `alignof`, a prefix operator (`++steps`, `-1`, `&` before a
  name), and names with operators between them, `Width * Count * 2`. At namespace scope, so do names followed by a call,
  `NAME(...)` up to the `,` or `)` after it, where the list ends the declaration (`static const Span<const char *>
  words(words_data, ARRAY_SIZE(words_data));`, a macro the input leaves unexpanded): as parameters, the call would be a
  parenthesized name. Names alone make an object where each is a variable, an enumerator or a function, a static data
  member's definition too (`const Style Widget::bold(WIDE, Mode::Bold);`), whose names are looked up in its class first.
  A body's `extern` declares a function whatever its parameters, since an extern takes no initializer, and the converter
  removes a C++ one: it names the program's function, which kpp sees from every body. A typedef's declarator is a
  function type wherever it looks like one (`typedef i32 Local(i32, i32);` in a body), and one with an initializer is an
  error: what its parentheses hold read as a value (`typedef i32 F(i32(x));`, whose parameter C++ reads as `i32 x`). A
  C++ declaration that C++ reads as a function and kpp as an object, every argument readable as a parameter (`Guard
  guard(Lock(mutex));`, in a body or outside one), is an error of the conversion: C++ makes no object there. So is a
  statement in which C++ declares a variable and kpp makes an object of one (`Lock(mutex);`, a new Lock named mutex).
  A function's parameter whose type names a variable is an error, so `Box box(four);` at namespace scope is "'four' is
  a variable, not a type", never an object.
- **Parenthesised declarators.** A statement's `T (*name)(...)`, with any run of `*`, `&`, `&&`, `C::*` and
  cv-qualifiers before the name, declares after any type; so a call of a call, `f(*p)(x);` and `f(**p)(x);`, reads as a
  declaration and is a compile error when f is no type (a grammar without lookup cannot tell them). Nested parentheses
  (`(*(*name))(...)`) and a following `[` or `=` declare only after a keyword's, a number type's
  (`f32 (*rows)[4] = grid;`), a local type's, a qualified or a template name's type: `f(*(p))(x);`, `row(*p)[0] = v;`
  are calls, and `A::f(*p) = x;`, `f<T>(*p)[i] = x;` declare p, an error where A::f or f is a function, whose name is no
  type. The call is written `(A::f(*p)) = x;`, and another type's declarator after the type's qualified name,
  `::uint (*tris)[3] = nullptr;`, as the converter writes C++'s. A parameter's name in parentheses, `It(hint)` before
  a `,`, `)` or `=`, is its name, as C++ reads it where the name is no type; where it names a type there (a class, an
  alias, an enumeration, a template's type parameter, a number type), C++ reads an unnamed parameter of a function
  type, and it is an error.
- **`(T)(x)` before a postfix operator.** A parenthesised name before a parenthesised operand is a call to the parser,
  which the resolver makes the cast `T(x)` when the name is a type's. Followed by `.`, `->`, `[`, `(`, `++` or `--` it
  is an error that asks for `T(x)` or `(T)((x)...)`: C++ casts the whole postfix expression there, `(T)((x).m)`, where
  the parser would apply the postfix to the cast. Casts one after another, `(u64)(u32)(x)`, read as in C++, three or
  more too, and so does a cast to a type written with a keyword, a `*` or a number type's name (`(i32)(box).value`).
  Before a postfix operator casts one after another read as in C++ when the last name is a number type's
  (`(Box)(i32)(item).kind`), and are the same error when it is another name (`(Box)(Count)(item).kind`). The converter
  writes C++'s reading out, `(T)((x)->m)`, after casts one after another too, `(T)(U)((x)->m)`. A parenthesised type
  with template arguments before a lambda casts the lambda, `(std::Function<i32(i32, i32)>)[](i32 w, i32 h) -> i32 {
  ... }`, as C++ does: there a `[` starts a lambda when its `]` is followed by the lambda's body, its template
  parameters, or its parameters and then its body, `->` or a specifier; otherwise it is a subscript,
  `(Table<i32>::steps)[i](4)`, `(Table<i32>::limits)[i] < 5`. A name alone casts the lambda where that can be no
  subscript, `(Allocator)[](i32 size) { ... }`: its brackets are `[]`, `[=...]`, `[&]` or `[&, ...]`, or no `->` follows
  its parameters, as one could the call of an element, `(handlers)[i](x)->y`. A name alone before `++` or `--` casts the
  increment's result when a name, `::` or `this` follows, `(Page)++count`, as nothing after a postfix increment is one.

Default arguments add up over a function's declarations in one file, as in C++ ([dcl.fct.default] 4), with a
difference that order independence makes: each declaration has them all, so a call before the declaration that adds
one sees it (C++ rejects that call). A redeclaration of a template adds none, as in C++. Declarations in two files do
not add up: a call that needs both is a compile error. Once they add up, a parameter after one with a default argument
has one too or is a pack, else it is an error at that parameter, as C++'s "missing default argument". A std::Text
parameter, the last, takes the remaining arguments and needs none; a lambda's are checked as it is parsed, its one
declaration.

### 23. Named return elision is guaranteed
C++ allows a compiler to build a returned local in the caller's result (NRVO) and lets it copy or move instead; kpp
always elides, so that what a return costs, and whether it runs a constructor, does not depend on the optimizer or the
build.
- **The rule.** When every `return` of a function returns the same local variable, that variable is built in the
  caller's result: no copy and no move, in debug and release alike, and its class need not be copyable or movable.
  "The same" is one declaration, not one name (two blocks' `T a; return a;` are two); the variable is automatic (not
  static, thread_local or extern), not volatile, not a reference, a structured binding, a catch parameter, a `when`
  declaration absent in the configuration or declared `alignas` (the caller's object has its class's alignment), and
  of the function's result class or closure type, cv ignored (`const T t; return t;` is elided; with `auto` the
  deduced type is compared, in each instance of a template or a generic lambda its own). The returns of a lambda or a
  local class in the body are their own functions'. A function with no return of it, or one that can fall off its
  end, has none. Every return naming the variable lies in its scope, so that scope covers them all.
- **Otherwise** `return name;` of a local, a by-value parameter or an rvalue reference (`M&& m`), the name possibly
  parenthesized, is C++'s implicit move ([class.copy.elision]/3): the name is an rvalue first, so the object is moved,
  never copied when it can be moved, and only where no constructor takes that the lvalue it is (`T(T&)`); a lambda's
  capture is the closure's member and is copied. `throw name;` moves likewise when no try block lies between the throw
  and the variable's scope. A function returning an rvalue reference
  given an lvalue of its type (`i32&& f(i32&& x) { return x; }`) is an error, as in C++20 (C++23's P2266 is not taken).
  A const local returned as another class binds the copy constructor through `const T&&`, as in C++.
  `--return-copy-warnings` (off by default) names each return that copies or moves, and why.
- **Lifetime.** The variable's object is the caller's: leaving its scope without returning (a loop's iteration)
  destroys it there, a throw after it is built destroys it in the result, and a return of it destroys every other
  local and leaves it built.
- **How it is built.** The rule is the resolver's (`GlobalScope::namedReturnVariable`: a function's, or a body's given
  its result type and the template arguments it is typed under, which codegen asks for each instance's typed copy and
  each lambda's operator); codegen builds the variable at the result's address (its debug variable there; a result
  that comes back in registers is a class copied as bits, with no constructor to skip) and skips its destructor on the
  return path alone; kpp's inliner inlines no function whose result is returned in memory, so it never meets the
  variable.
- **At compile time** the interpreter's `return v;` of the variable is the result, as at run time: no copy or move
  constructor runs, v is destroyed once, with the result, so a class that cannot be moved returns by name in a
  constant expression as well, and a template's variable is decided under the evaluation's arguments. An address of v
  the evaluation took while it filled v (an element's through `operator[]`) names v's place in the callee, which ends
  at the return: a read through it, or a comparison of it, is then no constant, as C++'s constant evaluation rejects a
  pointer to an ended object, never an answer other than the program's.
- **A class argument by value:** the caller builds the parameter object (a temporary argument is it), and it is the
  caller's until the call: an exception before the call (a later argument's evaluation, a default argument, a
  throw-expression among the arguments) destroys it there, as C++ destroys the parameter objects of a call that does
  not happen. From the call it is the callee's, which destroys it at its end or when an exception leaves it (MSVC's
  rule, kpp's on every target). A member assigned through an `operator=` that takes its class by value (copy and swap)
  gets a copy of the source's member, never the member itself.

### 23a. Safe navigation `?->` and the Elvis `?:`
- **`a?->b`** runs what follows only when a is set. Everything after a `?->` in the postfix chain belongs to it:
  members, calls with their arguments, subscripts (`a?->b->c`, `a?->f(g())`: g is not called when a is not set).
  Parentheses end the chain.
- **When a is not set:** a pointer result, raw or a class with `operator->` and a bool conversion (UniquePtr, `T^`,
  SharedPtr), is null; a bool result is false; a void call does nothing; any other result makes the whole expression
  `Optional<T>`, so `i32 s = t?->engine->power;` is a compile error and `i32 s = t?->engine->power ?: -1;` works: `?:`
  on an Optional gives its value or the right side. Classes too: `t?->name` is `Optional<String>`; an Optional result
  stays one Optional (it is a class with operator-> and a bool conversion).
- **The result is always a value**, of the unqualified type, never an lvalue: `a?->x = 3;` is an error, and a function
  giving `T&` gives a T, copied (inside the Optional too). `void` is fine as a statement. A type that cannot be copied
  is an error at the `?->`.
- **As a statement**, its value unused, `a?->f(...);` gives nothing: f runs when a is set, no Optional is built and
  nothing is copied; so each `?->` after it in the chain (`a?->b()?->f();`).
- **Left of `?->`**: a pointer, or a class with `operator->` and a bool conversion (`T^`, Optional).
- **`a ?: b`** is `a ? a : b` with a evaluated once, typed as that conditional is, so an lvalue when both are lvalues
  of one type. A class object that a makes, `find() ?: other`, is held until the end of the full expression, and what
  the conditional gives is moved from it. `c ?::x : y` is C++'s conditional.
- **How it is built.** The parser writes them as ConditionalExpr: `(a) ? held : b` and `(a) ? held->b : default`,
  where the parenthesis (ParenExpr::holds) evaluates a once and HeldExpr is its value, so that whatever walks an
  expression walks them with no case of its own; a chain's `?->`s nest. The walker types a `?->` of a value as
  `Optional<T>` (Walker::safeNavigationOptional), so the code generator builds the Optional from the taken branch and
  the default is the empty one; `o ?: b` of an Optional o and a b of another type becomes `(o) ? *held : b`,
  Optional's operator*. `a?->x = 3` is an error whatever x is, an Optional's operator= too. Both are constants when
  their operands are. kpp's own sources only: the converter's C++ and C keep the nodes they had.

### 23b. Required `override`
Every function that overrides a virtual one says so, at the in-class declaration (an out-of-line definition cannot
say `override`). A class template is read per instance, each one that something looks into, called or not, as a virtual
call reaches a member no walk does. Exempt: destructors (below). `final` alone says `override` too. The check is per
instance: in a class template whose base is its parameter, a mixin over polymorphic or plain bases, each instance
overrides or not by its argument, and the error is at the instance that overrides without saying so or says
`override` of nothing, naming it: "g says override and overrides no virtual function in Mixin<Bare> (one that
overrides in some instances alone says `override(condition)`): remove `override`". An unmarked one is "g overrides a
virtual function: write `i32 g() const override`, not `i32 g() const`" (", in Over<Base>" for an instance's).
`virtual` beside `override` stays allowed. An instance's errors come from the loop over the class instances (the one
that checks their static_asserts), not from a walk: while there is one, a compile server's build looks for them all
again. A class that a function template's code declares, or a class template's member function, a lambda there too, is
read in each instance of that code, by the instance's walk.

**`override(condition)`** is for a function that overrides in some instances alone, as `noexcept(condition)` is for
one that throws in some: `override` in an instance where the constant is true, and nothing said where it is false.

```kpp
template<typename T>
class List : public T
{
public:
  virtual i32 collect(i32 n) const override(std::isBaseOf<Collector, T>) { return n + 1; }
};
```

- Where it is false the function is what it is without the word: with `virtual` a new virtual function, else a plain
  member function, which gives its class no vtable and which a derived class's function of its name hides.
- The condition says what the bases do and decides nothing. In each instance the program names, and in a class of no
  template, it is a constant that is true exactly where the function overrides a virtual one, else an error:
  "`override(std::isBaseOf<Collector, T>)` is false in List<Other>, where collect overrides a virtual function". So
  whatever asks whether a function is virtual asks the bases: saysVirtual(d) is what its own words say of every
  instance, Impl::virtualIn(f, t) what holds in class t, and the check alone evaluates the condition
  (Impl::checkOverrideCondition).
- It is any constant, naming the class's parameters, `This` and the class's constants: a trait, a concept, a
  requires-expression.
- It goes on a member function where its class declares it. On any other function, a constructor, a destructor
  (virtual with its class, below), a member function template or a definition outside the class it is a parse error,
  as a second `override` is.
- The conversion writes it, as C++ says nothing of such a function (FileConverter::overrideOfInstances). Where a base
  is a template's parameter or chosen by one, the instances the program names tell whether the function overrides: in
  each of them, `override`; in some alone, `override(std::isBaseOf<Collector, This>)` with the classes that declare
  the function, if an instance derives from one exactly where the function overrides. Otherwise nothing is written,
  and the compiler's error names the instance.

`final` closes as in C++. A function overriding one a base says `final` is an error, whatever it says itself, a class
template's at its instance ([class.virtual] 4): "f overrides Base's, which is final (line 9): rename it, or remove
that `final`". So is a class deriving from one said `final`, or from one whose destructor is (its own destructor,
written or not, would override that one): "FromSealed derives from Sealed, which is final (line 7): remove that
`final`, or derive from another class".

An override returns what each function it overrides returns, as in C++ ([class.virtual] 8): the same type, or a
pointer or reference of the same kind (both pointers, both lvalue or both rvalue references, of the same cv
themselves) to that one's class or a class derived from it, cv-qualified as that one's or less. Anything else is an
error, a class template's at its instance: "id returns i64 and overrides Base::id, which returns i32 (line 4): an
override returns the type the function it overrides returns, or a pointer or reference to a class derived from the
class that one does".

**A polymorphic class's destructor is virtual.** A class with a virtual function, its own or a base's, has a virtual
destructor, written or not; `virtual ~X()` stays allowed and says nothing more. A non-virtual destructor has no point
there: `delete` through a base of such a class is never undefined behaviour, and a destructor needs no `override`. A
deliberate difference from C++.
- One test, Impl::hasVirtualDestructor: written so, a base's, or the class polymorphic and not marked
  [[foreign_vtable]] (its own or a base's). The checker reads it (`~X() override` over such a base overrides, an
  override's noexcept, the traits), the evaluator's `delete`, and codegen's vtable.
- The slot, where no base has one: a declared destructor takes it where it is declared, as one written `virtual` does,
  so the word changes no layout; an implicit one after the class's own virtual functions. The functions declared
  before it keep their slots, so a C table of them still matches.
- Such a destructor, virtual only by this rule, is trivial when it does nothing (implicit, every base and member
  trivially destructible): isTriviallyDestructible<Shape> is true, as C++ answers for the class it reads, so code that
  skips a trivial destruction skips one that does nothing. One written `virtual`, the class's own or a base's, is not
  trivial ([class.dtor] 8), as in C++. A deleted one's slot is null, as a pure function's, a derived class's too.
- An override that may throw of such a destructor, noexcept as its class's parts make it, is an error ([except.spec]
  4), as for one written virtual: the base says `noexcept(false)`, or the override does not throw.

**`[[foreign_vtable]]`**: on a class it says an outside ABI fixes its vtable (COM's IUnknown and its interfaces,
declared with no destructor, as COM objects are released). It gets no destructor there, and `delete` through a
pointer to it is an error ("Device has [[foreign_vtable]] (from Unknown): its vtable has no destructor, so delete
cannot destroy it: release it the way its ABI says"), so the rule's safety holds. The mark is inherited, so a
generator writes it once, on IUnknown, and its interfaces have it, and so does a kpp class implementing one. Such a
class may declare a virtual destructor, its slot after the interface's functions, and then be deleted through itself:
an IStream implementation whose Release does `delete this`.

### 23c. Required `this.` and `This`
A member is named through the class, so that a new local or global never changes an existing line.
- **`this.x`** for an instance's data members and member functions (`this.f()`). `this` is a reference everywhere
  (23d).
- **`This`**, a type keyword (after Rust's and Swift's `Self` and PHP's `self::`): the class lexically enclosing the
  code. In a class template it is the current instance (`Vector<T>`, the arguments not repeated); in a base class it
  is the base, never the class deriving from it; in an enum's methods the enum (`This::North`), and in an enumerator's
  value, which is in no method, the class around the enum (`enum { Value = sizeof(This::test((From*)nullptr)) - 1 }`);
  it works in a static member function. The token stays an identifier, and the unqualified lookup binds `This` to the
  class around the code as its injected name would be (so `This::x` is a qualified member name: hover, go-to-definition
  and rename go through it); in kpp code nothing may be named `This` ("`This` is a keyword: it names the class the code
  is in"), and outside every class it is "`This` names the class the code is in, and this code is in none". Imported C
  keeps it a name. In the class's own base clause `This` names the class too (CRTP, `class Widget : public
  Counter<This>`; a class template's current instance, `Counter<Gadget<T>>`): the base clause is looked up outside the
  class, so the indexer marks each `This` written there, under a decltype or an operand too, with the class, and the
  type lookup takes the mark first. A static member of the class around it is named there by that class's name (`class
  Side : public Row<Shape::sides>` in Shape), and the bare member error's fix says so. `This::kind` is named through the
  type `This`, so it reads as the class's name would. Nested, local and out-of-line code, member templates, operators, hidden friends and a static's initializer
  all name their class so.
- **Statics** are `This::count` or `Train::count`. `this.count` of a static is an error (Rust's rule: it is no value of
  the object). A static or a friend function has no object: a data member named in one, which C++ allows in an
  unevaluated operand (`sizeof id`), is named by its class too, `This::id`, the bare member error's fix saying so, and
  `this` there is an error, as in C++ ([expr.prim.this] 3). Called by its class's name, `Reader::read(1)`, a function
  that is called on an object needs one: outside the member functions of Reader and of the classes derived from it, in a
  static function and in a default argument the call is an error ([over.call.func] 3), under `sizeof` too, and a
  requirement that writes it is not met. A name of static and non-static member functions named bare is `this.f` where
  it is called, which calls either, and `This::f` where it is a value, not called (an argument, an initializer, `&f`):
  C++ makes no value of a non-static member function's bare name, so the value is a static one's, the one of the type
  wanted ([over.over]). Outside the class it is no value either ([expr.prim.id.general] 3): `&Reader::plain` is a
  pointer to a member. Such a pointer's type chooses among the functions that are called on an object, member function
  templates too (`i32 (Reader::*f)(i64) const = &Reader::read;`), a function pointer's among the static ones. Nothing
  points to a function that is called on an enumeration's value.
- **Nested types and enumerators** stay bare; `This::State` works too.
- **A bare name is a local, a parameter or a global, never a member**, so that saying just `speed` is clear. `void
  setX(i32 x) { this.x = x; }` is the form, with no warning for the parameter beside the member. A bare name that would
  find only a member is the error "speed is a data member: write `this.speed`, not `speed`" ("write `This::count`, not
  `count`" for a static). A bare name with a member and a global of its spelling is the global, and no error (the
  lookup is made again outside every class around the code, Walker::bareMemberRule). A member that the class has by a
  using-declaration is one too, also through a base's own (`using Base::count;` of a Base with `using Root::count;`).
  What `using T::count;` names in a class template, each instance tells, and the error is the instance's.
- **Where it does not apply** (a constructor's `:` list always means this object): the member a member initializer
  names (`: speed(speed)` is the member from the parameter), `using` declarations, and the types in declarations. The
  initializer's arguments, default member initializers and lambda bodies are code and need `this.` or `This::`. So are
  default arguments, which need `This::`: they have no object, as in C++ ([dcl.fct.default] 8), each call evaluating
  them in its own function, and `this` in one is an error. "The types in declarations" are those where `this` is no
  value: a parameter's type, a data member's type and a function's leading return type keep a bare name as the member
  (`char bytes[limit];`, `decltype(limit) f();`). A trailing return type is code, where `this` is in scope: a bare
  name there follows the rule, as in the body. A requires-expression follows the rule too, as the code around it does:
  the global, or the error, never a requirement silently unmet. Which names the rule takes is a mark the parser's last
  step sets (QualifiedName::requiresThis), because the evaluator meets a name in an array bound or a template argument
  before the walk has been there; every reader of the name applies it: the walk, the evaluator, a template argument
  and a constant the parser read as a type (`Box<limit>`, `sizeof(limit)`).
- **Whose code:** all kpp code, programs, the stdlib and libraries. Imported C and C++ headers are exempt, so C++
  libraries stay usable.
- **Converting code:** `--this-pointer` keeps C++'s `this` (the pointer, a bare name a member) in the program's own
  files, for the warnings that convert from it: `--this-warnings` lists each unqualified name that finds a data member
  or a member function of a class, "x is a data member: write `this.x`, not `x`" ("a member function"; a static
  member's "a static member: write `This::x`, not `x`"), the editor's quick fix reading the fix from that last clause,
  and "(a bare x will be the one around the class)" for a name with a global of its spelling, which would silently
  change. Not warned: a name that finds a local or a parameter first, types, enumerators, nested classes, the name a
  member initializer initializes, and a name inside a parameter's, a data member's or a function's leading return
  type. Each name is listed once per line, whichever walks reached it. `--this-pointer` keeps the order of a class's
  members too: where the class is not complete ([class.mem.general] 7: outside function bodies, default arguments,
  default member initializers and noexcept-specifiers) a bare name finds no member declared further down, but its bases'
  or the declaration around the class. In kpp a class's members have no order, so `--this-warnings` lists such a name
  where its bare form would be the member, a type or a name in a declared type: "limit is a static member that the class
  declares further down, where C++ finds the limit around it: write `::limit`, not `limit`". Any other is the one around
  the class as it stands.

**Dependent bases:** an unqualified name in a class template never finds a member of a base that depends on its
parameters (`template<class T> struct D : B<T>`; `B<N + 1>` and `B<sizeof(T)>`, whose argument they compute, too): it is
what the scopes around the class have, the global, as in C++, which looks such a name up where the template is written
([temp.dep] 3); `this.size` reaches the base's member, and a base that does not depend (`B<i32>`) is searched as any base.

### 23d. `this` is a reference
`this` names the object, everywhere, in every kpp file, the stdlib's too; C++ the converter reads and C headers keep
C++'s pointer. `--this-pointer` gives the program's own files C++'s meaning, for the warnings that convert from it
(`--this-warnings`, `--this-reference-warnings`). `auto p = this;` copies the object, as any reference would.
- **Member access is `this.x`**, the only form; `this->x` is the class's `operator->`, as on any object. Required
  `this.` (23c) is this rule's spelling. Visual Studio's debug windows take `this.x` too (its extension:
  debugging.md, "this in the watch window"); VS Code's debugger loads no extension and stays C++'s.
- **`*this` is the class's `operator*`**, an error when it has none, saying "write this": `return *this;` is `return
  this;`.
- **`&this` is the pointer**: `foo(&this)`, `return &this;`, `&this == other`, `delete &this`. `this == other`
  compares the objects through operator==.
- **Lambdas:** `[&this]` captures the object by reference; a copy only as an explicit init-capture, `[copy = this]`
  (any name, used as `copy.x`; `this` itself is not captured then). `[this]` is the error "write `&this`, not `this`",
  as a silent copy would be a gotcha and a C++ habit must fail loudly; `[*this]` is an error too. `[=]` never captures
  the object implicitly; `[&]` captures it by reference.
- **From the end of a member function's parameters on `this` is as the function is** ([expr.prim.this] 3): const in a
  const one, volatile in a volatile one, in its trailing return type, its noexcept condition and its requires clause as
  in its body. `auto first() const -> decltype(this.at(0))` has the type of the `at` that is const, and `requires
  requires { this.size(); }` asks the object that the function is called on. A static or a friend function has none
  there either. In the class's other declarations `this` is the object, not const (`using Container =
  decltype(this.tasks);`).
- **`this` is never null**: `if (this)`, `this == nullptr` and `this &&` are errors.

`this[7]`, `!this` and `this + 1` act on the object, as a reference's do. An enum's methods have `this` as the value.

The parser writes `this` as an implicit `*this` around C++'s pointer (ThisExpr::form 1), so the walk, constant
evaluation and codegen see what `*this` gives them, and `&this` as the pointer itself (form 2), never a class's unary
operator&. `[&this]` is C++'s `[this]` capture. These are errors with their fix: `this->x` of a class with no
operator-> ("write `this.`, not `this->`"), `*this` of a class with no operator* ("write `this`, not `*this`"),
`[this]` ("write `&this`, not `this`"), a `[=]` lambda that uses the object ("write `=, &this`, not `=`"), and C++'s
uses of `this` as the pointer ("write `&this`, not `this`"): returned, stored or assigned as a pointer, passed to a
pointer parameter or through C's `...` (which would take the object itself, silently), cast to a pointer type,
compared with a pointer where no operator of the class takes it, deleted, and the place of a placement new. One
converted to a template's own parameter type is left to codegen's error. The old and new meanings collide (`return
this;`, `f(this)`, `auto c = this;` and `this == other` each mean the pointer in one and the object in the other), so
a file takes one meaning whole, never both.

**Converting code.** `--this-reference-warnings` lists each use of `this` that changes, in the editor's fix form
(23e): `this->` ("write `this.`, not `this->`"), `*this` ("write `this`, not `*this`", saying so when the class has an
operator* that `*this` will call), its address passed, returned, stored, compared or deleted ("write `&this`, not
`this`"), a `[this]` capture (the same), a `[=]` lambda that uses the object ("write `=, &this`, not `=`"), and a null
test, which has no fix to write. It says nothing of a `this.x` already written the new way. The converter's step,
last before a conversion's builds: first required `this.`'s fixes, from `--this-warnings` of each configuration and
platform, applied while a bare name still finds the member (as under the reference meaning one with a global of its
spelling would be the global silently); then `kpp --convert-this-reference DIR...` by each file's tokens: `this->x` as
`this.x`, `this->*p` as `this.*p`, `*this` as `this`, `(*this).x` as `this.x`, `*this.*p` as `this.*p`, a `*this` used
as a condition as `bool(this)`, and every other `this` as `&this` (`[this]` as `[&this]`). The IR before and after is
the same but for names and numbers that carry a token or a column.

### 23e. A fix in a message
An error or warning whose fix is mechanical ends, before any " (design.md N)", with exactly one of two clauses, which
the editor's quick fix reads: "write `NEW`, not `OLD`" ("write `this.width`, not `width`", "write `Direction::North`,
not `North`", "write `i32 g() const override`, not `i32 g() const`") or "remove `OLD`". OLD is the source's text as
written, starting at the message's line and column: the server replaces it only when that exact text starts there.
Notes go before the clause. Among them: required `this.` and its warnings, required `override`, a bare enumerator of
a scoped enum, `implicit` written twice or beside `explicit`, and explicit by default's plain `explicit`,
`explicit(cond)` and braced argument ("Explicit by default").

### 23f. `super`: a class's first base
Every kpp class with a base has the member alias `super`, its first listed base, as if it declared `using super =
FirstBase;` (public): `super::f()`, `super(v)` in a constructor's initializer list, `super::Inner`, `using
super::super;` for the base's constructors, `super::super::f()` for the base's own base. Java, Kotlin, Swift,
Objective-C and Dart call it `super`, C# `base`, PHP `parent::`, MSVC `__super` (which searches every base); with
several bases kpp's is the first.
- Nothing declares `super`: a member alias, a typedef, a variable, a function or a parameter of that name is "`super`
  is built in: it names the first base of the class it is in, and nothing may declare it", as a class's own super
  naming another class would be a gotcha. Another base is named by its own name.
- Being the class's own member, the built-in super hides the one its base has, so `super` is never the grandparent;
  in C++ a class without the alias inherits its base's.
- Its type is the base clause's, named from where the class is, as the base clause names it ([class.derived] 2): a
  member of the class (`struct Derived : Base { struct Base {}; }`) or of its bases never takes its place, and a base
  named like a member two other bases reach is no ambiguity. In a class template (or a class in one) super is named in
  the class, where the template's parameters are, so a name in the first base that the class's scope finds as another
  entity is an error: "rename that member". A full specialization (`template<> class Vec<Real, 3> : math::Vec<Real>`)
  has no parameters and is named as any class is.
- Not for a base that is a pack's expansion (`struct overloaded : Ts...`), and not in imported C. `super` where no
  class around the code has a base is "`super` names the first base of the class it is in, and this code is in no
  class with a base".
- The converter drops `using super = X;` and `typedef X super;`. Where X is the first base (the same tokens, or its last
  name alone, the injected class name) nothing else changes; where X is another class (a second base, a grandparent) the
  class's uses of `super`, in its body and its member functions defined outside it, are written as X
  (`MainGuiWindow::update()`, `using X::Name;` for `using super::super;`).

It is built in the parser (Parser::implicitSuper), so a template's dependent base, instantiation, hover and
go-to-definition treat it as the alias it stands for.

### 24. The compiler's own sources: laid out as Factorio's
The compiler's C++ follows Factorio's layout, one class per file, classes with capital letters (LinkHelper.cpp), and
refactorings that are clear wins are made without asking.
- **Layout.** One directory per component under compiler/src (Resolver, Codegen, Converter, Driver, Lsp), PascalCase
  file names, one class per file where there is a class (`Walker.hpp`, `OverloadResolution.cpp`). A class too large for
  one file is split by topic into files named after it (`WalkerCalls.cpp`, `WalkerOperators.cpp`).
- **Inside a class.** In the compiler's C++: member functions, nested types and statics first, data members last (kpp
  code has its data members first: [code-style.md](code-style.md), "Classes"). In all of kpp's sources: a defaulted
  `operator==` where the comparison is memberwise; no constructor written that the language gives; private data where
  the class keeps an invariant.
- **How a refactoring lands.** A split is a pure move first, pushed alone and checked byte-identical (object code or
  a program's IR), then made into real headers and classes one push at a time, so that other work's rebases stay
  short. The files' line endings stay as they were (resolver LF, codegen CRLF).
- **Decisions are made once.** What the checker decides (an operator's or constructor's callee, a conversion, the
  named return variable, a `when` member) is recorded on the typed tree, per template instance, and codegen and the
  interpreter read it instead of deciding again.

### 25. move, forward and asConst are casts
clang has worked this way since version 15 for std::move, std::forward, std::as_const and std::addressof.
- **The rule.** A call of the library's `move`, `forward` or `asConst` is typed as the cast it is:
  - `move(x)` is an xvalue of x's type;
  - `forward<T>(x)` is T&& with the references collapsed, an lvalue for T = U&;
  - `asConst(x)` is a const lvalue of x.

  The type checker makes no instance for such a call: no record, no copy of the body, no walk. Code generation emits
  the operand's address (`GlobalScope::callIntrinsicOf`).
- **Keyed on declarations, never on a name.** The intrinsics are the library's own top-level function templates of
  those names, of the shape stdlib/core/Utility.kpp and UtilityExt.kpp declare: one type parameter, one reference
  parameter, a reference returned.
  - Lookup and overload resolution run as for any call. So a namespace's own `move` is its function, and ADL's
    non-template `move` beats the library's template.
  - The evaluator's value categories read the callee's declaration as well. Only in a template's own nodes, where the
    walk leaves a dependent call's callee unrecorded, do they fall back to the name.
- **What stays a function.**
  - The declarations stay in the library, for go to definition and documentation.
  - A pointer to one is a function's, though codegen does not take a template's address yet.
  - A call codegen does not inline (`--no-inline`) is a call: codegen instantiates the body then
    (`GlobalScope::instanceBody`).
  - The compile-time evaluator still runs a body through its instance.
- **noexcept.** It follows the declarations, which are noexcept, as std's are: `noexcept(move(x))` is true.
- **`move` of a const object is a warning:** its result is a const rvalue, which the copy constructor takes, so the
  object is copied. It keeps C++'s meaning and says so, except in a template's instance, whose argument may be what
  made the object const.
- **Not built:** addressof, which the library does not declare.

### 26. `debugValue`: what the debugger shows
A type says what the debugger shows with one method the language knows, as `appendTo` (14) is the one it knows for
text: no attribute, one form, the return type saying what it is.
- **The method.** `T debugValue() const`. A type that has it shows in the debugger as what it returns, with that
  value's own view: a number or a String as itself, a Span or a container as its elements, a class as its members.
  One method gives both the line in the watch window and the expansion.

  ```
  // FixedPointNumberTemplate: shows 1.5
  f64 debugValue() const { return f64(this.value) * (1.0 / This::ValuesPerOne); }
  // a container: shows {length=3}, expands to its elements
  std::Span<T> debugValue() const { return std::Span(this.data, this.size); }
  ```
- **A type without it** shows its members, each by its own view: a position needs nothing when its x and y are
  numbers with views of their own.
- **Nothing runs in the debuggee.** kpp translates the body into each debugger's own description, per template
  instance (constants such as `ValuesPerOne` folded), so a view works on a crash dump and every instance the program
  uses has its rule. The body is held to what translates: member reads, arithmetic, comparisons, `?:`, `if` and
  `return`, casts, constants, enumerators, pointer reads, and calls of const member functions without arguments whose
  bodies are held to the same (inlined: the type's own conversion, `return this.toDouble();`; a member's
  `debugValue`); no allocation, no writes, no calls of other functions. A body outside that is a compile error in the
  type's own file, so a renamed member never leaves a stale rule.
- **It follows the code it calls**, as views that call the program could not on a crash dump, would run code at every
  step and may deadlock a stopped program: calls of const member functions with arguments, of static and free
  functions and of function templates are inlined with their parameters bound to the arguments, `if constexpr` takes
  its instance's branch, and an assert is a case of the rule, `assert failed: TEXT` where the code reaches it and its
  condition does not hold. Values the code makes (a construction, `T::fromIndex(i)`) are their members' expressions,
  and a lambda passed as an argument is inlined where it is called; a `[[noreturn]]` end after the cases shows
  `reaches abort()` where none is taken, like an assert. The rules are short: a choice's case is translated knowing its
  condition, so a switch on the same value inside takes its one case; a condition leaves out `!(X == M)` beside `X ==
  N`; parentheses only where precedence needs them.
- **A container's elements come from its own begin() and end():** every class of the program with const begin() and
  end() without parameters gets natvis's loop (CustomListItems): its iterator's members that operator++ changes are
  the loop's variables, its operator== with end() the break, its operator* the item; a pointer iterator steps by one.
  An assert on the way stops the loop where it fails. The class's data members come first, a row each.
- **debugItems() lists a class's children by hand**, where its begin() and end() do what no view may (mark a node
  used, throw on a leaf): a const member function without parameters, translated as debugValue is, a case a Span (its
  elements) or a member that is a class (its expansion) under its condition. A class kpp cannot follow shows its
  members as before, listed with KPP_NATVIS_ELEMENTS=1.
- **It reads a class's static data members** too, globals the program writes (an ID shows its prototype's name
  through `PrototypeList<T>::indexToPrototype[this.index]->name`): the rule names the global as the debug information
  does (the class's instance as the qualifier names it in that instance), and an element of the library's Vector is
  its `items[i]`.
- **It names any member** of its class and its bases, private ones too: the debugger sees every member, and a view
  reads the member itself, not the function that guards it (a view reads its base's `target`, not `get()` with its
  assert). No other function may.
- **Otherwise an ordinary method:** the program and its tests call it.
- **Output.** natvis, in the PDB on Windows: compiler/src/natvis.cpp translates debugValue per class instance
  (docs/debugging.md, "debugValue"): `if (C) return E;` cases and a final `return E;`; members, constants folded under
  the instance's arguments (a constexpr local's too), operators, number casts, a const member function's call inlined
  (the object's own, or a member's); a number, enumeration or pointer, a class member (its view and expansion), a Span
  (pointer and length) or a text view (a `std::String` of literals and values joined with `+`), an enumeration, a class
  pointer or characters (`std::StringView`) returned; casts to enumerations and to class pointers and references.
  Written with the type's own names and conversions: comparisons of classes with a defaulted `==` against named
  constants, `switch`, a `[[noreturn]]` end, a `str()` returning text inlined with its cases, std::Text pieces,
  choices between texts, conversions to bool and to String. A body outside that is an error in every build and in the
  language server's check.
- **Not built yet:** LLDB's and GDB's views (LLDB's formatter bytecode in the binary, or Python where a loop is
  needed; GDB's Python in `.debug_gdb_scripts`); loops in a body (a linked list, a tree: natvis's CustomListItems has
  them, LLDB's bytecode does not); the standard library's rules moved from compiler/src/natvis.cpp into `debugValue`
  methods in the library; a type's `appendTo` that only chains `out << member` becoming its view with no `debugValue`.

### 27. `flags`: a set of named bits
A set of flags is a declaration of its own, as `enum` is, so the names and the type are one thing, not an enum beside
a flags class. Prior art: C#'s `[Flags] enum`, Swift's `OptionSet`, Rust's `bitflags!`, Qt's `QFlags`.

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

- **The declaration** names the type, its storage (u8, u16, u32 or u64; `u32` when none is written) and its flags. A
  flag's bit is the one after the last flag's that was no second name, the first's 0; `NAME = N` gives it bit N by
  hand (for compatibility when a flag is removed), the names after it continuing from there; `NAME = OTHER` names
  OTHER's bit again (OTHER a flag before it) and moves no count. Errors: another storage, a bit outside the storage,
  a bit two names have without `= OTHER`, a flag declared twice, a flag named as a member every set has (Storage,
  fromBits, bits, empty, has, hasAny, set, clear, appendTo).
- **Members:** as a kpp enum's values, the flags may stand in a block of their own with members after it, which are a
  class's (methods, operators, constants, constructors: a default one of its own replaces the generated empty set;
  fromBits never calls it). A named combination is such a constant, not a flag: it has no row in the debugger and
  printing never names it.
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
- **A value of the type is a set**; each name is the set of its one bit (`EntityUsage::SAVED`). `|`, `&`, `^` and `~`
  of sets give a set (`~` within the declared bits), `|=`, `&=`, `^=` change one, `==` compares; a set is true when it
  is not empty, so `if (usage & EntityUsage::X)` reads as a mask test does. `has(set)` (every flag of it set),
  `hasAny(set)`, `set(set)` and `clear(set)` (`set(set, on)` either, by a bool), `empty()`, `bits()` (the storage
  integer) and `fromBits(n)` complete it; no integer converts to a set, and a set to no integer (`(usage & X) != 0` is
  `usage.has(X)`, `(usage & (X | Y)) == 0` is `!usage.hasAny(X | Y)`). All of it is constexpr but set, clear and the
  compound assignments.
- **It saves as its number**: a save keeps its bits, whatever names change, so bits by hand keep old saves loading.
  `fromBits` keeps bits no flag names.
- **Its views come with it** (26): printing it gives the names of the set flags, `OWNED_BY_GHOST | SAVED` (`{}` when
  empty; a bit no flag names as its number, `SAVED | 32768`; a second name never). The debugger shows the same names,
  `Red | Blue | 64` (a chain of natvis views, debugging.md), and a row per name, true or false, with the bits (a type's
  own debugValue replaces the view).
- **How**: the parser writes the class the declaration stands for (spliceFlags, as a test's code): the set in a
  private `__kpp_bits`, each flag a `static constexpr` set located at its name, the operators and appendTo written for
  it (ClassDecl::flagBits tells the debugger's view its flags). The formatter formats it as a kpp enum.

### 28. Test coverage: kpp's own probes
Coverage is a native feature of kpp, where C++ needs third-party tools: kpp's codegen writes the probes (not LLVM's
source-based coverage, not SanitizerCoverage), one byte per probe set to 1, conditions' outcomes recorded, shown in the
editors.
- **The switch.** `kpp --coverage` (a configuration's `argument("--coverage")` in build.kpp) and the constant
  `config::coverage`. Without it nothing changes: no probe, no table, no runtime file, the IR as before. With it kpp
  inlines no trivial function (an inlined body would count as its caller's), a compile server generates the program in
  full each build, and `--sanitize thread` is refused (the probes' stores are races to ThreadSanitizer).
- **What is counted.** The functions of the program's own files: not the standard library's, not a C header's, not a
  file kpp adds, not test code (a test's body, a test function or class: what the tests cover is the rest). Per
  function: its entry; each statement, by regions (a run of statements entered only at its first: a new one at every
  block and after every statement with a call, so a statement after a call that threw is not counted as run); each
  condition's true and its false, the condition of an if (its missing else is its false: the part of an if not
  handled is covered too), of a loop, of a ?:, and each operand of && and || (an operand never evaluated has
  neither); a switch's missing default. Not counted: an assert's condition (true whenever the program is right), a
  global's initializer, a constructor's member initializers, what the compile-time interpreter runs, code a false
  `when` or `if constexpr` dropped (none in the totals). A template's instances and a function's copies count together
  at their places in the source.
- **How.** Each function's probes are a byte array of its own, `@"kpp.cov.<function>"`, and its region map a constant
  beside it, both in the shared declarations; module 0 defines `kpp_coverage_entries`, the table of them all, by name
  (Codegen/CoverageProbes.hpp has the map's format). A probe reads its byte and writes it only when it is 0, as a store
  each time makes threads that run the same code write the same cache lines again and again; a condition's probe is a
  select of its two bytes; the body's first statements share the entry's probe. The runtime is one more source file,
  `<coverage>.kpp` (compiler/src/coverage.cpp).
- **Collected.** The test runner writes it after its summary: `--coverage FILE` (- for stdout), else
  kpp-coverage.json. Under `--jobs` each worker sends what a test set, after the test, to the first process, which
  writes it all. A program without the runner writes it at its exit, to KPP_COVERAGE_FILE or kpp-coverage.json, and
  `--coverage-file FILE` sets where a run writes it when neither the runner's `--coverage` nor KPP_COVERAGE_FILE says.
  One JSON line per file: its hash (64-bit FNV-1a of its bytes with the offset kpp's hashes use, 1469598103934665603:
  an editor tells a source changed since the run), `lines` ([line, 1 all ran | 0 none | 2 some]), `statements` and
  `conditions` with their places (line, column, last line, the column after), `defaults`, `functions`; then a summary,
  and a line `coverage: lines 72.7% (8 of 11), conditions 54.5% (6 of 11), functions 100.0% (2 of 2)` (a condition's
  two outcomes and each default counted; never rounded up).
- **The coverage configuration:** every build.kpp project has a third built-in configuration, coverage, debug's with
  `--coverage` and `--coverage-file` naming the project's kpp-coverage.json ([build.md](build.md), "Targets and
  configurations"); Visual Studio's extension watches that file in the folder of a .kpp document's build.kpp and shows
  a run's coverage as it is written.
- **Which tests ran it:** the runner's `--coverage-tests N` (10 by default, 0: the run as a whole): each place (a
  statement, a condition's true and its false, a missing default, a function; a template's instances share theirs, so
  a test counts once) says how many tests ran it and the N lowest-numbered of them, a test's number its place in the
  run's order (the one `--list` prints, the same in every process); a first line `{"tests":[...],"limit":N}` names
  them. The probes are read and cleared after each test. Under `--jobs` a worker sends its places after each job and
  the first process adds them up: each test runs in one process, so the counts are exact, and the lowest N of every
  worker's lowest N are the run's lowest N, whichever finished first. Visual Studio's Quick Info: "run by 37 tests, the
  first 10: ...", a condition's "true in ... / false in ...".
- **Tools.** `kpp --coverage-merge FILE... -o OUT` adds runs' coverage up and keeps the lowest N tests by the tests'
  order across the files (a source of another hash in two files is an error: two versions do not merge); `kpp
  --coverage-export lcov FILE... -o OUT` writes lcov's tracefile (FN/FNDA, DA, BRDA: a condition's true and false, "-"
  never evaluated; a missing default), for genhtml and CI services.
- **Editors.** Each editor's extension reads the coverage file itself, as it is all they need: VS Code's *Run Tests
  with Coverage* and *kpp: Show a Coverage File* (editors.md, "Coverage"), its own toggle; Visual Studio's Tools > kpp >
  Show Coverage (a check) and Load Coverage File..., colours and a Quick Info that says "this condition was never
  false" (editors.md, "Coverage in Visual Studio"). A source whose hash is not the file's is left out.

### 29. The implicit default constructor stays beside other constructors
A class's implicit default constructor is not dropped by the other constructors it declares (C++
[class.default.ctor] 1 drops it once any constructor is declared). It is gone only when the class declares a default
constructor of its own (`T()`, or one whose parameters all have default arguments, which replaces it) or deletes it
(`T() = delete;`, how a class says it must be built from arguments). One whose requires clause does not hold for an
instance's arguments is declared all the same, so that instance has none, as in C++ (`Box() requires (sizeof(T) > 4);`
of a Box<i8>). It is still deleted by a part that cannot be default-initialized ([class.default.ctor] 2): a reference
or const scalar member without an initializer, a member or base without a default constructor. It does what the implicit one of a class without constructors does: zeroes the
object, then the bases, the default member initializers and the members' default constructors. The traits follow
(`isConstructible<T>`, `isNothrowDefaultConstructible`, `isTriviallyDefaultConstructible`), as do `T x;`, `T()`,
`T{}`, `new T`, arrays, a member or base a constructor leaves out, and compile-time evaluation. The rule for a union
enum class's creators (8.5, a member of the creator's signature replaces that one) is the same idea.

A constructor that is written zeroes each member that nothing initializes too, before a base's constructor or another
member's initializer can write it, and does nothing at the member's turn: in `Early() : ready(this.setUp()) {}` the
members that setUp sets keep what it gave them, as in C++, which leaves such a member as it is. A constructor that runs
at compile time does the same.

A class that cannot be default-constructed is the checker's error where it is asked for, naming why: `T x;` (a local,
a global, a static member's definition, an array of T) and `new T`. docs/differences-from-cpp.md, "A class keeps its
implicit default constructor".

`--convert` keeps C++'s answer: a C++ class (a class, struct or union, a class template, its partial and explicit
specializations, a nested or local class, one a macro's expansion defines) that declares constructors and no default
one gets `T() = delete;` before its first constructor, in that constructor's access section. Any constructor declared
in the class takes the default one away, a copy, move or template one too; a default one takes no arguments (each
parameter a default or a pack, C's `...`, and a template's parameters each a default or a pack). Nothing is written
where C++ has one after all or kpp has none either: a class with a constructor that takes no arguments (a deleted or
defaulted `T()` too), with `using Base::Base;` (a base's constructor that takes none default-constructs it in C++), with
a reference member or a const scalar one without a default member initializer, or with a macro's use among its members
that the parse does not read and that names the class (it may declare the default one).

### 30. A struct keeps its member-wise construction beside its constructors
Writing a constructor that only takes every member in order and stores it is busywork, so a struct's aggregate
construction is not dropped by the constructors it declares (C++ [dcl.init.aggr] 1.1 makes a class with any
user-declared constructor no aggregate); in a class it would be more dangerous, so only a struct has it. `S(a, b)`,
`S{a, b}`, `S{.b = x}`, `S s = {a, b}`, `return {a, b};`, `new S(a, b)`, a pack (`emplace_back(a, b)`, a union enum
class's creator) and `isConstructible<S, A, B>` fill its bases and members in order where no constructor it declares
takes the arguments. The order of choice:

- A constructor the struct declares that takes the arguments is chosen first (`Scaled(5)` with `Scaled(i32)` beside
  two members runs the constructor); an ambiguous choice among them is an error. One with the members' own signature
  therefore replaces the member-wise construction, as a union enum class's member replaces a creator (8.5) and a
  class's own `T()` the implicit default constructor (29).
- A deleted constructor that takes them turns it off for those arguments (`Pos(i32, i32) = delete;`), unless the
  members take them better, ranked as the constructor of the members' own types the construction stands for: so do
  several declared ones tied for them, where C++ would refuse the call (`(T, i8) = delete` and `(T, u8) = delete`,
  both taking (T, u16) by narrowing, leave `(T, u16)` to the members).
- Positionally, a value for every base and member: beside constructors, fewer values are no member-wise construction
  (an aggregate's members left out take their default initializers; a struct's with constructors are left out only by
  designated names), so a lone value never becomes a conversion: `isConstructible<Pair<Signal, i32>, Loader&>` is not
  true by Signal's loading constructor alone, which would build the pair with its i32 never loaded. A struct's members
  are also taken by type (32), the members before the first default member initializer of exactly their types:
  `Payload(1)` of `{i32 first; i32 second = 7;}` takes 7 for second.
- Designated names (`S{.b = x}`) are always the members': no constructor takes names, and members left out take their
  default initializers.
- `S(x)` of an x of another class that converts to S by a function of its own is what that gives, before x fills the
  first member, in a struct without constructors too, as in C++; `S{x}` fills the members.
- Each value initializes its base or member as an aggregate's does ("Explicit by default" 7): copied, moved or
  converted by a marked constructor or conversion operator, no narrowing in braces, in constants too.
- Only `struct` (the keyword: a public value type, its members and bases public, no virtual function, "struct and
  class"). A class keeps C++'s rule, its error saying so: "no constructor of Loaded takes (int32, int32) (its members
  would take them in order, as a struct's do beside its constructors: a class's do not, design.md 30)". A typed union
  and a closure are no struct here.

Swift's memberwise initializer is kept only when no initializer is in the struct's body; Kotlin's and C#'s primary
constructors, Rust's and Zig's struct literals (names required) and D's struct literals (dropped by any constructor)
are the other ways. Reordering a struct's members reorders its positional construction, as it always did for a struct
without constructors; designated names avoid it. No new function is made: the construction is the aggregate's, in the
checker, the compile-time interpreter and codegen alike. Braced construction of a class with constructors that none
takes (`Loaded b{3, 4};`) is codegen's error, not the checker's. docs/differences-from-cpp.md, "A struct keeps its
member-wise construction beside its constructors".

std::isAggregate keeps C++'s answer: a struct with constructors is no aggregate, though it keeps its member-wise
construction, since the code that asks is converted C++, which means C++'s aggregate. A list naming members given as
an argument, an element of braces (`FProcess Process{{.Uri = path, .bDetached = true}, ProcessId}`), converts in
overload resolution to an aggregate alone, as in C++ ([over.ics.list] 2): a struct with constructors is none there
either, so that converted code chooses the constructor C++ chooses where another takes an aggregate naming the same
members. Given only such a struct, the construction is an error ("no constructor of Takes takes ({.x = int32})" for
`Takes t{{.x = 2}};` and `Takes(const Built&)`), where `Built b = {.x = 2};` builds one member by member.

### 31. A struct has an implicit `==`
A struct (the keyword, as section 30: no typed union, closure or imported C struct) that declares no `operator==`
compares as if it declared `bool operator==(const S&) const = default;`: its bases, then its members, in order, each
by its own `==` (a scalar's built-in one, a class's own or free one, a struct's implicit one, a typed union's, an array
element by element, floats as IEEE). `a != b` is `!(a == b)` as always. No `<=>` is made: an order stays opt-in (`=
default`), as hand-written `operator<`s mostly order by something else, and the library's synthThreeWay (Pair, Tuple,
Optional) would prefer an implicit `<=>` to them.

- None where a base or member, nested structs included, is a pointer (`T*`, a member or function pointer), a
  reference, an owning pointer (`T^`, std::UniquePtr, std::SharedPtr), an anonymous union or struct, or of a type with
  no `==`, or with one that the struct may not call (a private one, unless the struct is a friend). Comparing one is an
  error naming the member: "Node has no operator==: a struct's implicit == leaves it out, as its member next is a
  pointer (design.md 31); declare one to compare it", and a requirement `requires { a == b; }` is not met.
- None where the struct declares or inherits an `operator==` of any parameter (deleted ones too; the one a defaulted
  `<=>` implies), nor where it converts implicitly (`implicit operator i32()`): its `a == b` stays the conversion's. So
  nothing that compiles with a written `==` changes meaning.
- Only two of one struct: no other type converts to it for its implicit `==` (a declared one takes conversions).
- It is no function: `S::operator==` names nothing, and the checker (Walker::implicitEquality), the compile-time
  interpreter and codegen (partsEqual, memberwiseEqual) compare member-wise where they find none declared
  (Impl::implicitEqualityOf decides, from declarations alone). A class's defaulted `==` over a struct member uses it.

Go makes `==` automatic where every field compares, an error at the use otherwise; D, C# records and Kotlin data
classes have automatic equality, Swift synthesises `Equatable` on request and Rust derives it on request; none makes an
order automatic. docs/differences-from-cpp.md, "A struct has an implicit ==".

### 32. Arguments matched by type
`foo(B(3), C(4))` calls `foo(A a = A(1), B b = B(2), C c = C(3))`, for any function call, with no marker: a call no
candidate takes by position is tried by type, so every call C++ accepts keeps its meaning.

- By position first, as C++. Only where no candidate takes the arguments so, a plain function (no template parameters
  of its own; no pack, C ellipsis or Text parameter) takes them by type: its parameters without a default the first
  arguments in order, and each argument after them the one defaulted parameter of its exact type (cv and references
  aside), else the one parameter it converts to. The parameters left take their defaults, evaluated at the call as
  C++'s. A member of a class template takes them so too, its parameters typed under the class's arguments.
- Never a guess, each an error saying why: an argument two parameters take alike ("Mode fits two of its parameters (b
  and c), so it cannot be matched by type"), a parameter given twice, an argument no parameter takes, and two
  candidates that both take the call by type (ambiguous).
- Functions, member functions and constructors alike (`T(...)`, `T{...}`, a variable's, a member initializer's, `new
  T(...)`, a brace list given to a parameter, through a function pointer too), in a constant too. What a call takes
  `isConstructible` and a requirement answer too; an implicit conversion does not (a one-value construction by type
  would be a new conversion). A call through a function pointer or `std::Function` stays by position: it has no
  defaults.
- Forwarded: a pack's elements go by type too, where the expansion only forwards, moves or names the pack
  (`T(forward<A>(a)...)`: makeUnique, emplace_back, a union enum class's creator), each element evaluated apart. The
  forwarding template is still an instance per argument types, as in C++; the function or constructor it reaches is
  one.
- A struct's member-wise construction (30) too, its members as the parameters: those before the first with a default
  member initializer take the first arguments in order, of exactly their types (no conversion: `S(input)` of `struct S
  { A a; i32 b = 0; }` with `A(Deserialiser&)` stays no construction), every other member the argument of its type or
  else its initializer, value-initialized without one. Not with a base, a bit-field or an unnamed member. So a struct
  of options takes them in any order, with no constructor template folding over its arguments.
- Decided once: the walk that types the call rewrites it in the parameters' order (Walker::arrangeByType, on the
  instance's own copy, as section 24's decisions are), with a DefaultArgumentExpr for a default before an argument
  given; codegen and the interpreter see a call by position and evaluate that default as one left out at the end. They
  never match by type themselves: a form the walk did not rewrite stays their error, never another order.
- The cost: none for a call that compiles by position. Only a call no candidate takes by position, and a probe that
  answers false (isConstructible, a requirement), try the match: one pass over the arguments against the defaulted
  parameters' types, no instantiation.

docs/differences-from-cpp.md, "Arguments matched by type".

### 33. Explicit types
`using ItemStackIndex = explicit u16;` and `using InventoryIndex = explicit u16;` are two types, separate though their
underlying type is one, so one is never passed for the other, and `using PlaySound = explicit bool;` is a named bool.
The word is `explicit`, already a keyword, which says what it is.

- An explicit type is an enum class of the underlying type with no values of its own (the parser writes an EnumDecl
  with isExplicitType, for `explicit` right after `using X =`): a type of its own for overloads, deduction and `isSame`,
  its underlying type's size, ABI (a register), debug info and constant evaluation, at the cost of one declaration. No
  template instance, no function, where a class template wrapping a number costs an instance per type and an operator
  call per use in a debug build.
- Made from a number, and turned back into one, only by a cast (`ItemStackIndex(3)`, `u16(index)`); a literal too, and
  another explicit type of the same underlying type too. A variable's parentheses read as that cast (`ItemStackIndex
  index(3);`, `u16 count(index);`); its braces, a member's initializer and a `new` are none. The type's name with
  braces is the cast that keeps every value: `u8{index}` of an `explicit u16` that is no constant is an error, a
  narrowing one. No cast makes one of a pointer, but for an explicit bool.
- Arithmetic of its own type: `+ - * / % & | ^` between two of it, unary `- + ~`, `++`, `--` and compound assignment,
  computed as the underlying type, wrapped to it and typed the explicit type; a shift by any integer. `== != < <= > >=
  <=>` with its own type. Any other operand is an error naming both types.
- `explicit bool` has the values False and True, no arithmetic, and is a condition's bool (`if`, `?:`, `!`, `&&`,
  `||`) and a `bool b{x};`'s, as a class's explicit operator bool is; `bool(x)` and `PlaySound(b)` convert, and
  `OnPlatform(platform)` of a pointer is whether there is one, as `bool(platform)` is.
- Its text is its value's, as every type's is through appendTo (14): the library's appendTo of an enumeration writes an
  explicit type's underlying value, so a piece, `toString`, `<<` and `println` write `9`, an explicit bool `true` or
  `false`; and it has `String str() const`, that text (the parser writes it, `std::toString(this)`).
- Inside a class or a function too. Not a template (`template<class T> using X = explicit T;` is an error). Hover shows
  the declaration, "explicit type X". It is still an enum to the library (`isEnum`); `isExplicitType<T>` tells it.
- With members: `class SurfaceIndex : explicit u32 { ... };` is the explicit type with the members a kpp enum may have
  (8.4): constructors (one taking one number stays the cast), methods, static functions and constants, types,
  conversion operators and member operators, `this` the value. All public (`public:` may stand there; `private:` and
  `protected:` are errors), no data member (an error in any enum's body), no friend yet (an error: an enum's friends
  are no hidden friends a call finds), no template. Its own members come before the built-in rules: a constructor
  makes `X(args)`, `X x(args)` and a member initializer's `m(args)`; its `operator bool` is a condition's; an implicit
  conversion operator converts, and compares the value with another type as that conversion's value (`index <
  v.size()`), as a class's would; its member operators are found. A cast to the underlying type is always the value
  (`u32(this)` in its own `operator u32()` never calls itself). The built-in arithmetic and comparisons with itself,
  `++`, its text and `str()` stay. So a serialiser asks the type (`requires { target.save(output); }`, a constructor
  taking the deserialiser), and such a type saves itself with no case of its own there. `std::hasConstructor` and
  `std::isConstructible` see an enum's constructors.

docs/differences-from-cpp.md, "Explicit types".

### 34. A C++ back end: `--via-cpp`

A platform whose releases must be built with its vendor's own C++ compiler (Nintendo's, a clang) gets a build from the
kpp source by way of C++: kpp writes C++ for that compiler to build.

- **C++ source, not LLVM IR:** the vendor's compiler is given C++ to compile.
- **The C++ is written after the code generator, not from the typed tree.** The generated code does not have to be
  nice, it is an intermediate build step. At that point every kpp feature is lowered already, so the writer
  translates LLVM's operations and never learns a language feature; a writer from the typed tree would be a second
  code generator, each later feature built twice, the two free to disagree silently.

`kpp --via-cpp` writes each module as a C++ translation unit and compiles that (compiler/src/cppwriter.cpp). The
mapping, what keeps the program the same, the exceptions (C++ exceptions carrying kpp's record, the search still
two-phase) and what it does not write are in [cpp-backend.md](cpp-backend.md). The code generator writes the Itanium
model's landing pads for every target under `--via-cpp` (`Target::seh()`), Windows included, so that one writer serves
them all and the Windows specification suite runs through it.

Not built yet for a Nintendo build: the Switch as a target, and the SDK's C++ API behind C functions.

### 35. Libraries on kpp.net

The libraries a program uses are split out and published on kpp.net, and the program points to them, keeping local
copies that stay aligned with kpp and update easily: kpp is an ecosystem, open to other projects using its
infrastructure and libraries, not just a compiler.

- **Releases, not repositories:** kpp.net takes released versioned packages; a library may have a repository or none.
  Converted libraries (ports) are public repositories, one per library (`kovarex/kpp-zlib`, `kovarex/kpp-minizip`);
  kpp's own stay in `libraries/`.
- **A port's input** is upstream's published release, its archive's SHA-256 pinned, not a program's copy; a program's
  own change stays in its copy.
- **Versions and names:** upstream's number as three numbers plus a package revision counting conversions of it, `zlib
  1.3.2#1`. A pre-release (`2.0.0-beta.1`) is taken only where a `use()` names it, and below 1.0.0 each minor counts as
  a major. Registry names are identifiers (lowercase letters, digits and `_`), since a name is the library's scope
  qualifier (section 16).
- **A project's copies:** a project keeps a copy of each library in `libraries/` and changes it freely, as people need
  to: no check at build time, no fork. build.lock records the release a copy came from; `kpp diff` shows the changes,
  and `kpp update` carries them over by a three-way merge.
- **Maintainers publish:** each name has maintainers, some of them owners, who push new versions; they prove who they
  are with their SSH keys (Ed25519), and kpp.net keeps no passwords and has no sign-in with GitHub: nothing depends on
  GitHub. kpp.net's service, `registry.cgi`, a kpp CGI program, takes signed releases, and the store stays static
  files; it lives in its own repository, github.com/kovarex/kpp-net, beside the site, while the store's format
  (kppnet/registry/layout.md, tree_hash.py) is kpp's, read and written by kpp's own commands.
- **The recipes** that convert the libraries are in the ports' repositories and kpp's `tools/ports/`, under Apache-2.0
  WITH LLVM-exception: they hold no program's code. A port's licence is upstream's AND Apache-2.0 WITH LLVM-exception.
- **A used library's build.kpp may give C include directories** inside its own directory (`cInclude`), for its imports
  and its users'; C libraries in a used library stay an error (section 12).
- **Built:** `kpp publish` to a registry over HTTPS (`--registry URL`) or into a store in a directory (`--store DIR`),
  builds reading either (`--registry URL|DIR`) with build.lock, kpp's cache of releases and `--locked`, a project's
  copies of releases (`kpp vendor`, `kpp diff`, `kpp update` with its three-way merge), a library's `cInclude` and
  licenses.txt; build.md has their forms. kpp.net's service, `registry.cgi` (kovarex/kpp-net's registry/), takes
  signed releases. The conversion the ports share, `tools/ports/convert.py`: a port's `src/` made again from upstream's
  files and its recipe, and checked against them (tools/ports/README.md). Not yet: kpp.net running the service, and
  so kpp.net as the registry a project names none; its first release waits for kovarex's OK.

Details: [library-registry.md](library-registry.md); [build.md](build.md), "build.lock and the copies";
[kppnet/registry/layout.md](../kppnet/registry/layout.md).

### 36. A windowed program's runtime failure shows an error dialog

A native Windows program shows a native error dialog when it fails, never just closes. kpp's runtime ends a program on
a failed assert or another of its checks (a switch on an invalid value, an enum index outside its array, the wrong
alternative of a typed union, a function left out of a build with errors) and on an unhandled exception by writing a
report to standard error and calling abort. A Windows program of the GUI subsystem (`--subsystem windows`) usually
has no standard error, and the C runtime's abort ends it by `__fastfail`, which runs no handler and shows nothing.

- **When:** the program's subsystem is the GUI one (its PE header's Subsystem, 2) and its standard error is no file
  and no pipe: GetStdHandle gives none, or a handle of another kind (a console's, NUL's). A console program, and one
  whose standard error is redirected to a file or read through a pipe, gets the report there alone: the test runner,
  a script or a person's `2> file` reads it.
- **What:** a MessageBoxW: its text the report, the line standard error gets (its UTF-8 as UTF-16), its caption the
  program's file name, an error icon; task modal, topmost and in the foreground, over a full-screen game. user32.dll is
  loaded when a dialog is shown, not before: a program that never shows one does not load it.
- **Then:** the program ends by abort once the dialog is closed (0xC0000409). An unhandled exception's dialog comes
  before the terminate handler (std::set_terminate's), which may end the program itself.
- **Where:** the runtime's shared kpp_failure_dialog (Codegen/Constants.cpp), called by the default kpp_assert_failed,
  by kpp_missing, by kpp_eh_unhandled and, in `--via-cpp`'s Windows build, by kpp_eh_terminate. Other targets' runtime
  is unchanged. A program that defines kpp_assert_failed itself (a test runner, a converted hook) replaces the default
  one and its dialog. The C runtime's own assert does the same in a GUI program (_set_error_mode's default shows a
  message box).

### 37. Identical instances are compiled once

A template's instances over types laid out alike often have the same machine code (`std::Vector<Meters>::push_back`
and `std::Vector<Seconds>::push_back`, a `std::UniquePtr`'s destructor for every class); a debug build of several
modules, and a release build, compile each such set once.

- **What folds:** an instance's own definition (not a function the program writes) whose code is another's once the
  names it uses are known: its body and its lines alike, the struct types it names by their layouts, the instances it
  calls by what they fold to (one that calls itself through others keeps its own code). Its debug information's lines
  and scopes are part of what must be the same, its names and types are not.
- **What never folds:** an instance whose address any text takes (a call through it aside: a vtable's entry, a
  function pointer, its own address), since C++ gives each function an address of its own; an optimized debug build,
  whose instances are each optimized on their own; a build of one module; a coverage build; `--via-cpp`.
- **How:** of each set of instances that are the same, the first by its name's hash (then its name) is kept: the
  others are left out of their modules, which declare them where they call them, and the kept one's module defines
  each as an alias of it (`@other = alias i8, ptr @kept`), so the objects have every name and the link does nothing
  new. A compile server's build folds again after each edit, from what the last fold found: it keys again only the
  instances emitted since, those that call them and those that name a type whose layout changed, and sets again the
  sets they leave or join; a module's piece whose instances left out or aliases changed is assembled again (an
  instance left out is no part of its piece: an edit of its code alone assembles again the kept one's piece), and a
  build is what one from scratch gives (`--verify-incremental`; `KPP_CHECK_FOLD=1` in the server's environment folds
  each build from scratch too and reports a difference; `compiler/tests/random_edits.py` checks both after edits made at
  random).
- **In a release build** ThinLTO optimizes the code a set shares once. Its definitions are placed after the fold
  (compile-speed.md, "Release builds"): an instance left out is placed nowhere, a call of it counts as a call of the
  kept one, and the aliases are defined where the kept one is placed. A module that calls an instance left out imports
  the kept one's code under that name, as it imports any short function, so inlining sees through the alias.
- **In the debugger** the code a set shares is named as none of its instances: the template's name with its arguments
  elided and the mark `[folded]` (`std::invokeMember<...> [folded]`, `Box<...>::get [folded]`), a function of no
  class whose type has no parameters, so that a stack stopped in it names no other instance. Its parameters and locals
  show the kept instance's types. A breakpoint on one instance of the set stops in all of them, at the same lines. Where
  the debug information is DWARF, that name is the function's linkage name too (gdb shows a C++ function's name with
  its parameter types after it otherwise). The mark is in brackets because lldb shows a name's last parenthesized
  part as the parameters. An instance whose code is its own keeps its name. `--no-fold` compiles every instance, for a
  session that needs each by its own name.

Code: compiler/src/Codegen/FoldInstances.cpp (codegen::foldInstances), the module texts in Emitter::moduleText, the
shared code's debug name in codegen::foldedDebugText. Specs: kpp/folded_instances_keep_their_own_addresses,
kpp/folded_code_named_as_no_instance.

## Code packages

A directory is a package, named after the directory; an optional README.md documents it; package names never appear
in code. A big codebase needs a structure above the class, so that a reader finds the inserter code by walking
*src > entity > inserter* without knowing its name in advance and without understanding the rest of the program
first. Tools are the main consumer: the tree is how a newcomer explores the code and how anyone finds a class they do
not remember by heart.

**A package is not a namespace.** A class is referred to by its plain name from anywhere (`Inserter`, never
`entity::Inserter`), and there is no `import` or `use` that changes what a name means in a file. A snippet copied
from one file to another, from a test into the program, or from documentation into a chat means the same thing
everywhere, which is section 2's "every project symbol is visible everywhere". A library's qualifier (`std::String`,
`zlib::inflate`) is the library's scope (section 16), not its package.

### Declaring the hierarchy
- **A directory is a package.** The source roots given to the compiler (the program's directory, `stdlib/`, each
  library) are the top-level packages; every subdirectory below them is a child package. A file belongs to the
  package of the directory it is in. There is no per-file `package` statement: the directory is the single source of
  truth, so the tree cannot drift from the files, and moving a class to another package is moving its file.
- **The package's name is its directory's name**, always: there is no other display name.
- **An optional `README.md` in the directory documents the package.** Its first paragraph is the short description
  tools show (`kpp --packages`); the rest is free documentation of the package's workings. Pictures and diagrams sit
  in the same directory, next to the README, and are linked by their bare file name (`![belts](belts.png)`); Mermaid
  blocks are fine for text diagrams. The compiler reads only `.kpp` files, so none of these affect compilation.
  ```
  stdlib/io/README.md
  # io

  Streams over files, strings and the console, and their formatting: docs/stdlib/streams.md.
  ```
- Siblings are listed alphabetically.
- A `namespace` is an ordinary qualifying scope, for code that wants qualification on purpose (the `config::`
  constants, a C++ library's own namespace). Packages and namespaces are independent: a namespace may span packages
  and a package may hold several namespaces.

### One global scope, so clashes are errors
- All top-level names of the program's files, of its unscoped libraries and of its imported C headers are in one
  scope, together with the standard library's C names (`stdlib/clib/`); a scoped library's names are qualified by its
  name (section 16). Two declarations of the same name are a compile error that names both places:
  `tests/pair.kpp:3: error: 'Pair' is declared here and at src/util/Pair.kpp:12; top-level names are global, rename
  one of them`. The other place may be "in the library NAME (...)", "in the standard library (...)" or "in the
  imported C headers (...); a C header's names are the program's, rename the program's". Overloads of a function are
  not a clash (they are one name, as in C++), and neither are two files' `private` names (section 15), which are
  local to their file; a program's function with the parameters of one of the standard library's is that function
  defined twice, an error.
- A namespace is such a declaration too: beside a class, an enumeration, an alias, a variable, a function or a concept
  of its name in its scope it is the same error, as in C++, since `Mode::EARLY` could be either's. It may have the name
  of a function or a variable of the C library's or an imported C header's, which every file of the program sees,
  whether it asks for them or not: `time::now()` is the namespace's, `time(nullptr)` calls the function.
- Two files declaring one name, or a variable and a function of one name, are the same error, at the later file; two
  of the standard library's own files too (`... is declared here and at ..., both in the standard library`). Two
  declarations that are one entity are no clash: one type named twice (`typedef struct Cell {...} Cell;`, an alias
  written in two files), an alias template written twice (`template<typename T> using Ref = T*;`, its parameters
  compared by position; not one with default arguments), one constant written alike in two files with no other name in
  it (`const auto M_1_2_PI = 0.159...;` from two libraries' macros), a variable template's partial specialisation.
- A using-declaration (`using Gpu::float4;`) declares its name as what it names, so it is in the same check: beside a
  class, an alias of another type or a variable of the name it is the error, beside an alias of the same type or
  another using-declaration of the same entity it is one name, of functions it joins the functions of the name, and of
  a member of its own namespace it declares that member again. One that names nothing is an error where it is written, as
  in C++ ("'std::tan' is not declared", "'price' is private to PATH"), whatever else of the name is visible there, and so
  is a `using enum` of a name that is no enumeration, or of one that is only declared ("`using enum` names an
  enumeration, and 'Shape' is none").
- A name local to its file in C++ is the program's in kpp unless it is written `private` (section 15): a name in an
  unnamed namespace that another declaration also claims is an error, "a name local to its file in C++ (static, or in
  an unnamed namespace) is the program's in kpp: write private for a name of its file (design.md 15), or rename one
  of them".
- A build with a clash generates no code: lookup takes the name as one of the two, and what codegen made of that
  would only be the clash's echo.
- The cost: an unscoped library takes its names from every program, so it should claim few and specific ones, and
  two unscoped libraries that both define `Logger` cannot be used together until one is renamed or scoped. That is
  the price of names that mean the same in every file, and for a whole-program compiler it is small: a codebase of a
  few thousand headers already lives in one flat scope by habit.

### Tools
- `kpp --packages` runs the build's front end, then prints one line per package: its path from its root (the
  standard library's directory, a library's name, the program's directory), a `: ` and its README's first paragraph
  when it has one; under it each file with the names it declares at its top level, by kind (a namespace's names
  qualified by it, `agui::Button`, and a namespace that declares none of them as one):
  ```
  shop/orders: Orders and their lines.
    Order.kpp: types Order, OrderState, OrderId; functions orderCount; variables maxOrders
  ```
  An out-of-line member's definition is its class's, and a name declared twice (overloads) is listed once. A
  directory with no files of its own but packages under it is listed too. compiler/tests/packages.ps1 checks it.
- Moving between packages is a file move: since names are global, no reference anywhere changes. A rename of a class
  is the only refactor that touches its users.
- The package is a field of the file, found once when the file list is built. Name lookup does not look at it, so it
  costs the front end nothing. A package is also a name's audience, `private(package)` (section 15).
- Not built yet: the editor's package tree (package, its files, the types and free functions each declares, the
  description on hover), symbol search that shows and narrows by the package path (`Inserter: src > entity`; `entity
  ins` finds `Inserter`), and `packageof(T)`, a constant descriptor (`name`, `description`, `parent`) with which the
  test runner could run one package's tests.

### Packages of converted code and of the standard library
- The converter keeps the source directory layout, so a converted program's directories become its packages with no
  extra input (`src/Entity/Inserter.cpp` goes to *src > Entity*), and its namespaces stay namespaces, because the
  code refers to them qualified. The converter writes a README.md only when it has a description to give.
- The standard library's packages are its directories: `core`, `io`, `random`, `clib`, `platform`. Splitting `core`
  further (containers, text, memory, ...) would change no code, since no name changes.

### Compared with C++ namespaces and Java packages

| | C++ nested namespaces | Java packages | kpp code packages |
|---|---|---|---|
| Part of a name | yes, `std::chrono::seconds` | yes, `java.util.List` | no: `Inserter` in any file |
| Needs context to use a short name | `using namespace` / `using` | `import` per file | never |
| Same name in two places | allowed, disambiguated by qualification | allowed, disambiguated by import | compile error |
| Declared by | `namespace x { }` blocks, anywhere | `package a.b;` in each file, must match the directory | the directory, plus an optional README.md |
| What it is for | avoiding clashes, ADL | avoiding clashes, access control (package-private) | browsing and navigation only |
| A snippet means the same in any file | no (depends on usings and the enclosing namespace) | no (depends on imports) | yes |

C++ namespaces and Java packages solve name clashes by making names longer and then let each file shorten them again,
so the meaning of a short name depends on the file it is in. kpp packages keep the hierarchy those systems give for
browsing and drop the part that makes names contextual; clashes are prevented by the compiler refusing them instead.

## struct and class

Two keywords with a checked meaning, and `friend` as in C++. `struct` is a type that is small and mostly data, read
from outside; `class` is an object with its own state.

**A struct is a public value type.** A `private:` or `protected:` section in a struct ("a struct's members are all
public"), a private or protected base ("a struct's bases are all public"), a virtual function, pure function,
override or virtual destructor ("a struct has no virtual functions") and a struct deriving from a polymorphic class
directly or through a base ("struct Label derives from Widget, a polymorphic class") are errors, each "(a struct is a
public value type, design.md "struct and class"): make it a class". Constructors, a destructor, methods, operators,
static members, nested types, a `public:` label, friend declarations and public bases that are not polymorphic are
allowed, in templates and local structs too. Imported C structs, unions and typed unions are exempt. A class's
members and bases start private, as in C++. The converter writes a C++ struct that breaks the rule (a private or
protected member, a base that is not public, a virtual function, a polymorphic base, followed across files) as a
class: `class`, then `public:` first so that the members keep their access, and `public` before each base written
without an access. A struct that a macro's text defines is written so where the macro's use is written out (Blender's
`#define DEG_COMPONENT_NODE_DECLARE_GENERIC(name) struct name##ComponentNode : public ComponentNode { ... }`), its bases
known by their names. It keeps friend declarations and hidden friends as written.

**Access is checked as in C++** ([class.access]), private and protected, with friend classes and friend functions. A
use that its code may not make is an error that names the member and that code: "Shut::count is private, named in the
function main", "Map::Id is a member of a base of Hidden that is not accessible, named in the function first (in C =
Hidden)". The checker alone checks it, in plain code, in each instance of a template as its arguments make it, and in
what only a constant expression runs, so `kpp query check` and the editor show every one. `--access-warnings` adds
notes of the uses that friends allow, with counts. A conversion's resolve of the C++ it reads does not check.

- **A name** is a member of the class that it is named through, its qualifier's (`Derived::count()`, `&T::field`,
  `typename T::Kind`, `decltype(x)::count()`), its object's or the one whose code it is in, not of the class that
  declares it ([class.access.base] 5): a member of a base is accessible where the base is, too, from the code of the
  class that derives from it privately or of one between them. Each class that a qualified name goes through is
  checked (`Shut::Hidden::count` of a private `Hidden`). A using-declaration in a class on the way decides alone:
  `public: using Base::count;` opens a private base's member, and one below `private:` closes it. An enumerator of an
  enumeration without `class` is a member of its class, as accessible as the enumeration, and one that `using enum`
  brings into a class as accessible as that declaration; named through the enumeration (`Kind::Large`), the
  enumeration alone is checked.
- **A protected member of an object** is open to the code of a derived class through an object of that class, or of
  one deriving from it, alone ([class.protected]): `other.count` of a `Base& other` is an error in Derived's
  functions.
- **What is used without being named** is checked as if it were named: a constructor that makes an object, a base
  or a member or converts a value, a conversion function, the copy or move of an argument, a result, a capture or an
  array's elements, the operator functions of an operator, each step of a fold, a condition or an index, the `begin`
  and `end` of a range-for, a class's own `operator new` and `operator delete`, the conversion of a derived class's
  object, pointer or reference to a base and of a pointer to a member the other way, but for a cast in C's notation of
  pointers and references ([expr.cast] 4), the members, or a tuple-like object's `get`, that `auto [a, b] = object;`
  binds, and the destructor wherever an object ends: a variable, a temporary, a parameter, the object that `delete`
  names, the parts that a constructor or a list ends where a later one throws. The class that an override's result
  points to has the overridden function's as a base that the override may name ([class.virtual] 8).
- **The functions that a class has without writing them**, or with `= default`, are its own code: a base or member
  whose constructor, assignment, destructor or comparison they may not call deletes them ("Row has no default
  constructor: its member 'held' (Shut) has none"), and std::isCopyConstructible and the other traits say so. A list
  that makes an aggregate makes its parts, those it leaves out included, in its own code's name ([dcl.init.aggr] 5, 8).
- **The code of a class** is that of its members, of the classes in it, and of the lambdas and local classes in all of
  these; that of a friend, function or class, the same. Two instances of a class template are two classes ([temp.type]):
  the code of `Box<i32>` names a private member of a `Box<f64>` only as its friend, which `template<typename U> friend
  class Box;` in Box makes of every instance.
- **A friend** is the class or function that its declaration's name finds, not another one of that name. `friend class
  one::Helper;` is the Helper of namespace `one`, `friend class Helper;` the one of a class around or of the innermost
  namespace, none further out, and `friend Helper;` the one that an ordinary lookup finds ([namespace.memdef] 3). A
  friend function is the one with those parameters: `friend i32 read(const Shut& shut);` that of the innermost
  namespace, `friend i32 Reader::read(const Shut& shut);` the member of Reader, where the names of its parameters are
  looked up from Reader first, then from the class with the declaration ([basic.lookup.unqual] 10). Of a template
  every instance and every specialization is a friend, or the one alone that is named (`friend class List<Belt>;`,
  `friend i32 made<>(const Belt& belt);`): a `template<> class List<Item>` is another class than `List<Belt>`. A friend
  function defined in a class template is the friend of the instance that it is made with. A friend that the program
  does not have, a test's helper in a configuration without tests, lets in nobody. Where other code of a friend's name
  is refused, the error says so: "Shut::count is private, named in Helper::read, which is not the Helper that the
  friend declaration at Shut.kpp:4 names". The class with the declaration may name what it befriends ([class.friend]
  9): `friend class Shut::Hidden;` is an error where `Hidden` is private to another class.
- An explicit specialization or instantiation names private types freely in its declaration ([temp.spec.general] 6).

**Hidden friends, as C++ has them.** A friend function defined in its class is a function of the class's namespace
that no ordinary lookup finds: only argument-dependent lookup, through an argument of the class, of a class deriving
from it, of an instance with it as a template argument, of an enumeration or a class that is its member (C++'s
associated classes: a nested `enum class Flags`'s `Flags operator|`), and of none further in: `Outer::Middle::Inner` has
nothing to do with Outer's friends, nor `Table<Key>::Iter` with Key's. It takes no object (the compiler treats it as a static
member: its body names the class's private and static members and member types). Names and operators alike, unary
ones included; the candidates join the namespaces' functions of the name in one overload set. A class template's
friend is its instance's, one function per instance, and so is the friend of a class nested in one; the friends of
two instances of one template that a call's arguments reach are two functions each, ranked each with its instance's
arguments, and the call runs the instance chosen, as C++ has it (two mixin bases, `Compatible<i32>::mixin` and
`Compatible<i64>::mixin`, each declaring `operator==(const TType&, TCompatibleType)`). The checker records the
instance on a call, as it does for the functions using-declarations bring from two instances of one template (`using
Base<Ts>::size...;`); for an operator, code generation ranks the instances' friends or members again. A defaulted
friend comparison (`friend bool operator==(const C&, const C&) = default;`, `<=>` too) is the defaulted member
comparison. A constant expression calls a hidden friend of an instance with that instance's arguments, as a call at
run time does.

**Access in requirements.** A requirement (a requires-expression, so a concept and std::isAssignable, a requires
clause, and an expression a template's signature tests in a decltype) is unmet where the code it is in may not do what
it asks, as C++ answers: whatever the same expression uses in plain code, named or not, is asked of that code.
- `T()` asks for T's constructor and destructor, `new T` for the constructor and the operator new and operator delete
  that it calls but not for the destructor, `new T[2]`, `delete p` and `p->~T()` for the destructor too; a call for what
  makes and ends its parameters and its result; a cast, a condition, an index and an operator's operand
  (`static_cast<i32>(t)`, `t ? 1 : 2`, `all[t]`, `!t`) for the conversion function or the constructor that they call.
- The code is the one that the requirement is written in: in a lambda the function, class or friend around it; in a
  requires clause and in a signature the function that has them, which a use that it may not make passes over. A concept
  is the code of no class, so a private member meets none, asked by the class's own code too (C++ leaves it open, CWG
  2589, where clang and g++ give all code the answer that the first one got).
- What the clause or the type-constraint of a function or a lambda names is asked for where a call asks whether it
  holds, and is no error of an instance ([temp.inst] 17): `requires (sizeof(T) > 4 || T::LIMIT == 1)` of a T with a
  private LIMIT tells by the size alone.
- It converts an object, reference or pointer of a derived class to its base, and names a member of a base through
  the derived class, only where that base is accessible ([class.access.base] 4 to 6). Accessible: through a public
  path; from a member or friend of the derived class, of a class between it and the base or of a class deriving from
  one of them, taken as accessible without following the accesses along the path; a member the derived class makes
  public by a using-declaration.
- An operator whose walk chose a function (`a = b` of a class's operator=, `a < b`, `-a`), and a subscript or a call
  of an object of a class (`box[1]`, `box(2)`), name that function, its access checked as a named member's, through
  its left operand's class ([over.match.oper], [over.sub], [over.call], [class.access] 4), and in a requirement the
  base it is reached through must be accessible as for a named member. In plain code such a use is an error
  ("Locked::operator= is private, named in the function main"), in a template's instance too.
- A user-defined conversion (an argument to its parameter, an operand to its operator's, the right side of an
  assignment) checks the function it calls, a converting constructor or a conversion operator, as a named member,
  and a base's conversion operator only through a base the code may reach.
- A comparison C++ rewrites (`a != b` as `!(a == b)`, `a > b` as `(a <=> b) > 0`, `3 == id` as `id == 3`, `a == b`
  through the == a defaulted <=> implies, which has that <=>'s access, [class.compare.default] 4) names the
  operator== or operator<=> it calls through, as an operator's function, named through the right operand's class
  where reversed.

A using-declaration in a class between the naming class and the member's (`class C : public M`, M's `public: using
B::get;` of B's protected get) makes the member public in that class, and so named through it; a using-declaration
of an operator (`public: using Base::operator[];`) is seen as any other.

**The library's traits answer as if asked from a context unrelated to the class** ([meta.unary.prop] 9, [meta.rel]
5), inside the class too: isConstructible is false where the constructor overload resolution chooses is private or
protected; isCopyAssignable, isMoveAssignable and their Nothrow and Trivially forms where the operator= is;
std::isInvocable where the chosen operator() is private or protected or reached through a base that is not public;
isConvertible where the conversion's function is private or protected. The traits that convert a value
(isConstructible of a reference, isInvocable's arguments and a member function pointer's object, isInvocableR's
result) take a derived class's reference or pointer to a base only through public bases, and a user-defined
conversion only by a public converting constructor or conversion operator; a requirement's built-in assignment of a
pointer (`std::isAssignable<Base*&, Hidden*>`) converts a derived class's pointer through an accessible base alone.

Not checked yet: in a template's instance, the type that an alias template or a variable template makes of its
arguments, and a default template argument.

**isStruct, isInstanceOf, hasConstructor.** Compiler traits for generic code that works by inspection:
- `std::isStruct<T>` is true for a class declared `struct` (through const and a reference, a class template's
  instance, an imported C struct), false for a `class`, a union, a typed union, a lambda's closure and a type that is
  no class; not a constant for a class without a definition. With the struct rule, a struct's members can all be read
  from outside it and it has no virtual function, so `for constexpr (auto m : members(T))` over it reaches everything
  it holds: a generic save of structs by inspection.
- `std::isInstanceOf<T, Template>` is true when T, through const and a reference, is an instance of the class
  template Template, written without arguments (`std::isInstanceOf<T, std::Vector>`) or a template template parameter
  bound to one. An instance of a partial or explicit specialization is the primary template's, as the deduction of a
  template template parameter takes it; a template of several parameters, a pack or a constant parameter counts the
  same. False for another template's instance (an `Outer<i8>::Inner<i8>` is none of `Outer<i64>::Inner`), a class that
  is no instance and a type that is no class; not a constant (an error where a constant is needed) when the second
  argument is no class template. One `if constexpr` chain in a serialiser instead of overloads matched by template.
  C++ has none.
- `std::hasConstructor<T, Args...>` is true when a constructor class T declares, or inherits by `using`, takes Args
  (through const and a reference on T; a deleted one never), chosen among them as isConstructible chooses. Not T's
  implicit default, copy or move constructor, a struct's member-wise construction, an aggregate's, nor an argument
  whose class converts to T, all of which isConstructible counts; false for a type that is no class, not a constant
  for a class without a definition. A loader asks it: a struct's own `(Deserialiser&)` constructor loads it, else it
  is default-constructed and loaded field by field.

**How two functions compare for an argument.** The one whose conversion of it is the better is called
([over.match.best], [over.ics.rank]; Impl::conversionOrder), by C++'s rules in their order. The argument as it is goes
before any conversion, an array's or a function's pointer among the first. Then come the ranks: exact, a promotion, a
conversion, one that the program declares, an ellipsis. Of one rank the nearer base is better, an enumeration's own
underlying type, and for a pointer anything before `bool`; then a `T&&` before a `const T&` for what ends; last the
fewer qualifiers. A reference that is bound to a value made of the argument ranks as that value's conversion
([over.ics.ref] 2): `f(const char* const&)` takes a text as exactly as `f(const char*)` does, and goes before
`template<typename T> f(const T&)`. Only a `const T&` and a `T&&` are bound to such a value: `f(const volatile i32&)`
is no candidate for `f(5)`. Two functions of which each takes one argument better are ambiguous: an error.
Constructors, the functions that an object converts to, class template argument deduction and operators compare so
too.

**An operator's object is an operand as the other is.** A member takes the object by a reference to its class, a const
one where the member is const ([over.match.funcs] 4), and is compared with the free operators by that too. The object
of a member that a base declares is converted to that base, a conversion as any argument's ([over.best.ics] 6): `size
* 0.5f` of a class with `friend Size operator*(const Size&, float)`, whose base has an operator*(float), calls the
friend, and so do `size *= 2.0f`, `-size`, `size == other` and what the language compares by itself (a defaulted == of
a class holding it, a range-for's `begin != end`). A member that a using-declaration brings in is the class's own.

**A using-declaration names the member of one base.** `struct Both : Small, Wide { using Wide::value; };` has Wide's
`value`, though Small has one too, and so where the bases are two instances of one class template, `struct Both :
Base<i32>, Base<i64> { using Base<i64>::value; };`. The base is the one that the qualifier names, however it is
spelled: an alias, a template's parameter, a class that derives from the instance. That goes for a data member, a
static one, a type, an enumerator, a member template and a function, in a constant too; `both.Base<i32>::value` names
the other base's.
- Of functions that using-declarations bring from several instances of one class template, operators and constructors
  among them, each is a function of its own, ranked with its instance's arguments ([over.match.funcs]). `both ==
  i64(4)` runs Base<i64>'s operator on that base, and `Both both(i64(5));` makes that base by the inherited constructor
  and the other one by its default constructor ([class.inhctor.init]).
- A function named for its value, `&Both::count`, is one of those among which a call of the name chooses, and of several
  what the name is given to chooses ([over.over]). Two bases' functions of one declaration are told apart as two
  overloads are: `i32 (*f)(i32) = &Two::of;` with `using Base<i32>::of; using Base<i64>::of;` is Base<i32>'s. A pointer
  to a member function names the class that declares it, `i32 (Base<i64>::*)() const` ([expr.unary.op] 3).
- The class's own function hides the one of its parameters and qualifiers that a using-declaration brings in where the
  constraints of both say the same too, each with its class's arguments ([namespace.udecl] 14). `i32 size() const
  requires (sizeof(T) < 8)` beside `using Base::size;` leaves the class of an i64 the base's, and the class of an i32
  both, which is ambiguous: of functions that are no templates, constraints decide between those of one class alone.
- Two that take the arguments equally well are ambiguous, and so is a name that several bases have and no
  using-declaration decides. A member of a base that a class has twice is ambiguous though a using-declaration names it
  ([class.member.lookup]). Each of them is an error where the name is used.

**A name that two bases have names nothing in the class** ([class.member.lookup] 6). Of `struct Both : A, B {}`, where A
and B each declare a `made`, an `Inner`, ..., every use of such a name is an error: `both.n`, `both + 1`,
`Both::made()`, `&Both::get`, `Both::Own value`, `Both::Inner::DEEP`, `This::made()` in the class's code,
`friend Both::Inner;`, `using enum Both::Kind;`, a constructor's initializer. A requirement or a detection that writes
it does not hold, and a candidate whose signature writes it drops out. The class's own declaration hides both.
- The bases are those that the class has: an instance's as its arguments give them (`Pair<B>` of
  `template<typename X> struct Pair : A, X {}` has A and B), a pack's, two instances of one template, and those of an
  explicit specialization, which may lack the name or have it alone. How many classes lie between makes no difference.
- Names of one type are one name (3), as two bases' aliases of i32 are, and so are the using-declarations of two bases
  that name one static member, one constant, one type or the same static functions, in whatever order, where a
  template's parameter gives the base or stands in the using-declaration too. A base that a class has twice gives it its
  static members and types once, and each of its fields and member functions twice; functions of one name are one only
  where all are static.
- Before a `::` a namespace, a class, an enumeration, an alias or a template is looked for and nothing else
  ([basic.lookup.qual] 1): `Both::Inner::DEEP` is A's where B's `Inner` is a function, and a class's own field `Inner`
  hides no base's class there.
- Names that two using-directives reach at one level go by the same rule ([namespace.udir] 6): functions are one
  overload set, names of one type or one namespace are one name, others are ambiguous, before a `::` too. That is an
  error in a requirement as elsewhere, as a name that no namespace declares is, and in a call by a type's name,
  `Range()`, a function of one namespace beside a class of the other among them. A definition outside its class or
  namespace, `i32 Dial::turn() { ... }`, and a friend function whose `Dial` is two classes there is of neither: an error.
- Where no parameter of a template decides the class, the error stands in the template, one that nothing instantiates
  and a concept too; where one does, it is that of each instance that the program uses.
- `delete` calls the `operator delete` that this lookup finds ([expr.delete] 10), behind a virtual destructor in the
  class of the object ([class.dtor] 13), and of two bases' that serve alike neither: an error. One whose requires
  clause does not hold is not among them.

**An operator's candidates are ranked in one go.** The operators of the left operand's class, free functions and
friends, and for a comparison the candidates it is rewritten with, forward and reversed, are ranked together, by the
rules of every other call ([over.match.oper] 3, [over.match.best]): each operand's conversion, then a function before a
template's specialization, the more specialized template and the more constrained one, then an operator that takes the
operands as written before a rewritten one, and of two rewritten ones the forward one. A member's object is its first
parameter ([temp.func.order] 3), and a reversed candidate's parameters are turned round.
- `out << box` calls `operator<<(Out&, const Box<T>&)` before Out's own `operator<<(const T&)`; `fixed == other`, of a
  const object and one that is not, is `other == fixed` where an operator== takes `other` as what it is; `id == n`, with
  Id's operator==(const Id&) and operator==(const usize&) both taking n by its conversions and Number's operator==
  taking both operands as they are, calls `n == id`.
- Where none is better than every other one, two functions each better for another operand among them, the operator is
  ambiguous: an error, and a requirement of it does not hold. But one as written goes before a reversed one of the same
  parameters, itself or the operator<=> beside an operator<: `a == b` of two objects of a class whose operator== is not
  const, or takes a base of the class (clang and g++ do so with a warning, clang not where a template's two
  specializations differ).
- Constraints decide nothing between a candidate as written and a reversed one ([temp.func.order] 6.2.1, which neither
  clang nor g++ has).
- `==` and `!=` see no tie among a class's operator<=>s, which they call only where one is defaulted, through the ==
  it implies.
- The checker records the function and which way it takes the operands on the node, or that the built-in operator takes
  them; codegen and the interpreter do what it says.

**An operator that does not take the object is no candidate** ([over.match.funcs] 4, 5): one that is not const for a
const object, one qualified `&` for an rvalue, which a value that a call gives, a moved object and a temporary are.
- Where no other operator takes the operands the built-in one does by the class's conversions ([over.match.oper] 3.3):
  `made() + 1` of a class with an `operator+(i32) &` and a conversion to i32 adds the numbers, `made()[1]` reads the
  element of the pointer that the class converts to, `made()(1)` calls the function that a conversion gives
  ([over.call.object] 2), and `&fixed` and `(fixed, b)` are the address and b ([over.match.oper] 9).
- Otherwise the operator is an error, `fixed->x`, `made()[1]` and `made()(1)` too, and a requirement of it does not
  hold.
- Each `operator->` of a chain is chosen by the object that the one before it gives ([over.ref] 1): a reference's is an
  lvalue, a value's or a `&&`'s an rvalue, and const where that is.
- Of two members for an rvalue the one qualified `&&` goes before one qualified `const &`. One without a ref-qualifier
  is as good as either ([over.ics.rank] 3.2.3): their constness decides, then the arguments, so that `made().at(raw)`
  calls `at(Raw&) const &` before a template `at(T&&) const`.

**Of two function templates neither is more specialized where each is by another parameter** ([temp.deduct.partial] 9),
in every call: `f(const O&, const T&)` and `f(const Out&, T&)` given a const Out and a const i64 are ambiguous.

**A defaulted comparison compares its parts by the operators that the parts' own comparison calls.** The bases, then
the data members, an array's elements one by one, are compared as const objects are, a mutable member and the parts of
a defaulted friend's copies as others; an enumeration by its own operators where it has some. The function is looked
up from the class whose comparison it is, once for the checker, the interpreter and codegen (Walker::partComparison).
- `==` stops at the first part that differs. The == that a defaulted operator<=> implies, a struct's implicit one (31)
  and a typed union's (8.5) do too.
- `<=>` takes a part's operator<=>, or its == and its < where it has no operator<=> ([class.spaceship] 2): the < is
  asked only of parts that are not equal. What is neither equal nor less is greater, and where the operator is declared
  to give std::partial_ordering, or orders a typed union's values, only if `b < a` says so, else unordered.
- A part that has neither is an error where the class is compared, which names the part, and a requirement of that
  comparison does not hold.

**An operator on enumerations is ranked with the built-in one.** Where no operand is of a class and one is of an
enumeration, a function is a candidate only where it takes an enumeration operand as its type, or a reference to it,
never where it takes them only through conversions ([over.match.oper] 3). The functions are ranked as any operator's
are, and the built-in operator is one candidate more ([over.built]): it is called where it is better than each of them,
a function where it is better than every other one and than the built-in operator, and otherwise the operator is
ambiguous: an error.
- `a + b` of two Color calls `operator+(Color, i32)`, which takes a Color as it is where the built-in `+` promotes both.
  `operator==(const Color&, const Color&)` takes them no better than the built-in `==`: ambiguous.
- Where both take the operands alike the built-in operator goes before a template's specialization and before a
  rewritten candidate, a reversed one or a relation's operator<=>. `O1 < P0` beside `operator<=>(Plain, Other)` is
  `0 < (P0 <=> O1)`, whose operands the built-in `<` would promote.
- A function of the built-in operator's own parameter types that takes the operands as written stands in its place, a
  relation's operator<=> too, and so does a kpp enum's own member operator (8.4), which is ranked as a class's is.
- `a != b` is `!(a == b)` with the choice that `a == b` makes, the built-in operator where that is it.

## Instantiations own their typed bodies

**An instantiation is a thing of its own, built once.** Each (template, arguments) gets its own typed body when it
is first instantiated, and keeps it: the checker types it, codegen reads it, nothing types it again, and nothing
writes into the template's own tree after the generic pass, which is a read-only pattern. A non-template function is
the instantiation of itself with no arguments. Nested instantiations of the same template (variadic recursion,
`sum<i32, i32>` inside `sum<i32, i32, i32>`), one node needed under two substitutions in one function (a callee's
default arguments for `f<i32>()` and `f<f32>()`), and a lambda body read after its enclosing function was emitted
are no hazards: each is a different instantiation with a body of its own. Any thread can type or emit any
instantiation, and the output does not depend on which thread typed what. The instantiation's identity is the
template's declaration plus its arguments, so lookups by declaration (definitionOf, owningClass, qualified names)
are as for a plain function.

**The shape.** Everything typed for an instantiation is a copy owned by it (the clang model), built once under a
claim-once record keyed by (declaration, arguments in any order, `this` type), by whichever thread asks first:

- GlobalScope::instanceBody: a function's body, parameters and default arguments (the checker's instantiation checks
  build most of them; codegen builds the rest). A callee's default arguments come from its instantiation's copy.
- GlobalScope::instanceInitializer: a data member's default initializer, a class template's static member's
  initializer, a variable template's initializer. A default member initializer is emitted with `this` the object it
  initialises. A constant reads the same copy, typed alone; what is wrong in it a walk of a second copy finds
  (checkInitializer), once for each initializer that code or a constant reads: for those that only constants read once the
  code is emitted (checkReadInitializers), as a check in the middle of an evaluation would wait for other threads'
  evaluations.
- GlobalScope::lambdaInstance: a generic lambda's call operator per set of its own arguments (its parameters and
  body copied, its captures and closure the lambda's).
- GlobalScope::privateInstance: for the one emitter that types a function once per pack element (or `for constexpr`
  element), a copy of the instantiation nobody else reads, typed again per element by retypeFor; its lambdas keep the
  instantiation's closure types, and its nodes the types the instantiation's walk wrote. A copy holding what that walk
  made of its own (a local class or enum, a tuple-like binding's hidden variables, a call's arguments arranged by
  type) is copied again without the types and walked; KPP_CHECK_PRIVATE_COPY=1 compares each copy that kept them with
  one walked so. Code that is written outside a function's body and typed per element has such a copy too, for each
  place that emits it: a data member's, a static member's or a global's initializer (privateInitializer), a function's
  default arguments (privateDefaultArguments), a lambda's call operator and default arguments (privateLambdaInstance).
  It is typed again there alone, never the function that uses it (Emitter::OwnNodes), and under the arguments of the
  instance that it is written in, whichever function calls (a lambda's: GlobalScope::closurePlace).
- Impl::constantsBody and constantsCallOperator: what constants run of a function or a lambda with a `for constexpr` in
  its body, a copy of the instantiation in which the loop has a body for each element, typed for it: the instantiation's
  own nodes hold the types of one element at a time. Its closures, local classes and static variables are the
  instantiation's.

**Member bodies where they are used.** A class instance's member bodies are copied and typed where they are used, as
C++ instantiates a member function's definition ([temp.inst] 11): a call, an operator, range-for's begin/end,
argument-dependent lookup's hidden friend, or codegen's own request; with the class only its virtual member functions
and destructor (the vtable), its member specializations, and every member of an explicit instantiation definition
([temp.explicit] 10). An error in a member nobody uses is no error, as in C++. An instance's error counts where the
program uses the copy it is in: code generation emits the function, takes the initializer or the default argument, or a
constant runs or reads it, one of plain code or of an instance's copy that is used itself.

**A class's instance where something looks into it.** An instance of a class template is checked (its static_asserts,
the names in its declarations, their arguments and their access, its overrides, the values of its unscoped enumerations)
once something looks into it: a name in it, its bases, its layout. That is where C++ instantiates the class, which has
to be complete there ([temp.inst] 2). The instance of an empty pack is one like every other (`Row<>`), the template that
is itself an argument (`Of<Row>`) is none. One that is only named is not checked: a pointer's or a reference's
(`Node<T>* next;`), an argument of another instance, the class that std::Conditional did not choose, a member function's
parameter or result. A reference given on as one to the same class looks into nothing either, nor does one that a reinterpret_cast
or a const_cast makes. What is wrong in such a class for its arguments is no error, and a class whose declarations name
further instances of itself (`typename Sized<List<List<T>>, 4>::Type` in List<T>) has an end. Nor is one made of a
closure or of a class that a template's body declares, as the template is written (`Box<decltype(f)>` of a lambda f that
holds a T): its instances' own are checked. An alias that forms no type for the instance's arguments (`using Type =
decltype(T::value);` of a T without value) is an error where the program names it. The resolver marks the type where it
reads a class's definition or takes the arguments that its declarations are read with (TypeTable::lookInto), but not
where a check of the compiler's own asks what C++ does not ask there (TypeTable::checkAlone). What the declarations of
an instance look into is checked after it, and so on, 1024 deep at most, as clang nests instantiations: "instances of
class templates are nested more than 1024 deep, each in what the one before declares: Row<Array<Array<...". Where a
declaration alone has no end (`using Next = typename Chain<Chain<T>>::Next;` in Chain<T>, or a constant so), its
instance's check meets a bound of the compile-time evaluation (below) and says so there; the thousands of instances it
looked into on its way are not checked.

**No class is its own base.** `struct Own : Wrap<Own>` with `template<typename T> struct Wrap : T` makes Own one, which
only the instance shows. That is an error at the class of the cycle that comes first (one of the program before an
instance of a template, then as they are declared), whichever of them the program names: "Own derives from itself (Own :
Wrap<Own> : Own)". This class does without the base in every other check, so whatever follows bases comes to an end. So
it does where each instance has another for its base: more than 1024 of them, one the base of the next, are an error,
and so is a class with more than 16384 bases, theirs included (`template<i32 N> struct Tree : Tree<2 * N>, Tree<2 * N +
1>`).

**No base clause depends on its own class.** A class is not complete in its own base clause. What asks there about its
bases, for a member by a name that the class does not declare itself, for a conversion to a base or for a function that
argument-dependent lookup finds through one, is answered as of a class without bases, as in C++: `struct Own :
Pick<HasName<Own>, Named, Plain>::Type` derives from Plain where Own declares no NAME. Each such question is asked again
once the bases are known, and a clause whose bases change the answer is an error at the class: `struct Own :
Num<(HasValue<Own> ? 2 : 1)>` of a Num that has a value, "the base clause of Own depends on Own itself: a class is not
complete in its own base clause". So is a clause that needs the bases themselves, for the size of its class, if only in
the body of a function that it calls, and one that depends on another class's, which depends on it. C++ takes the first
answer for everyone, or tells the clause what somebody was told before ([temp.constr.atomic] 3 and [temp.point] 7:
ill-formed, no diagnostic required, where the complete class would give another answer). In kpp no order says which
asker is the first, so whoever asks, and on whichever thread, finds the way round (Impl::BaseQuestion, Impl::goRound),
and every other check takes a class with that error for one with a base that is not known. The members that the class
itself declares may be asked for, and so may its pointers and references, its name as an argument (CRTP), and in its
members' code the class or the class template that is its base, by a name that means the same around the class: `Num<3>`
in a function of `struct Own : Num<Own::count()>`.

**Codegen on all threads.** Codegen emits level by level (the program's functions, then each round of the
instantiations they asked for), the emitters sharing layouts, closures, globals and the output under one lock and
keeping their own caches. Its output does not depend on the threads or on timing: struct, closure and constant names
are hashes of their contents, a lambda's mark in an instantiation is a hash of the arguments as printed, filters and
function-local statics are named by where they are written, module texts are sorted, and every use of a failed
layout or global reports the same error.

## Compile-time evaluation: one interpreter

One interpreter computes every constant, for the checker (template arguments, `if constexpr`, requires clauses,
static_assert, constexpr variables) and for the code generator (static members, variable templates, the values of
globals) through one entry, GlobalScope::evaluate(expression, file, context, arguments, hooks), so the two can never
disagree: "compile-time computation is ordinary code run by an interpreter" (section 3). compiler/src/consteval.cpp
holds the values and C++'s arithmetic on them; Resolver/Interpreter.cpp runs the code.

*What it evaluates.* Ordinary kpp, on the typed tree (an instantiation's own typed copy, so templates need nothing
special). Any function with a body may run, marked `constexpr` or not.
- Values: integers normalised to their type's width and signedness, enumerations with the underlying type they were
  declared with, bool and char of every width (wrapping as their types do), float and double (IEEE, as the target
  computes them), nullptr, a function or member pointer (to compare and to call), class objects (a value per part,
  bases first, then data members in declaration order), arrays, string literals (read-only char arrays), SSE vectors
  (below), and references and pointers into the interpreter's own objects (a local, a field, an element, a temporary
  that a reference parameter is bound to; arithmetic and order within one array, one past the end included). Of a local
  variable of the function that the constant is written in, which is no constant itself, the evaluation has the address
  alone (`static_assert(std::size(names) == 3);` of a local array): reading its value is an error, and so is a constant
  whose value holds that address, as in C++ ([expr.const] 5, 14).
- Expressions: every operator on those values (literals with every suffix and escape, integral promotion and the
  usual arithmetic conversions, modular conversions between integer types, shifts in the promoted left type),
  conversions (implicit and the casts between arithmetic, enumeration and class types along bases), calls of
  functions with a body (free, member, static, virtual, constructors and destructors, templates as the call deduces
  them, lambdas as objects, through function pointers), class operators as the class declares them (member and free,
  `!=` rewritten from `==` and the relations from `<=>`, defaulted ones comparing bases and members in order),
  `sizeof`/`alignof` and field offsets (from the layout, below), the built-in traits, requires-expressions, fold
  expressions (over template packs and function parameter packs), `.*` and `->*`, `dynamic_cast`, class template
  argument deduction, `"type"sv`. The walk types number literals with the same function, so a literal's type and
  value cannot disagree.
- A member function runs on the object where it stands, a part of a larger one included: a virtual call runs the
  override of the object's own class, also through a reference or a pointer to a base of it, and a reference bound to
  a base's part refers to that part. An object whose own class is not known (what a reference bound at run time refers
  to) runs no virtual function: such a call is no constant.
- Statements: local declarations, assignment and compound assignment, `++`/`--`, `if`/`else`, `switch`, `for`,
  `while`, `do`, range-for over whatever a program's takes, `break`, `continue`, `return`, `if constexpr`, `for
  constexpr`, `static_assert`, `assert`. A block's classes, enumerations and aliases, `using enum`,
  using-declarations and `using namespace` name for the statements after them what they name when the program runs,
  in a switch's labels and groups too. A void function runs for what it checks, and its `return f();` runs f.
- What the running code declares is what its names mean, before anything of the class or the program around it, also in
  `sizeof...(rest)` of a lambda's own `auto... rest`. A call gives each pack of parameters its elements, wherever the
  pack stands among the others, and a fold of the comma over no element is `void()`.
- C functions: none has a body to run, but for these over the evaluation's own objects: `strlen`, `memcmp`, `memchr`
  and `strcmp` over chars; `memcpy`, `memmove` and `memset` by the objects' types (a whole object, a scalar's bits as
  another scalar of its size, element runs; anything else is no constant: the evaluator has typed values, not bytes);
  `malloc`, `calloc`, `realloc` and `free` (below).
- Not evaluated: what has no kpp body (other C functions, intrinsics, the C math library, `sqrt` included), inline
  assembly, reading a global that is not a constant, exceptions, reading a value's bytes as another type (`(u32&)f`, a
  cast to a reference that neither a static_cast nor a const_cast makes, [expr.cast] 4, or `reinterpret_cast<u32&>(f)`,
  as C++ has it, [expr.const] 5.15). The library's own constexpr code (Limits, Array, StringView, Span) is ordinary
  code under these rules, with no case in the compiler.

*Limits*, implementation limits that are compile errors when reached: a million steps (statements and expressions
executed) and four million values made per constant, calls nested 512 deep; a build description (build() and
describe() together, "The driver's entry" below) 32 million of each. The error names the constant and the limit
("an evaluation of more than a million steps").

*Errors.* A constant that a context needs (static_assert, a template argument, an array bound, an enumerator's value,
`if constexpr`, a requires clause, a `constexpr` variable) and that does not evaluate is a compile error naming the
first thing that stopped it: "a call to puts, a C function, which has no body to run at compile time", "reads the
global gameTick, which is not a constant", "divides by zero (Math.kpp:12)", "indexes element 4 of an array of 4",
"reads the local x before it is set", "signed overflow in int32 (addition)". Never a silent pass, a guessed 0 or a
fallback to run time. A `const` global that is not needed as a constant and does not evaluate is initialised at run
time.

*Two modes.* Required, for the contexts above: a signed overflow, a division by zero (a floating one too), a
floating result that is a NaN, a float out of an integer's range, or a value out of the range of values of an
enumeration declared without an underlying type ([dcl.enum] 8: `(E)2` for `enum E { A, B }`) fails the constant with
its reason, each as clang 19 refuses it; a floating overflow to an infinity stays a constant, as there. Fold, where a
constant is welcome but not needed (the code generator folding an initializer or an operand, a `const` global that
may become constant data): a failure answers "not a constant", silently, and the caller emits run-time code, and
ordinary run-time expressions keep run-time semantics: signed arithmetic wraps, as the emitted code does, and a
floating value is IEEE's.

*A failed static_assert* says its message, else its condition as written, and a comparison's operand values as a
failing `check` prints them: `static assertion failed: sizeof(Action) <= 128 (184 <= 128)`, `"msg" (8 == 16) (in
Wide<char>)`; none for two literals (`1 == 2`) or a value that is no number (an enumerator, a pointer), from the
checker's constants or the code generator's layouts alike. The language server's hover shows the same
(docs/editors.md).

*Nesting is counted as if nothing were cached*: an answer never depends on which thread does the work or how deep
its stack already is. Constants nest 1024 deep, the one asked included (a name's value needing the next one's: a
template recursion; `constexpr i32 v = Sum<1022>::value;` nests 1024, v then Sum<1022> down to Sum<0>), and calls 512
deep, [implimits]' recommended limits and clang's defaults. A cached answer (a static member's value, a trait's
answer, a class's layout, a partial specialisation's match) keeps how much deeper its own computation nested, and an
asker it answers nests that much deeper; past a bound the evaluation trips: no answer, why "constants nested more
than 1024 deep", and nothing computed while it tripped is cached. Each cached computation also has its own budget of
steps and values and its own const globals' values. So has the walk of an instance (a function's, a class's, a
lambda's) and of a constant's initializer, which the evaluation that needs it first runs: the constants written there
are no steps of that evaluation, which takes as many as the next one to need it. A constant function's call on no
object, its parameters all by value, is cached by the function and its arguments' values, but within its asker's
budget: an asker it answers takes the steps and values its run took, as running it there would, and a run that read
what the evaluation keeps for its later reads (a const global's value, a class's layout, a static variable) or left
memory allocated is not cached. C++ compilers count only the instantiations not made yet, so
whether a deep recursion compiles depends on the order things are asked; kpp's declarations have no order and its
threads no fixed one, so the count is the one with nothing made before ([differences][diffnest]). Every thread kpp
starts has the same stack, 1 GB reserved (host::compilerStack: /STACK on Windows, glibc's thread default and main on
a thread of its own on a POSIX host; the compile server's build thread), so the bounds come before any thread's
stack ends; running out of it anyway is a trip, never an answer. A cached computation (and a partial
specialisation's match, cached or not) is computed as if asked from the top, whoever asks it from how deep, and
cached computations nested in one another count as a third bound, 4096. So is a declaration's type, and an alias
template's type under its arguments; a written type's own parts (a pointee, a template argument) take no step of
depth, only a name leading to another declaration's text does (the parser bounds how deep a written type nests). A
declaration keeps how much deeper its type's computation nested beside the type (Decl::typeNeeded), and a type under
a substitution, kept in no declaration, is computed once within the outermost such computation, and a known one is kept
by the declaration and the arguments, as a template parameter's default, a class instance's bases and a variable
template's value are; a static_assert's are kept apart (its layouts are the code generator's), and one that needed a
layout is not kept. A declaration whose
type is asked while it is being computed, under the same arguments if any (a C struct's member `UOW UOW;`, the name
finding the member before the typedef; a class template's member whose return type names its class's next instance's,
`S<n - 1>::next`, in the template's own check, where `n - 1` is not known), has no type there, at once, and the
computation takes the name's other meaning; a computation a cycle was
cut through from outside it is not kept (it holds for the way in, not for every asker). Nor has a template
parameter's default that is asked while it is being computed under the same arguments. Past 4096 levels the
variable whose type it is gets the error "the type of d: ... nested more than 4096 deep" (clang's bound is 1024
nested instantiations). Since nothing computed while it tripped is cached, a recursion with no end that names itself
twice would try each of its ways to a bound: after 256 trips within one outermost cached computation nothing more is
computed in it. The code generator emits a static member of a class template's instance where an
initializer first names it, inside the startup function of the member being built, so such members nest too: past
1024, one inside the next, the next is an error, "static members of class templates' instances nested more than 1024
deep", and is not built (`static i32 value = N + Count<N - 1>::value;` asked from Count<-1>; clang stops at the same
Count<-1025>). A constexpr variable, or a const integral static member initialized in its class, that is no constant
(the checker's error or the code generator's) gets no startup function either, whose initializer would name the next
instance's member: a build ends at a recursion with no end as a check does.

[diffnest]: differences-from-cpp.md#constants-nest-1024-deep-counted-with-nothing-made-before-built

*Layout.* The constants the front end evaluates (template arguments like `AlignedBytes<sizeof(T), alignof(T)>`,
array lengths, `if constexpr`, requires clauses) take class layouts from Resolver/ByteLayout.cpp, which follows
Codegen/Layout.cpp's buildStruct, alignPadding and fieldsSize rule for rule (the vtable pointer, polymorphic bases
first, empty bases and [[no_unique_address]] members without storage, bit fields by MSVC's or SysV's rules, #pragma
pack, alignas, `when` members, MSVC's push back after a vtable pointer) and a closure's fields from its captures in
the code generator's order. A static_assert or a constexpr variable that needs a layout stays the code generator's,
with its own. The code generator checks every layout a constant took against its own and reports a difference as a
compiler bug at the class (Emitter::checkFrontLayouts), so the two copies of these rules never differ silently: a
change to one is made in the other.

*alignas* on a class, a data member, a global, a static or a local, as C++. A name in it is a constant, the alignment,
or a type, whose alignment it is ([dcl.align] 3), one behind a template's parameter, `alignas(T::Own)`, as the
instance's argument has it. LLVM aligns a struct field only to its type's ABI alignment, so where alignas asks for more
(on the class, on a member, or a member's class has it) the padding C++ puts before such a member, and at the end of the
class, is written out as `[n x i8]` fields, and the class keeps the size and the alignment sizeof and alignof give; an
object of such a class, and a variable with its own alignas, gets an explicit `align` (its alloca, its global). So does
an array variable of 16 bytes or more on x86-64, whose ABI aligns it to 16 whatever its elements ask for: code that
reads `f32 r[4]` through an `__m128*` counts on it (the type keeps its own alignment). A union's storage is integers of
its alignment up to i128, so a member aligned to more makes the union over-aligned the same way. The heap is malloc's 16
bytes; `new` of a type aligned to more (C++17's aligned allocation) takes a block of its alignment, _aligned_malloc on
Windows and aligned_alloc elsewhere, and delete, a delete through a virtual destructor (the class's deleter) and the
unwinding of a throwing constructor give it back by _aligned_free or free; new[] of one too, with a cookie of the
element's alignment before elements that have a destructor, as clang's. In a program with allocation functions of its
own they are the global ones taking a std::align_val_t after the size, the library's (allocateBytes and freeBytes) or
the program's (see "Allocation functions"). The library's containers take the blocks and nodes of such elements the same
way: allocateBytes(bytes, alignment) and allocateArray<T> (its work, for any element's size and alignment, is
allocateElements), given back by freeBytes and freeArray (stdlib/core/Sizes.kpp).

*Constant data.* The interpreter computes a global's or static member's value as the type it initializes
(GlobalScope::evaluateInitializer, the declared type given, so that `Flags f = {A, B};` is a Flags); the code
generator lowers what it can to an LLVM constant (`constantText`) and builds the rest at startup. A value computed
once is cached by (declaration, arguments), thread-safe like the instantiation records, so that `Limits<i32>::max()`
or a table is computed once per program. The values it may lower, and how they are laid out, are the contract written
above ConstValue in consteval.hpp: Objects' parts bases then members in declaration order, bit fields each a part
already fitted to its width, arrays one part per element, Pointers into arrays the evaluation made (string literals, a
brace list's elements), an Address of a declaration or of a part of a variable (`&origin`, `&table[1]`, a function, a
function's name decaying to a pointer: the declaration, the class template instance it belongs to, a function
template's arguments and the path into the value), and a MemberPointer (`&Point::y`, `&Calc::mul`). Pointers to data
members, alone or in arrays, are constant data, and so is a scalar whose braced initializer (`{ID(-1)}`) the fold did
not read. Brace lists are values until their type is known (an argument, an element of another list), an object among
their elements with its value category and its place; an InitializerList is an array of the elements and the list's
pointer and count, and a class's InitializerList constructor comes first in list-initialization. A bit field holds its value at its width, an unnamed bit field takes
no aggregate initializer, a member initializer is a direct-initialization, explicit(cond) with cond false converts, a
function template called with the running function's parameters deduces from their values, and a literal is read from
the tokens of the file it was parsed from.

A pointer cast to a pointer type that it does not convert to (`(Handler)&open`, `reinterpret_cast<u8*>(&x)`, `(Item*)1`)
is no constant expression, but the data of a global or of a static local that needs none holds it, as g++ and clang++
emit it: a table of handlers (Python's methods, oneTBB's links) is in place before any startup code runs. It is stored
and copied there; an initializer that compares one, moves it or reads through it runs at startup. A reference bound
through such a cast (`Shape& shape = reinterpret_cast<Shape&>(x);`) is x's address from the start too. The address of a
thread_local variable is no constant: a global initialized with it has that of the thread that starts the program, a
static local that of the thread that runs its declaration first, and a constexpr variable is an error.

*Objects of the run.* The interpreter runs the program's object lifetimes, so that build.kpp can compute with Vector
and String (section 12):
- Copies and moves run the class's own copy and move constructors with C++'s value categories: `T b = a;` copies, as
  do `T b(a)`, `T b{a}`, `T(a)`, `T{a}` and an aggregate's `W b{a}`; `static_cast<T&&>(b)`, `move(b)` and
  `forward<T>(x)` of an rvalue move (the source's place given to the constructor, so a move empties it; an xvalue
  whose place the run does not know, `move(v[0])`, is no constant). A by-value parameter is copied or moved from its
  argument, an initializer is evaluated once, a prvalue initializes its object directly, an implicit copy or move runs
  the members' and elements' own, and `return v;` of a variable is the result, as section 23 has it.
- An operator's operand, an object that is called and a member call's object are evaluated once, to the value and the
  place they name with what they are, an lvalue or an object that ends, const or not: `x == v.front()`, `*it++ + 1`,
  `(a = b)[1]`, `counters[i++]()`, `total += handle->count`. The function chosen for it, the class's or the
  enumeration's, runs on that object where it is, and the expression is what the function returns: a value, or the
  object that its reference refers to (`(a += b) = c`, `choose().increment()`, `front().a = 7`). A function that is
  not const, run on an lvalue whose place the run does not know, would change a copy: no constant. An operand taken by
  reference is read after the others were evaluated (`one == bump(one)`, `= default`). A call whose reference result a
  reference is bound to runs once: a result that refers to a constant (a global's element) is its value, one that
  refers to no object the run holds a place of is no constant.
- Destructors run where the program runs them: a scope's locals at its end, the last first, also on return, break
  and continue; a by-value parameter's at the end of its call; a temporary's at the end of its full expression (one a
  reference parameter binds, the object a member function runs on or a member is read out of, a value discarded, one
  that a conversion, a condition or an assertion reads, a class prvalue converted for a parameter of another type);
  members after the body, then bases; an array's elements the last first. A local reference bound to a temporary or to
  a part of one extends the whole temporary as it does in the program ("What a reference binds, and how long a
  temporary lives"); a read through one whose temporary has ended is an error that says so. The run destroys only what
  it knows it made: a binding that copies an object it could not refer to is never destroyed and gives no address.
- The elements of a brace list are objects of their own, made as the program makes them: a prvalue is the element
  itself, an lvalue is copied, an xvalue moved, and one of another class converted, then destroyed with the full
  expression if it is a temporary. The array of an InitializerList is a temporary of the full expression too; one that
  a variable's initializer makes, for the variable or a part of it, is destroyed after the variable. All elements are
  evaluated before the first becomes an object (the program makes one of each before it evaluates the next); one whose
  object a later one changes, `{s, T(move(s))}`, is what it was before.
- The run takes the address of its own locals and parameters (`&x`, an array decaying to its first element) and
  works through it as through any pointer: `*p`, `p->m`, `p[i]`, member calls, arithmetic and order within an array,
  comparison; an address into a local whose lifetime ended is an error naming it, never the value it had nor what
  took its place. An evaluation whose result points at one of its own objects is no constant. An object whose
  constructor keeps `&this`, or the address of a part, holds the address of where the object is made: an unnamed one is
  made in the variable, member, element or parameter that it initializes, and its pointers into itself with it; a copy
  keeps the addresses of what it was copied from, as the program's does.
- A local is made where it lives: its constructor runs with `this` the local, whatever initializes it (arguments, a
  brace list, a copy or a move), and a destructor runs on its object where it is (a local, a heap block, an explicit
  `p->~T()`), so that an object pointing at itself (a List's sentinel) works at compile time. An array's elements are
  made one after the other, each by its own initialization. A constructor makes its bases, then its members, in
  declaration order whatever order its initializers are written in, in the object where it is made, so that an
  initializer, a default member initializer included, reads the parts made before it, `this` and their addresses; one
  not made yet is unset, no constant. A constructor's initializer may name a base through an alias (`using Leaf =
  TupleLeaf<...>;`, `: Leaf(head)`). A constructor's parameters bind their arguments as a function's do: a by-value one
  is copied by its class's copy constructor (moved from an xvalue) and destroyed when the constructor returns, a
  reference given a prvalue refers to a temporary of the full expression, which a move empties and that end destroys;
  copy-initialization through a converting constructor binds the initializer by its value category (`Optional<String> o
  = s;` copies s, `Optional<String> o = String("x");` moves from the temporary). A constructor is chosen, and a
  constructor template's parameters deduced, by the arguments as written, a class object's value category included: an
  lvalue is copied, never moved, through a pack too. Where the values' types leave two constructors equally good, the
  types the walk gave the written arguments decide. Constructors inherited by `using Base::Base;` and constructor
  templates run; implicit conversions take the constructors the walk converts with.
- References are aliases: a local reference, a reference parameter or a reference member refers to the object it is
  bound to (a reference member holds its address, however its class's object is made: `{.reference = other}`,
  parentheses, a default member initializer), never a copy of its value; one bound through a cast to a
  reference type, through move() or forward() or a call returning `T&&`, refers to the object too. A local rvalue
  reference bound to a temporary holds the temporary as an rvalue reference parameter does and may change it. A string
  literal or an array binds a reference to an array (`const char (&)[4]`, a forwarding `T&&`). A structured binding's
  names refer into its hidden object, and `c ? a : b` is one of its operands where it is one at run time ("What
  `c ? a : b` is" in More language rules). A part of a temporary or of an object that ends does so too: `make().name`,
  `make().*member` and `move(line).items[1]` are moved from, a const one copied. A conversion function gives a value of
  the type it names, or the object that its reference refers to. A reference given a bit field holds its value.
- A virtual call runs the overrider of the most-derived object that its object is a base part of, wherever a pointer
  or a reference to that part leads, and in a base's destructor the base's own; an object given by value is sliced. A
  function named with its class (`A::f()`, `super::bump()`, `b.A::f()`) is that function, run on the object's part of
  its class. `dynamic_cast` reads the complete object a base part belongs to: a pointer becomes one to it, or to its
  part of the class asked for (a cross-cast to a second base), else the null pointer; a reference the same where it
  is, and no constant where it has no such part (at run time it throws BadCast).
- `o->f()` and `o->x` of an object of a class with operator-> run its operator-> where the object is, and a class
  object one returns runs its own in turn, down to a pointer.
- A lambda is a value, its closure, whose captures by copy are copies and by reference (and `this`) addresses, its
  body run where it is written whoever calls it, on the closure where it is; a generic lambda's call runs the instance
  of its call operator for the arguments the call deduced. A closure's copy and move copy and move what it holds. A
  `mutable` lambda's body may change its copies, which keep the change for the next call; in a lambda that is not
  `mutable` the copies are const, and writing one is a compile error.
- Unions hold one member alive as C++ does: writing one ends the others, reading another is no constant; a member no
  initializer names is not made. Anonymous struct and union members name their fields as the class's. A typed union is
  made from a value of one alternative's type or from a tag and value; its alternative (`v[V::Number]`) is read and
  written where it is, the union holding it (else no constant), and it is destroyed by destroying the alternative it
  holds.

*A constexpr variable needs its constant.* A `constexpr` (or `constinit`) variable, global, static member or local,
whose initializer the interpreter cannot evaluate is an error ("the constexpr variable x is no constant", with the
reason when there is one), never a variable initialized at run time (C++ [dcl.constexpr] 10). It is checked where
its type is known, as a static_assert is: a template's instances, not the template; one whose value needs the code
generator's exact layouts is the code generator's, which reports it the same way ("the constexpr variable x is no
constant the compiler could evaluate"). A value the interpreter computes that no LLVM constant expresses yet (a
typed union's) is built at startup, as "Constant data" has it; a global built at startup before such constant data in
its file reads it, as C++'s constant initialization has it.

*Allocation.* `new T(args)`, `new T[n]{...}`, placement new of one object into the evaluation's own objects (an
array's is an error), `delete` and `delete[]` (destructors run) allocate from memory that belongs to the outermost
evaluation (C++20's transient allocation): all of it is freed before the evaluation ends, else "memory allocated at
File.kpp:7 is never freed"; a read of freed memory, freeing twice, and `delete` of what `new[]` allocated (or the
other way) are errors naming where. `malloc`, `calloc`, `realloc` and `free` allocate from the same memory as the
library does: bytes, typed by the first cast to `T*` (`(T*)malloc(n * sizeof(T))`: n objects of T, uninitialized;
calloc's zero) or by a placement new into them; objects built there by placement new and ended by an explicit
destructor call (`slots[i].~T()`); realloc moving trivially copyable elements; `free` of what malloc did not allocate,
twice or through a pointer into a block, and `delete` of malloc's memory, are errors naming where. With them the
library's Vector, String, Map and Optional work in a constant (`Map<i32, String>::emplace(2, "two")`,
`Vector<String>`).

*isConstantEvaluated.* `if consteval { A } else { B }` and `if !consteval` (C++23) work: A runs in a compile-time
evaluation, B in the program, and B is the only branch the program holds (the code generator emits nothing of A, nor
anything only A calls). The library's `isConstantEvaluated()` (std::is_constant_evaluated) is built on it: true at
compile time, false in the program. The library's String uses `if consteval` to keep its heap representation at
compile time, since reading its small-string union's inactive member is undefined behaviour in a constant
evaluation; its run-time code, size and speed are the same as without it. Open: whether String's run-time reading of
that member is acceptable.

*The driver's entry.* `GlobalScope::runBuild(configuration, error)` computes a build description in the interpreter,
without building an executable: a `Project` default-constructed, `build(project)` run, then `describe(project)`,
whose String's characters it returns; both are destroyed after, so memory left allocated is an error as in any
constant. When that is no constant, the error names the innermost statement that failed and why ("build.kpp:6: a
call to puts, a C function, which has no body to run at compile time"). `kpp --run-build CONFIGURATION files...`
prints it; `--run-build debug,release` prints each in turn, which is how kpp describes a project (through the
compile server; projectlib's `describe`). A write into a value no other value shares changes it in place instead of
copying it.

*SSE vectors.* An SSE vector value (`__m128`, `__m128d`, `__m128i`) is a constant: an object of the vector type
holding its lanes, made from a brace list or a functional cast (`__m128{x, y, z, w}`, `__m128d{}`, `return {x, y};`
in a function returning one), the list's values in order converted to the lane's type and the rest zero, as at run
time ("Smaller rules of C++"); a vector of the type given alone is that vector. Constexpr functions and constructors
pass, return and hold one, and a `constexpr` global of one is constant data (`<4 x float> <float 1.0, ...>`). No
`_mm_` operation runs at compile time: the code generator builds them by their names, and MSVC's and clang's
intrinsics are not constexpr either; a constant that needs one is "no constant: a call to _mm_set1_ps, an SSE
operation, which has no body to run at compile time". Arithmetic on the lanes at compile time (`+ - * / & | ^`,
`v[i]`, which clang allows) waits until a program needs it.

*Floating point* at compile time is the host's IEEE arithmetic for `+`, `-`, `*` and `/`, and nothing from the C math
library. Not built yet: `sqrt`, which is to be the host's too (the library's has no kpp body). Signed overflow at
compile time is an error, as in C++, while folding keeps wrap-around.

## The core language

What the sections above leave as C++ has it, and the rules kpp adds there:

- **Files and scope.** No `#include`; the project is the set of files given to the compiler. Every top-level
  declaration is visible in every file, in any order. Namespaces as in C++.
- **A scope declares a name once, as in C++** ([basic.scope.scope] 4). A second local of a name its block already
  declares is an error, "'x' is declared twice in this block", whatever the two are: variables, structured bindings,
  classes, enumerations, aliases or an unscoped enumeration's enumerators, in one declaration too (`i32 a = 1, a = 2;`).
  A body's outermost block is in the scope of what is declared for it ([basic.scope.block] 2): a function's, a
  lambda's or a handler's parameters, a lambda's captures, and what an if, a for, a while or a switch declares in its
  parentheses (a range-for's variable), so a local of such a name there is an error too. A case group is a block of
  its own in the scope of its switch's parentheses ("No implicit fallthrough", rule 4), and the implicit else after an
  `if constexpr` (7.4) is statements of the block it is written in. Two parameters of one name are an error, and so is
  a lambda's parameter of the name of a variable it captures (`[x](i32 x)`, [expr.prim.lambda.capture] 5). A nested
  block, a lambda's body and the parentheses of an if, a for, a while or a switch inside a block may declare a name of
  the scope around them, hiding it to their end. No clash, as in C++: a class or an enumeration declared ahead and
  defined later, `extern` declarations of one variable, an alias repeated with the same type, a class or an
  enumeration beside a variable, an enumerator or a function of its name (which hides the type's name), and `_`, which
  declares a name of its own each time (7.7) but as two parameters. Two `when` declarations of one name clash where
  both conditions hold (section 19). A class's members declare their names once too ([class.mem] 5): two data
  members of one name, static or not, a data member beside a member function, an alias or an enumerator of an
  unscoped enumeration the class declares, two aliases of one name (of one type too, as clang and GCC have it in a
  class) and two definitions of a nested class are errors, "x is declared twice in Point". Member functions of one
  name are overloads, and a nested class or enumeration beside another member of its name is hidden by it (an alias
  beside it may name it: `typedef struct Node {...} Node;`). An enum class names each enumerator once, and a typed
  union each alternative. A specialization of a static data member template declared in the class (`values<Named<T>>`
  beside `values`) declares no name of its own.
- **What is written outside its scope is defined once, too** ([basic.def.odr] 1). A second explicit or partial
  specialization of a class, a variable or a function template for the same arguments, and a second definition of a
  member function, a member template, a constructor, a conversion operator, a static data member or a member's
  specialization for one instance, are errors in whichever file they stand: "this specialization of Rank is defined twice
  (first at line 12)". A specialization of a static data member without an initializer only declares it where another
  gives it a value ([temp.expl.spec] 14). kpp does not take yet a class, a class template or a static data member
  template of a class template specialized for one instance of it (`template<> struct Outer<f64>::Inner {...}`), nor a
  partial specialization of the latter outside the class: errors that say so.
- **A definition outside its scope stands in a namespace around it** ([namespace.memdef] 2, [class.mfct.non-inline] 1).
  `i32 Box::size() const {...}` of a class of namespace `tools` stands in `tools` or a namespace around it, written with
  the names from there on (`tools::Box::size`), and a `::name` in the global namespace alone. Elsewhere it is an error:
  "tools::twice is defined in namespace shapes, which is not around tools".
- **Argument-dependent lookup, as in C++.** An unqualified call `f(args)`, and an operator, also finds the functions of
  its name that the namespaces associated with its arguments declare ([basic.lookup.argdep]): the innermost enclosing
  namespace of each argument's class, enumeration or lambda (through pointers, references, arrays, functions and pointers
  to members), with the one around it where it is an inline one, of its bases and of the types and templates among a class
  instance's own arguments, those that an explicit or a partial specialization stands for too, the global namespace
  included, and the hidden friends of the associated classes ("struct and class"). A base's arguments and those of the
  class around bring none, and a template among the arguments (`Of<Row>`) neither its friends nor its bases: its
  namespace alone, and the class that it is a member of. What a
  using-declaration of such a namespace names is its own; what a using-directive there nominates is not, nor what a
  namespace around it declares. A file's `private` functions join, as ordinary lookup has them (section 15), for a class
  private to the file too. The functions found both ways are one overload set. It does not apply when ordinary lookup
  finds a class member, a local or something other than a function. Without it the converter would have to invent a
  qualification for each unqualified call that C++ resolves so (`shortNumberFormat(time,
  StringUtil::Compactness::Loose)` from namespace TimeUtil), a language rule hidden in the converter.
- **An operator's free functions, as in C++.** An operator of a class or an enumeration finds the free functions of its
  name that argument-dependent lookup finds and those that a call of the name written in its place finds past the
  members of the classes around it ([over.match.oper] 3.2): those that a block's `using one::operator+;` or `using
  namespace one;` brings in, from there to the end of the block, else those of the innermost namespace around the code
  that has the name, with what its using-declarations and using-directives bring there. A member of the name hides none
  of them. They are ranked together, with the members of the left operand's class and the built-in operators.
- **A range-for's begin and end.** Over a class with both as members, `for (T x : range)` calls `range.begin()` and
  `range.end()`; over any other class, a pointer (`for (Item& item : &this)`) and an enumeration's value it calls the
  free functions `begin(range)` and `end(range)` that argument-dependent lookup finds, as C++ does ([stmt.ranged] 1).
  Where that finds none that takes the range, it calls those that a call written in the loop's code finds: a program
  adds no function to a library's namespace (section 16), so its file's `private` pair makes a library's class a range
  there. Two that take the range equally well are an error, as in any call, and so are functions private to other code:
  "a range-for over Shelf, which has no begin() and end(), neither members nor free functions that take it (begin is
  private to load)". A loop in a constant calls the same functions.
- **A range-for's variable** is declared from each element as `T x = *iterator;` declares it, where the iterator is a
  variable, no const one and no object that ends: an element that `operator*` returns by value is the variable itself,
  or the object that `const T& x` and `auto&& x` refer to, and lives until the body has run. `T&& x` binds such an
  element, and one of another type converted; over elements that are lvalues of `T` it is an error, as `T&& x = lvalue;`
  is.
- **A range-for over a list** (`for (auto x : {a, b, others...})`) runs over an array of const elements, one made from
  each, which the end of the loop destroys. They are all of one type, that of the first which is no list in braces, and
  a list initializes one (`{Pair{1, 2}, {3, 4}}`); a pointer that converts to that type without a cast does
  (`{&constant, &object}`), and any other element of another type is an error, `{1, 2.5}` too.
- **Class template argument deduction, as in C++.** `Box b("hi")` deduces the class's arguments from a constructor, from
  a deduction guide (`Box(const char*) -> Box<String>;`, `template<typename... Ts> Overload(Ts...) ->
  Overload<Ts...>;`), or, for an aggregate that has no guide, from its bases and data members in order (C++20; a pack of
  bases, `struct Overload : Ts...`, takes the remaining elements), its values in braces, in parentheses or a new's, and
  with names (`Named{.b = 7}`) from the members named. The initializer of a variable is then checked as one of the class
  deduced: `Plain p{1, 300};` narrows as `Plain<i32> p{1, 300};` does. A guide competes with the constructors by its
  conversions and wins a tie; an explicit guide is no candidate for copy-initialisation (`T x = ...`). A list in braces
  is first given whole to the constructors and guides that take an InitializerList, `Box b{1, 2}` to
  `Box(std::InitializerList<T>)`, and only where none of them takes it its elements to the others. Two that take the
  arguments equally well and give different classes are an error that names both. A guide's constant template parameter
  of a named type (`template<typename T, Count N> Fixed(T (&)[N]) -> Fixed<T, N>;`) is a constant, as a function
  template's, and so is an out-of-line static data member definition's. A guide names a class template that its file
  sees and gives an instance of it; any other is an error ("'Box' is not declared (a deduction guide names its class
  template)", "is private to PATH", "is no class template", "a deduction guide of 'Box' gives an instance of it:
  'Box(...) -> Box<...>;'"), as is what is not declared among its own names. With nothing to deduce from (`NP p;`,
  `NP()`, `new NP`) a pack is empty and a parameter takes its default, a class of no constructor having the guide of
  `C()`; a template's own walk leaves `NP p;` to its instances, as the name inside the class is the injected one, in a
  specialization that specialization. A variable whose arguments are deduced keeps its declaration's const and volatile
  (`const Box b{1};` is a const Box<i32>).
- **Packs of bases.** A pack of base classes (`struct Overload : Ts...`) is a base per element of its pack, and so is
  the expansion of a pattern, `struct Many : Leaf<A>...` ([temp.variadic] 5), whose `Leaf<A>(a)...` (or `Ts(ts)...`)
  initializes each base from the pattern's element: as many as the packs in the initializer's name have elements, none
  for an empty one, and an element that names no base is an error.
- **Closures.** A lambda's closure may be a base, its captures its subobject, converting to it as to any base. A
  closure type's call operator is a member function for lookup and overload resolution, as in C++
  ([expr.prim.lambda.closure] 4): `using Ts::operator()...;` names the closures' call operators, one overload set
  with the class's own, ranked by the one rule (a generic lambda as a template), and a call through the class
  (`Overload o{[](i32) {...}, ...}; o(41)`, the overload-set idiom given lambdas) calls the chosen lambda on its base
  subobject; two that take the arguments alike are an ambiguous call. A closure's traits and its destructor's
  exception specification come from what it holds by value as the code generator lays it out (the same capture
  analysis, which the layout checks against): with a lambda-capture (`[=]` taking nothing included) no default
  constructor and a deleted copy assignment ([expr.prim.lambda.closure] 15), its copies, moves and destruction
  trivial, nothrow or potentially-throwing as its parts', and a class holding one by value overrides a noexcept
  destructor by what it holds. Code, a requirement and a constant go by the same: `f = g`, `F{}` and `Holder<F> h{};`,
  a copy assigned to an object that holds one, are errors where the lambda captures and work where it does not; a
  typed union that holds one ends it and builds the other in its place (8.5). A lambda written in a type,
  `std::UniquePtr<T, decltype([](T* p) { free(p); })> one(p);`, has one closure type in each instance of the template
  around it, which every use of `one`'s type there names.
- **A closure converts to a pointer to function** only where its lambda has no lambda-capture (`[=]` taking nothing has
  one), and only to the pointer to its own function, its call operator's parameter and result types, a generic lambda's
  instance chosen by the pointer's ([expr.prim.lambda.closure] 8): `+closure`, overload resolution, isConvertible and
  the code generator alike. It is a user-defined conversion ([over.ics.user]), so a class that has a constructor from
  such a pointer is made of a lambda directly (`Runner runner([] {});`), never for a parameter or by `=`. That pointer
  is a constant, as C++17 makes the conversion constexpr: it initializes a constant, a constant table's element or a
  static constexpr member, a call through it in a constant expression runs the lambda's body, and the code generator
  writes it as the address of the lambda's thunk, emitting the call operator of a lambda that no function's code holds
  (one in a namespace-scope constant, or in a class template's static member under the arguments of the instance that
  made it) where the address is written. A lambda written in a function has its call operator in that function's code,
  which a template's instance has only where something uses the instance: the constant uses the instance whose run made
  the closure, as a call of it does, so that instance is emitted too. A static or a global holding the pointer to one
  written in a function of a local class, in a consteval function or in the body of a lambda that is called once the
  function around it has returned is set at run time. Not built yet: such a pointer as a constexpr global or static
  member (an error that says so).
- **Lambdas in a pack expansion.** A lambda in the pattern of a pack expansion or a fold is a closure per element, each
  of a type of its own ([temp.variadic] 5). It is a part of the pattern by what it names of a pack without `...`: a
  capture (`sumOf([&args] { return args * 10; }...)`), which holds its own element, or a name in its body (`([&] {
  use<Ts>(args); }(), ...)`), which is that element's, a default capture holding it. `[&args...]` holds every element,
  and `[&args]` outside an expansion is an error, the pack not expanded. In all of the lambda's code (its default
  arguments, requires clause, parameters and result type, its body, the lambdas in it, what a class or an enumeration
  that it declares has, a `static_assert`) a pack's name is that element, and the whole pack where it is expanded there:
  `([](auto x) { return count<Ts...>(); }(args) + ...)` counts all of Ts for each x, and so do `sizeof...(Ts)`, a fold
  and a pack of parameters, `[](Ts... more)`, which is the lambda's own. It is its class's code, in a generic lambda
  too: the class's own name is the class there, and its private members are known. What such a lambda declares (a
  variable, a static one too, an alias, a constant, an array) is its own element's, also in an expansion or a fold in
  its body, which takes the same pack whole: `([&] { Ts copy = args; (use(copy, args), ...); }(), ...)` gives `use` each
  element's copy with every one of `args`, and the closure holds every element, each once. A capture's initializer names
  what is around the lambda, as everywhere ([expr.prim.lambda.capture] 6): `[value = std::move(value)]` takes the
  element of a pack of that name. A pack that a lambda captures (`[...held = args]`) is to the lambdas in it what a
  function's is. An `if constexpr` in a lambda of a pattern takes the element's branch. The type checker names the
  closure of element i by the instance's arguments and i (in an expansion inside another one, by the element of each),
  the same in the instance's walk and in the code generator's for that element, so that the closure built is the one a
  call deduced. A constant's run has the closure of each element too, called where it is written or given to a function,
  `all([&] { return args; }...)`.
- **A lambda's parameters may expand a pack of the template around the lambda**, `[](Ts... each, auto... more)`: in an
  instance the closure has a parameter for each element, none for an empty pack. A call, a requirement,
  `std::isInvocable`, a class derived from the closure and a constant's run count and match the arguments by them.
  `[](i32 n = 1, Ts... rest)` takes as many arguments as it has parameters, and leaves out n only for an empty Ts.
- **What a function's code declares** (a class, an enumeration, an alias, a constant) is what its name means there, also
  where the program has one of that name, and in the values of an enumeration's own enumerators and in its functions
  ([basic.scope.pdecl] 3): in an expression, a type, a base clause, `members(T)` and the other reflections, a template's
  argument, the type of a template's constant parameter (`template<Kind K>` in such a class or of a lambda), and for a
  constant. The body of a lambda is such code wherever an expression holds the lambda: in a function's body or its
  signature, the initializer of a variable or a data member, a default argument, a requires clause, a template's
  argument, the default of its parameter, a base clause, an alias's type, the operand of `noexcept`, `alignas`, `sizeof`
  or `decltype`, an array's bound, an enumerator's value. In a template it is each instance's own, with every part of it
  (the default arguments and the requires clauses of its member templates, the alternatives of a typed union), in a
  lambda with template parameters (`auto` ones too) each instance's of its call operator, in the pattern of an expansion
  or a fold and in the body of a `for constexpr` each element's. The members of such a class, the enumerators of such an
  enumeration and the parameters of a template in the class hide what the function declares ([basic.lookup.unqual] 7,
  10). A constant that a lambda reads without capturing it, or that a member function of such a class reads, is the one
  that the name means there, however many functions, blocks, instances and elements have one of that name. Not built
  yet, an error: an `enum class` or `flags` declared in a lambda inside a template's arguments.
- **nullptr is the null pointer; the literal 0 is no pointer.** An integer 0 of kpp's own sources that would become a
  pointer or member pointer without a cast is an error at the 0 itself: "the literal 0 is no pointer: write nullptr"
  (an initializer, a member initializer, a brace list's element, an assignment, a comparison either way round, an
  argument, a return, a template's return; a C header's constant of 0 too, "an integer 0, `Z_NULL`, is no pointer", and
  a constant of kpp's that is 0, "an integer 0 is no pointer").
  `--zero-null-warnings` makes it a warning. `take(0)` with `take(i32)` and `take(Entity*)` is take(i32). Of
  overloads C++ finds alike, one that would take a literal 0 as a pointer is no candidate while another remains:
  `take(0)` with take(u64) and take(const char*) is take(u64), where C++ finds the two conversions alike and the call
  ambiguous. One that C++ prefers, its pointer conversion the better (`show(0)` with show(const char*) and show(Big),
  Big made from a u64), stays the choice, and its 0 is the error above, never another overload's call. So is the 0 of
  `Name n = 0;` where C++ calls Name's converting constructor of a pointer, and Name has another taking a number, explicit
  by default. Imported C keeps C's rule (its 0 and NULL are null pointers).
- **A value converts without a cast only as in C++** ([conv]). A pointer converts to the same type with added
  qualifiers (at every level as [conv.qual] allows: `T* const*` to `const T* const*`), to `void*` from an object
  pointer, from a derived class to its base, and to bool; a function or array to a pointer to it; a pointer to a member
  to one with added qualifiers or of a derived class, and to bool; nullptr to each of them, to bool only in a direct
  initialization; a lambda without captures to a pointer to its function, and to nothing else. Any other (`f32*` to
  `i32*`, `const i32*` to `i32*`, `Base*` to `Derived*`, one function pointer type to another, a number to a pointer or
  an enumeration, an enum class to a number) is an error, in an initialisation, assignment, argument or return alike.
  An operator's operands convert as little: without an operator function that takes it, an enum class value has no
  arithmetic, compares with one of its own type only and is no condition (`!`, `&&`, `||`, `?:`, `if`), in a constant as
  where the program runs (GlobalScope::enumOperatorRefused, asked by both).
  The parentheses and the braces of a variable, a member and a `new` are no cast: `i32* p(&constant);` is the error that
  `i32* p = &constant;` is. Nor is a place that wants a constant ([expr.const] 8, 10): an enumerator's value, an
  array's bound, a bit field's width, an alignment, a case label (`case 1:` in a switch on an enum class is an error),
  a template argument and a default one take what converts to their type, and no fraction for an integer. One decision,
  GlobalScope::castNeeded, which the checker and code generation ask. An instance of a function template, or of a
  generic lambda, that only a constant runs is checked as one that is emitted, and so is an initializer or a default
  argument of an instance that only a constant reads. Imported C also converts to and from `void*`.
  Two pointers compare as their composite pointer type (a `const Derived*` against a `Base*` as a `const Base*`, moved
  to the base part). Placement new takes any object pointer as its place, a const one too (the library's containers of
  const elements construct into their storage so, where C++'s construct_at casts); over an object declared const, named
  visibly, it is an error (section 21).
- **A cast converts what C++'s does.** A static_cast makes no pointer of a number and no pointer to one class of a
  pointer to an unrelated one ([expr.static.cast]). A const_cast changes the const and the volatile of a reference, a
  pointer to an object or a pointer to a data member, at any level, and nothing else ([expr.const.cast] 3). A
  reinterpret_cast makes a pointer of a pointer or an integer, an integer of a pointer whose bytes it holds, and a
  pointer to a member of another; a number, an enumeration and a class are converted by static_cast
  ([expr.reinterpret.cast]). A cast in parentheses or by the type's name takes between numbers and pointers what one of
  the three takes ([expr.cast] 4): `i64(pointer)` and `bool(pointer)`, and `i32(pointer)` is an error. One decision,
  Walker::valueCastRefused.
- **A C-variadic call is never format-checked** (section 14): kpp code prints through `print`/`toString`, the
  converter rewrites printf-family calls into them, and what stays variadic is a call at the C boundary or of a
  converted library's own variadic interface (trio, zlib's gzprintf, stb's writef), passed as written.
- **Grammar parseable without name lookup.** These rules replace C++'s dependence on knowing what a name is:
  1. A statement that starts with a (qualified) name followed by `*`, `&`, `&&` chains and then an identifier is a
     declaration (`Foo* p;`); as an expression it would be useless anyway.
  2. `Type(args)` is an expression; `Type name(args)` is a declaration: in a body a variable, at namespace and class
     scope a function (section 22), where an object is written `T x{args}`.
  3. `name<...>` is a template-id in type positions always. In expression positions it is one when one of its
     arguments can only be a type (a type keyword, `const`, a pointer, reference, array or function type,
     `decltype`, `typename`), whatever follows: `pi_v<f32> * x`. Otherwise it is one when what follows the closing
     `>` cannot continue a comparison: `(`, `::`, `{`, `.`, `->`, `)`, `,`, `;`, `]`, `...`, `>`, a binary operator
     that cannot start an operand (`==`, `!=`, `&&`, `||`, `?`, `/`, `%`, `|`, `^`, `<`, `<=`, `>=`, `<<`, `<=>`, `=`,
     `+=` and the other assignments), or a `++` or `--` that no operand follows (`count<T>++;`). Anything else reads as
     comparisons (`a < b > c`, and `v<N> * 2` with a value as the argument): `(v<N>) * 2` is the template-id.
  4. `f(*p);` and `f(&x);` are calls. A parenthesised declarator is a declaration only when a parameter list or an
     array bound follows: `R (*f)(i32)`, `T (&a)[3]`. Pointer and reference variables are written `T* p;`, never `T
     (*p);` (the C++ reading turns every `QueryPerformanceFrequency(&f);` into a declaration).
  5. `(f)(x)` is a call. `(T)(U)x` is two casts when `(U)` can only be a type (a builtin, a pointer, reference or
     const type, a template's instance): `(HANDLE)(i64)-1`, since no argument list is a bare type. Imported C headers
     know their typedef names, so there `(HANDLE)(LONG_PTR)-1` is two casts as well. `(name) -x` (also `+x`, `*p`,
     `&x`) is a cast when the resolver finds a type of that name where it is written, else the operation. The names a
     function's blocks declare are known as the parser reads them, as a template's type parameters are, from the
     declaration to the end of its block (its case group, its statement): a local `using`, typedef, class or
     enumeration (or a lambda's or a for constexpr's type parameter) makes `(SizeType)-1` and `(u32)(Unsigned)*p`
     casts, and a local variable, structured binding, a lambda's parameter or init-capture or a handler's parameter
     makes `(count) - 1` a subtraction, whatever names of the program are types: C++'s reading.
  No `typename` or `template` disambiguators.
- **Types.** `bool`, `i8/i16/i32/i64`, `u8/u16/u32/u64`, `f32/f64`, `char` (UTF-8 code unit), pointers, references,
  arrays, `const`. The fixed-size names are what kpp code writes; each is one of C++'s types under another name: `i8`
  is `signed char` (`int8_t`), `u8` `unsigned char` (`uint8_t`), `i16`/`u16` `short`, `i32`/`u32` `int` (`int32_t`),
  `i64`/`u64` `long long` (`int64_t`), `f32` `float`, `f64` `double`; `usize` (`size_t`) is `u64`. So a converted
  `f(int)` beside `f(int32_t)` is one function, as in C++. The integer types are C++'s, with C++'s identities and
  overloads:
  - `char`, `signed char` and `unsigned char` are three types (`char` signed on every target); `__int8` is `char`, as
    MSVC has it. `char8_t`, `char16_t`, `char32_t` and `wchar_t` are types of their own, each with its own template
    instances: `wchar_t` is as wide and as signed as the target's C wchar_t but never the `char16_t` or `char32_t` of
    its size. `char32_t` promotes to `unsigned int`, as `int` cannot hold its values, the other character types to
    `int` (C++ [conv.prom] 2: the checker, codegen and overload ranking alike).
  - `int`, `long` and `long long` are three types, `unsigned long` and its siblings likewise. So `f(int)` beside
    `f(long)` is two overloads, `X<int>` and `X<long>` two instances, `1L` a `long`, `int` to `long` an integral
    conversion (no promotion: a `short` promotes to `int` only), and the usual arithmetic conversions rank `long`
    between `int` and `long long` (on Windows `1u + 1L` is `unsigned long`, since `long` cannot hold every `unsigned
    int`).
  - `long` is C's type, for C interop: imported headers, `extern "C"` declarations and blocks (a binding's aliases and
    C struct mirrors go there too), and the standard library's overloads that cover it (`toString(long)`, as
    `std::to_string` has). Its size follows the target's C ABI: 32 bits on Windows, 64 on LP64 targets. Elsewhere it
    is deprecated, as all of C's integer names are (section 13: `kpp --c-type-warnings`). kpp code writes `i32`/`i64`,
    and `f64` for `long double`.
- **Declarations.** Functions, `struct`/`class` with methods, bases, constructors and destructors, `enum class` with
  methods, `using` aliases, global and local variables, `auto`, templates (section 3).
- **Statements and expressions.** The C++ set, with the rules of the sections above: required `this.`, explicit by
  default, no implicit fallthrough, exhaustive `switch`, `?->` and `?:`.
- **C interop.** `extern "C"` declarations of functions and structs; those are the only externally linked names
  (nothing is mangled across kpp code, since everything is one program).
- **Not in the language:** virtual base classes ("virtual base classes are not supported") and coroutines
  (`co_return`, `co_yield` and `co_await` are errors).

The code generator writes textual LLVM IR for the whole program, which kpp's back end compiles and links
(docs/compile-speed.md).

## Running and testing kpp code
Write some kpp and see it run, and write tests for kpp code, with no ceremony. The test syntax is 8.6's and 8.7's
(`test name { }`, `check`, `require`, suites); what follows is the mechanism. A project's commands (`kpp run`, `kpp
test`) are docs/build.md's; the user's guide is [testing.md](testing.md).

### How to use it
Run a program: `kpp --run` builds it (only what changed since the last run) and runs it with the arguments after
the file; the exit code is the program's.
```
// hello.kpp
i32 main(i32 argc, char**)
{
  std::println("hello, ", argc - 1, " arguments");
  return 0;
}
```
`kpp --run hello.kpp a b` prints `hello, 2 arguments`.

Test code: write `test` blocks next to the code (or in a file of their own) and run them with `kpp --test`, with the
files or directories to build. A normal build skips the tests, and the file's `main` is left out of a test build.
```
// square.kpp
i32 square(i32 x) { return x * x; }

test square
{
  check(square(3) == 9);
  check(square(-2) == 5);    // fails: square.kpp:7:3: check failed: expected 5, but was 4
  require(square(0) == 0);   // a failed require ends the test
}
```
`kpp --test square.kpp` prints each failure as above, `failed: square.kpp > square` after a test that failed, and `1
test, 1 failed (root failures: square.kpp > square)`. The exit code is 0 when every test passed and 1 otherwise.
Arguments after `--` go to the runner: `kpp --test src -- --filter square` (a part of "file > name"; `*` matches
anything), `-- --list`, and `-- --report -` (a JSON line per test, for tools). Compiler options go before `--run` or
`--test`: `--release`, `--msvc-diagnostics`, `--no-server` (build without the compile server, which both use by
default). When the build reports an error, nothing runs. A small program or test takes a few tenths of a second from
the edit to the result, a few hundredths when nothing changed.

### kpp --run
`kpp [options] --run SOURCE [program arguments]` builds SOURCE (a file or a directory) with the options before
`--run`, runs it with the arguments after SOURCE, and returns the program's exit code; when the build fails, the
compiler's errors and exit code. There is no implicit run: `kpp --run hello.kpp` is the form for a snippet, `kpp new`
and plain `kpp` for a real program, and no build.kpp is made for a single file; `kpp hello.kpp` is the front end's
statistics pass, and `kpp a.kpp b.kpp` compiles both. `kpp --run hello.kpp a b` means the same in a project's
directory (docs/build.md, "The commands").
- The executable and its module objects live in the system's temporary directory, `kpp-run/<name>-<hash of the
  source's path and the options>/`, so the next run rebuilds only the changed module and nothing is written next to
  the source. A run builds with `--modules 4` unless its options name `--modules`, and the cache keeps the 100 most
  recently used directories. A run holds its directory's `lock` file open, deletable by no one else, from before its
  build until its program ends, and the time of last use is that file's; the cleanup, at the end of each run,
  deletes a directory only while it holds its lock file alone (a run that finds it held waits, then makes the
  directory again), and one without a lock file only once it has been unchanged for an hour.
- `--no-run` among the options builds only and names the executable (`kpp --run: built PATH (not run: --no-run)`;
  NAME.exe, NAME alone for Linux and FreeBSD, as a project's build/CONFIGURATION/NAME is); a program for another
  `--target`, which this machine does not run, is an error without it, before any build (CI builds the libraries'
  tests for FreeBSD with `kpp --target freebsd --no-run --test` and runs them in a FreeBSD VM).
- The build is a kpp process of its own, a client of the compile server: it starts the server when none runs, and
  the server stops after an hour idle (one per kpp binary, directory and argument list). `--no-server` among the
  options builds in that process instead, which the spec suite does so that it leaves no servers behind.

### kpp --test and the runner
- **Names.** A test's full name is its file's path as the build names it and its name: `core/Vector.kpp >
  pushBackGrows`, or its suite's and its name (`Suite.test`, 8.7). Not built yet: two tests of one name in one
  program are to be a compile error.
- **Checks.** `check(expr)` records a failure and continues; `require(expr)` records it and ends the test. The
  message is in the compiler's error format, so editors jump to it: `file:line:column: check failed: v.size() < 3 (4
  < 3)`: the expression text and, for a comparison (`==`, `!=`, `<`, `<=`, `>`, `>=`), both operands' values when
  they can be printed (the text alone otherwise). A failed `==` whose values print says them alone, its right side
  the expected value and its left what it was: `check failed: expected 3, but was 2`, without the expression
  (`--report` keeps it). A value that is text (a string, a `StringView`, C text) is quoted, its quotes, backslashes
  and line breaks escaped: `expected "abd", but was "abc"`, among a call's values too; `--report` lists the values
  unquoted. The same values go into `assert` messages. Inside a test, a failing `assert` or `release_assert` fails
  the test (the runner's `kpp_assert_failed` ends the test by throwing, section 9).
- **One command.** `kpp [options] --test ROOTS... [-- runner arguments]` builds the tests under ROOTS into one test
  executable (in the run cache, as `--run` does) and runs it; `--tests` is the build-only switch, with `--exe`, for a
  binary to keep or debug. In a test build the program's `main` is left out and the runner is the entry point. The
  standard library's tests run only when a root names it. Without `--tests` or `--test`, the parser skips test
  declarations: they cost nothing.
- **The runner** (its arguments after `--`, or on the test executable): `--filter TEXT` (a substring of the full
  name, `*` matching anything; repeatable), `--list` (the tests, no run), `--report FILE` (below), `--jobs N` and
  `--durations FILE` (below), `--test-timeout SECONDS` and 8.7's suite options. One line per failure and `failed: <full name>` after a failed
  test, then a summary: `12 tests, 1 failed`. The exit code is 0 when all pass, 1 when one failed, 2 for a bad
  argument, the compiler's when the build failed.
- **Isolation and parallelism.** By default the tests run in worker processes, as many as the hardware threads (then
  the program's `testsWorkers(count)`), no more than the selection's tests, and a selection of one test in this
  process. `--jobs 0` runs them one after another in this process (a crash ends the run and is reported as that
  test's; a debugger's breakpoints hold); `--jobs N` uses N processes of the same executable, no more than the
  selection's tests either, and a crash fails only its test (the process is started again for the rest of its share).
  No threads inside one process: tests may use globals. A suite does not wait for its dependencies: the processes
  share nothing, and the output is said in the suites' order, so `(after failures in: A)` and the root failures come
  out the same; with `--exit-on-failure` it waits, so that a failure in a dependency stops the run before its
  dependents.
- **Scheduling.** Each test goes on its own, so a long suite's tests run in several processes at once: the longest
  first by the seconds of the last run, in the selection's order without them. Each run writes its tests' seconds to
  `<executable>.durations` beside the test executable (the tests it left out keep theirs), and the next run reads
  them; the file is a cache, and a run that cannot read or write it, or whose tests it does not name, goes without.
  `--durations FILE`, an earlier run's `--report` (each line's `"test"`, `"suite"` and `"seconds"`), takes its
  place. A test the seconds do not name counts its suite's seconds per test they name, else their seconds per test.
  One worker runs the tests in the selection's order unless `--durations` is given, so what its tests print comes in
  one order. With `--exit-on-failure` suites stay whole, the longest first by the seconds for their tests plus their
  longest chain of dependents, the most tests first without them.
- **How the processes work.** The first process runs `testsSetup` (the generators need it) and selects; then the N
  workers start once, with the program's `testsWorkerArguments()`, each runs its own `testsSetup`, and the first
  process runs no test and gives each idle worker the first test in that order (under `--exit-on-failure` the first
  suite that may start), over a pipe. A worker ends, running its `testsTeardown`, once nothing is left to give it,
  while the others finish theirs. The
  workers send back what each test said, and the first process says it in the order of the suites, `failed:` lines,
  report and summary, so the output is the same whichever finished first (what a test prints itself goes straight to
  the shared stdout). A crash is `failed: S.t (it crashed: exit code 3)`, `"status":"crash"` in the report, and a test
  ended by `--test-timeout` is `failed: S.t (timed out after 600 s)`, `"status":"timeout"`; a process
  that ends between tests with a suite in hand has nothing to blame, and the rest of the suite goes on. A process that
  died starts again only while a test is left; one that does not (more deaths outside a test than workers) leaves its
  share to a running worker, or with none running to one started again where a worker ended.
  `testWorker()` is the worker's number from 1, 0 in the first process and in a run in one process, for what
  processes must not share, such as a directory a hook writes to.
- **Converted test suites.** The converter turns UnitTest++'s `SUITE`, `TEST`, the fixtures, `DEPENDENCY`, the
  generators and the check macros into native suites, tests and `require`, which run under the native runner with
  its hooks (8.7).
- **Spec snippets stay** output comparisons: they specify the compiler (the pass/pending table); tests check kpp
  code. Each test construct gets its spec snippet first, as every feature does.

### The report, for tools
Editors drive the same command line and read the same machine-readable report; none parses the human output.
- **Discovery**: `kpp --test ROOTS -- --list --report -` writes one JSON object per line,
  `{"test":"core/Vector.kpp > pushBackGrows","file":"C:/.../Vector.kpp","line":120}`. `--list` runs in the built
  test executable; `kpp query tests NAME` (docs/code-queries.md) answers from the front end which tests run a
  function, with the runner's arguments for just those.
- **Running**: `--report FILE` (`-` for stdout) writes per test `{"test":...,"file":...,"line":...,"suite":...,
  "status":"pass"|"fail"|"crash"|"timeout"|"not run","seconds":...,"failures":[{"file":...,"line":...,"column":...,
  "kind":"check"|"require"|"assert"|"exception","expression":"v.size() == 3","values":["2","3"]}]}` and last
  `{"summary":{"tests":12,"failed":1,"notRun":0,"seconds":0.004}}`. Running one test from an editor is `--filter`
  with its full name.
- **Visual Studio**: a project's "Start Without Debugging" is `kpp --run`; debugging builds with `--exe` (or `--tests
  --exe`) and starts the executable under the debugger. Compile errors reach the Error List through
  `--msvc-diagnostics` (docs/build.md); check failures are in the compiler's error format, so the same option shows
  them there. VS Code's Testing view runs the tests with coverage (docs/editors.md).

### How it is built
1. `--run` and `--test`: `compiler/src/run.cpp`; `main.cpp` hands them over before anything else.
2. The parser (`parseTest`): with `config::tests` (set by `--tests`), `test name { }` becomes a function
   `void __kpp_test_<name>__<file hash>_<n>()` (static in a class; the debug information names it `Suite::name()`,
   docs/debugging.md) and a function `void __kpp_test_registered_<...>() { __kppRegisterTest(&__kpp_test_<...>,
   "name"); }` that runs at startup in its place among the globals' constructors (`[[__kpp_startup]]`, which the
   parser alone writes, so that a compile server adds or removes a test as any function). `<n>` counts the tests of
   that name in the file, so a test added leaves the others' names. Its caller location is the test's, which gives
   the file and line. So there is no table to generate, and a test in a class or a namespace needs no qualified name.
   In a test's body, `check(cond);` and `require(cond);` are assert statements (`AssertStmt::testKind` 1 and 2). A
   comparison `a OP b` becomes `__kppEqual(a, b)` (or `NotEqual`, `Less`, `LessEqual`, `Greater`, `GreaterEqual`);
   when the comparison fails, the call keeps the operands' text for the message. Operands no operator compares are
   the check's error, at its line (`no operator== between DragBuildInfo and const char[14]`): the checker types `a OP
   b` there (`Walker::checkTestComparison`), and neither the runner's text nor its helpers' names show. The
   program's `main` is renamed. Without `config::tests`, the parser skips the declaration.
3. Codegen: a failing check calls `kpp_check_failed(file, line, column, text, kind)` and goes on. For a require, the
   call may throw (an invoke), so the test's objects are destroyed.
4. The runner is kpp source the driver adds as one more file, `<tests>.kpp` (`compiler/src/tests.cpp`), as it adds
   `<config>`: its `main`, `kpp_check_failed`, a `kpp_assert_failed` that fails the running test, and the comparison
   templates. The standard library is untouched.

## Targets and hosts

kpp works on every reasonable platform: Windows, macOS and Linux at least, and FreeBSD for kpp.net (hosted on
NearlyFreeSpeech.NET, which runs FreeBSD). Two axes:

- **Targets:** what kpp emits and links for: Windows x64, Linux x86-64 and arm64, FreeBSD x86-64, macOS arm64 and
  x86-64, iOS arm64 ("iOS as a target").
- **Hosts:** where kpp itself (C++20) builds and runs: Windows x64, Linux x86-64 and arm64, macOS arm64. Any host
  builds any target (section 17); a program runs on its target.

| Target | `--target` | Triple | Object, linker | C calling convention | Exceptions | Oldest system (Q6) | Tested on |
|---|---|---|---|---|---|---|---|
| Windows x64 | `windows`, `windows-gnu` | `x86_64-pc-windows-msvc`, `x86_64-w64-windows-gnu` | COFF, lld (link.exe with `--toolchain msvc`) | MS x64 | SEH | Windows 10 | CI windows-2022 |
| Linux x86-64 | `linux` | `x86_64-unknown-linux-gnu` | ELF, ld.lld | SysV AMD64 | Itanium tables, kpp's personality | glibc 2.31 (Debian 11, Ubuntu 20.04) | CI ubuntu |
| Linux arm64 | `linux-arm64` | `aarch64-unknown-linux-gnu` | ELF, ld.lld | AAPCS64 | the same | glibc 2.31 | CI ubuntu arm64 |
| FreeBSD x86-64 | `freebsd` | `x86_64-unknown-freebsd14` | ELF, ld.lld, static | SysV AMD64 | the same | FreeBSD 14 | CI's FreeBSD 14.3 VM |
| macOS arm64 | `macos` | `arm64-apple-macosx11.0.0` | Mach-O, ld64.lld (Apple's linker with `--toolchain xcode`) | Apple's AAPCS64 | the same, compact unwind | macOS 11.0 | CI macOS arm64 |
| macOS x86-64 | `macos-x64` | `x86_64-apple-macosx10.15.0` | Mach-O, ld64.lld | SysV AMD64 | the same | macOS 10.15 | built by CI, not run |
| iOS arm64 | `ios`, `ios-simulator` | `arm64-apple-ios15.0`, `arm64-apple-ios15.0-simulator` | Mach-O, as macOS | Apple's AAPCS64 | the same | iOS 15.0 | CI: the simulator |

**The oldest systems (Q6)** a kpp program runs on are the table's: Windows 10 x64, FreeBSD 14, glibc 2.31 (Debian 11,
Ubuntu 20.04; Steam's Linux runtime "sniper" is Debian 11), macOS 11.0 on arm64 and 10.15 on x86-64, iOS 15.0. The
Linux sysroot is Debian 11's (tools/sysroot/linux.ps1 on Windows, linux.sh on Linux: pinned packages checked by their
SHA-256 from bullseye's signed index, the same packages for arm64): a hello world linked with it needs no glibc
symbol newer than GLIBC_2.16 on x86-64 and GLIBC_2.17 on arm64 (glibc's first version there). An Apple triple
(`arm64-apple-macos...`, `-darwin...`, `x86_64-apple-...`) names its target by its processor: the oldest system is
kpp's, whatever version the triple says.

### 1. The target model

- **`--target <name or triple>`** with the short names `windows`, `windows-gnu`, `linux`, `linux-arm64`, `freebsd`,
  `macos` (arm64), `macos-x64`, `ios` and `ios-simulator`. The default is the host's own platform; on Windows the
  bundled toolchain's is `windows-gnu` (section 17), Visual Studio's `windows`. The driver keeps one Target record
  (target.hpp):
  - triple and data layout;
  - the object format;
  - the C type sizes and plain `char`'s signedness;
  - the C calling convention and the exception model;
  - the debug-info format;
  - the linker and its flags, and the sysroot or SDK;
  - the standard library's platform files.

  The target is part of the compile server's key, the C import cache's key and the object hashes.
- **In build.kpp:** a cell's platform and processor (docs/build.md), and on the command line `kpp --target linux`.
  The program sees it as `config::platform` (`Platform::Windows`, `Linux`, `FreeBSD`, `Mac`, `IOS`) and
  `config::arch` (`Arch::X86_64`, `Arch::Arm64`), the way `config::debug` crosses over (section 12); `--config
  platform=` and `--config arch=` must agree with the target.
- **What differs between targets, and kpp's rule for each:**

| | Windows | ELF, Mach-O, AArch64 | kpp's rule |
|---|---|---|---|
| Calls between kpp functions | kpp's convention: a class through a pointer to a copy, the result slot after `this` | the same | The same everywhere. Scalars get the platform's convention from LLVM's `ccc` and the triple. A class result keeps its slot after `this`. On AArch64, LLVM's `sret` attribute puts the slot in x8 for C functions only. |
| `extern "C"` calls with a struct by value | MS x64: 1, 2, 4 and 8-byte structs in a register, others through a pointer to a copy | SysV: classified into INTEGER/SSE registers up to 16 bytes, larger on the stack (`byval`). AAPCS64: up to 16 bytes in x0-x7, a homogeneous float aggregate of up to 4 members in v0-v3, larger through a pointer to a copy, a result in memory through x8. | A C ABI lowering per target in codegen (MS x64, SysV, AAPCS64, Apple's), for calls to C and for kpp functions C calls back (stage 2, stage 7). |
| Varargs | LLVM lowers the calls; `va_list` is `char*` | SysV: `__va_list_tag[1]`. Linux AArch64: a 32-byte struct. Apple arm64: every variadic argument on the stack, `va_list` is `char*`. | LLVM lowers the calls for each triple; `va_list` is the target's. kpp defines no C variadic functions. |
| `long` | 32 bits | 64 bits in C (LP64) | C's size on each target (Q1; "The core language", "Types"). |
| `wchar_t` | 16 bits, UTF-16 | 32 bits | The target's C wchar_t, for interop only (Q2); UTF-8 String is the portable text. |
| plain `char` | signed | unsigned on Linux AArch64, signed on Apple arm64 and x86-64 | kpp's `char` is signed on every target (kpp's meaning does not change with the target). An imported C `char` is the same type; a C function that relies on unsigned `char` sees the same bits. |
| `long double` | = double | x87 80-bit on x86-64 SysV, 128-bit on Linux AArch64, = double on Apple arm64 | kpp's is double. An imported C function whose signature has `long double` (by value, through a pointer or a typedef) is an error where the C type differs, at each call and each use of its address, and so is a C function that a kpp declaration names (`extern "C"`) and no kpp body defines. An imported C struct that stores one (by value, in an array, through a typedef: clang's max_align_t) has no layout there, an error where a use needs it, and a header's `sizeof(long double)` is no constant. The library's strtold is kpp's own, strtod's value, on every target. |
| Bit fields | MSVC's rules | SysV's (Itanium): a unit straddles less, and types of different sizes may share one | The target's C rules for every class (a struct shared with C must match; section 9's bit field paragraph); a polymorphic base's tail padding stays unused (Itanium reuses it for C++, which kpp does not share classes with). |
| Memory ordering | x86's: stores are seen in order | AArch64 is weakly ordered | The library's atomics are LLVM atomics with explicit orderings, so they hold. Lock-free code that relies on x86's ordering through plain loads and stores is a bug on AArch64. |
| Symbol names | quoted IR names (`@"twice(int32)"`), C names unmangled | the same names are valid in ELF and Mach-O; Mach-O prefixes `_`, which LLVM adds through the data layout's `m:o` | The same IR names everywhere. No `dllimport` off Windows. |
| COMDAT | `linkonce_odr` with `comdat any` | ELF has COMDATs. Mach-O has none (LLVM rejects them) and coalesces weak definitions instead. | Emitted on Windows and ELF, left out on Mach-O: each module's `$NAME = comdat any` lines and its definitions' `comdat` go, and the shared definitions stay `linkonce_odr` or `weak_odr`, weak external symbols the linker coalesces by name. A debug build's TPDE writes a shared constant or variable on ELF as such a weak symbol too, in the module's section of its kind, with no section and group of its own (the linker keeps every section there, and each one it reads costs an edit's link time); a function has its group. |
| TLS | `thread_local` globals, lazily built per thread | ELF TLS; Mach-O's TLV descriptors (`__tlv_bootstrap`); both through LLVM | Every access goes through `llvm.threadlocal.address`, as clang's does (stage 8). |
| Global constructors | `llvm.global_ctors` | `.init_array` on ELF, `__mod_init_func` on Mach-O, from the same IR | The same IR. Destructors at exit: kpp_atexit, on Mach-O `__cxa_atexit` as on ELF; a thread_local's destructor through libSystem's `_tlv_atexit` on Mach-O. |
| Entry | `main`, or `wmain` | `main`, with UTF-8 `argv` | `main`, with UTF-8 `argv`, on every target. On Windows a `main` that takes arguments is entered through a generated `wmain`, which makes the C runtime's wide `argv` UTF-8 (the narrow one is the ANSI code page's), the link naming `wmainCRTStartup`; an argument holding a lone surrogate, which has no UTF-8 form, ends the program before `main` with a message naming it. `getenv` is UTF-8 too: on Windows it is the stdlib's (FilesWindows.kpp), reading the wide environment (`_wgetenv`) into a UTF-8 copy kept until the variable changes; a value holding a lone surrogate throws SystemError, as a path does. C code linked in (`--lib`) keeps the C runtime's, and a program's own `extern "C"` declaration of getenv is a link error on Windows. `kpp --run` passes the program's arguments on as UTF-8. `wmain` is Windows-only (a program with only `wmain` is an error elsewhere), and a program with `main` and `wmain` is entered at `main`, as the C++ linkers choose. `main` is C++'s `int main()` or `int main(int argc, char** argv)` (`wmain`'s `wchar_t**`) and nothing else: another form (one parameter, the environment's third, a `void` result) is an error, as is an `extern "C"` main; a namespace's `main` is an ordinary function. |
| Debug info | CodeView | DWARF (on macOS, `dsymutil` gathers it into a .dSYM) | One module flag per target. |
| Signing | none needed | macOS arm64 runs only signed code | ld64.lld and Apple's linker sign arm64 output ad hoc; x86-64 output is unsigned. A program shipped to others needs a Developer ID signature and notarization. |
| The runtime's stderr and errno | `__acrt_iob_func(2)`, `_errno()` | glibc's `stderr`, FreeBSD's and macOS's `__stderrp`; `__errno_location()` on glibc, `__error()` on FreeBSD and macOS | Through the platform layer (3). |

- **Q1, `long`:** a distinct type with C++'s overload behaviour, for C interop only, as wide as the target's C
  `long`, and deprecated in kpp code, which writes the fixed-size names ("The core language", "Types").
- **Q2, `wchar_t`:** the target's C `wchar_t` (16 or 32 bits), for interop only. The library's portable text is UTF-8
  (String). The UTF-16 APIs (WString, conversions) exist on Windows only, and a path's native form is per platform,
  as in std::filesystem: UTF-16 on Windows, UTF-8 bytes elsewhere.

### 2. Exceptions: one front end, two lowerings

The semantics of section 9 hold on every target:
- The search is two-phase: the handler is found before anything unwinds.
- A handler matches through the thrown type's descriptor and its bases, with the base offset applied.
- The objects between the throw and the handler are destroyed in order.
- A destructor that throws while unwinding terminates.
- An exception nobody catches, and one leaving a noexcept function, end the program through the terminate handler
  from the search itself, with the throw site still on the stack (for a crash report, and later a dump), and a
  debugger sees one throw: the report prints its type and message, then calls the terminate handler and aborts. C++
  leaves both to the implementation ([except.terminate]); kpp unwinds nothing before terminate.
- Descriptors, the record a handler owns, `throw;`, and the current-exception stack are the same.

- **Windows uses SEH** (both dialects).
- **Every other target uses the Itanium model's zero-cost tables.** The unwind information is `.eh_frame` on ELF,
  and compact unwind with `__eh_frame` on Mach-O; LLVM writes both. A call that may throw is an `invoke` whose unwind
  edge goes to a `landingpad`. LLVM writes the LSDA from the landing pads' clauses: the call-site table, the action
  table, and a type table of pointers to kpp's type descriptors.
  - **The personality** is kpp's own, `__kpp_personality_v0` (stage 3), over the platform unwinder's `_Unwind_*`
    API: libgcc_s with glibc, libgcc_eh in FreeBSD's static link, libunwind in macOS's libSystem. Phase 1 walks the
    LSDA: a catch clause matches when `kpp_eh_offset` finds the clause's descriptor among the thrown type's bases.
    Phase 2 installs the landing pad with the record and the clause's selector.
  - **`throw`** allocates `{_Unwind_Exception header; object; descriptor; destructor}` and calls
    `_Unwind_RaiseException`.
  - **Not `__gxx_personality_v0`:** that would need C++ `std::type_info` objects and a C++ runtime's `__cxa_*`
    (libcxxrt, libsupc++, libc++abi). kpp's personality keeps kpp's descriptors and links only the unwinder. On x86-64
    and AArch64 the personality is the same code.
- **The lowering is split along one interface.** codegen's EH has three parts:
  1. Which calls become invokes, and what each unwinds through (the destruction state and the innermost `try`). This
     part is model-neutral.
  2. The pads:
     - SEH: `catchswitch`/`catchpad`/`cleanuppad` funclets, filter functions, and destructors through
       `kpp_destroy_unwinding` (a funclet holds no invoke).
     - Itanium: one landing pad per (destruction state, `try`). It runs `landingpad {ptr, i32} cleanup catch ptr
       @desc...`, then the cleanups inline (a destructor that may throw is an invoke to a terminate pad), then
       dispatches on the selector (`llvm.eh.typeid.for`) to the handlers, the enclosing `try`'s dispatch, or
       `resume`.
  3. Entering and leaving a handler: `kpp_eh_begin`, `kpp_eh_end` and `kpp_eh_rethrow` on the same record, with the
     unwind header in front of it.

### 3. The standard library's platform layer

- **The portable files keep the kpp API.** Thread, Time, Filesystem, Error, the streams and the sockets call a
  `platform::` namespace of thin functions: threads (start, join, detach, id, sleep, yield, the processor count);
  `Lock`, `SharedLock` and `Condition`; the monotonic and system clocks; files (information, directory reading,
  absolute and canonical paths, the current and temporary directories, space, creating, removing, renaming, copying,
  links, permissions, sizes and times); aligned allocation; the last error, its message and its errno values.
- **How a file picks its platform:** by the file-level `requires config::platform == ...`:
  `stdlib/platform/PlatformWindows.kpp` (`== Platform::Windows`), `PlatformPosix.kpp` (`!= Platform::Windows`),
  `PlatformLinux.kpp`, `PlatformFreeBSD.kpp` and `PlatformMac.kpp` (macOS and iOS), `FilesWindows.kpp` and
  `FilesPosix.kpp`, and `stdlib/clib/`'s `CWindows.kpp`, `CLinux.kpp`, `CFreeBSD.kpp` and `CMac.kpp` (C's
  declarations and the standard streams). A small difference inside portable code is `if constexpr
  (config::platform == Platform::Windows)`, and an API that exists on one platform only (UTF-16 paths) is a
  declaration that requires it.
- **Windows** calls Win32 and the UCRT: QueryPerformanceCounter, GetSystemTimePreciseAsFileTime, Sleep and
  SwitchToThread; Lock and SharedLock are one SRW lock (one pointer), Condition a CONDITION_VARIABLE.
- **POSIX** calls `clock_gettime`, `nanosleep` and `sched_yield` (CLOCK_MONOTONIC is 1 on Linux, 4 on FreeBSD, 6 on
  macOS); Lock, SharedLock and Condition are a `pthread_mutex_t`, a `pthread_rwlock_t` and a `pthread_cond_t` of the
  C library's size (glibc 40, 56 and 48 bytes on x86-64, a mutex 48 on arm64; FreeBSD a pointer each, allocated on
  first use; macOS 64, 200 and 48), set to the static initializers and destroyed with their owner: zeroed but for
  their first word, the platform file's `mutexSignature`, `rwlockSignature` and `conditionSignature` (0 on glibc and
  FreeBSD; on macOS 0x32AAABA7, 0x2DA8B3B4 and 0x3CB0B1BB, without which a zeroed lock is no lock). A timed wait's
  deadline is on the realtime clock, pthread_cond_t's default. A thread's id is its `pthread_t`, the processor count
  `sysconf(_SC_NPROCESSORS_ONLN)`. Files are stat and lstat, opendir and readdir (each entry lstat'ed), realpath,
  getcwd and chdir, statvfs, mkdir, rmdir and unlink, C's rename, a copy through fopen with the source's mode, and
  chmod, with the path in UTF-8; struct stat, statvfs and dirent are read at their C library's offsets (glibc's,
  FreeBSD's and macOS's differ). A path's text is wide (UTF-32 there), with `/` the one separator and no root name.
- `setTerminate` is kpp's own on every target (core/Error.kpp, an Atomic, one for the program); the exception
  runtime calls it through `kpp_terminate_handler`.

### 4. Toolchains: what links for each target, from each host

- **Linux and FreeBSD targets.** clang with `--target` and ld.lld from any host: `clang
  --target=x86_64-unknown-freebsd14 --sysroot=<root> -fuse-ld=lld`. Every non-MSVC link needs lld; a missing ld.lld
  is an error naming the package, never GNU ld in its place.
  - **The sysroot** is the target's headers and libraries: FreeBSD's is the base system's `base.txz` of 14.3
    (stage 6); Linux's is Debian 11's (tools/sysroot/linux.ps1 or linux.sh, Q6), or on a Linux host building for its
    own processor the host's own system unless one sits beside kpp.
  - **The C import** runs `clang -E --target=... --sysroot=...` on the target's headers, and accepts or drops the GNU
    extensions glibc's, FreeBSD's and Apple's headers use (`__attribute__`, `__extension__`, `__restrict`, inline
    functions, `__builtin_va_list`, Apple's availability attributes, `__asm` renames, clang's nullability
    qualifiers `_Nonnull` and `_Nullable`, C99's `restrict`, C11's `_Noreturn`, `__attribute__((aligned(N)))` after
    a member's declarator, which the member takes). glibc's are read with `_GNU_SOURCE`, as g++ and clang++ read them
    for C++ (libstdc++ needs it): the declarations C++ code on Linux is written against, GNU's own functions
    (`pthread_setname_np`) and GNU's variants where POSIX has another (`strerror_r` returning the text, a `char*`).
    What the importer cannot read is never a silent wrong declaration: a declaration it skips whole is not declared;
    a struct or union whose body it could not read in full is an error where a use needs its layout (a pointer to it
    needs none); an enum with an enumerator whose value it could not read is not declared, none of its enumerators.
- **macOS and iOS targets.** ld64.lld and the SDK's headers and stubs, from any host; on a Mac, Apple's own linker
  with `--toolchain xcode` ("Xcode's tools for what is not kpp code"). **The SDK is each user's (Q7):** a release
  brings none; `--sysroot DIR`, else `SDKROOT`, else on a Mac the Mac's own (`xcrun --sdk macosx --show-sdk-path`).
  When it is missing or wrong, kpp says what to have, where it comes from and how to give it (stage 8).
- **Windows targets from another host:** `--target windows-gnu` with llvm-mingw's build for that host (stage 5).
- **Finding the toolchain** (section 17): the bundled one (llvm-mingw on Windows, LLVM's clang and lld in a Mac
  release), `KPP_CLANG`, `--toolchain msvc` (Visual Studio's clang and link.exe), `--toolchain xcode`, or on Linux the
  clang on PATH; a sysroot from `--sysroot`, build.kpp's `project.sysroot`, or beside kpp (`sysroots/freebsd-x86_64`,
  `linux-x86_64`, `linux-arm64`: docs/build.md, "Installing"). One clang major version is supported per release (19):
  kpp's IR names LLVM 19's intrinsics, which clang 18 links as undefined symbols (`llvm.eh.typeid.for.p0`).
- **Testing per target:** Windows and Linux on CI's runners, Linux arm64 on CI's ubuntu arm64 runners, macOS and the
  iOS simulator on CI's macOS arm64 runners, FreeBSD in a FreeBSD 14.3 VM in CI (vmactions/freebsd-vm, a bundle
  built on Windows and run there). The spec runner takes `--target` and runs a target the host does not run through a
  runner command or a bundle; snippets of one target say `// target: windows` (or `// arch: x86_64`) and are skipped
  elsewhere, and a known failure of one target is listed in compiler/tests/spec/<target>-known-failures.txt.

### 5. The host

kpp is C++20, built with clang (CMake and Ninja on every host; `-std=c++20`, not gnu++20, whose `linux` macro breaks
the converter). What Windows and POSIX (Linux, FreeBSD, macOS) do differently is behind one interface,
`compiler/src/host.hpp` and `host.cpp`, so the rest of kpp has no `#ifdef`:
- the platform's name (`--target`'s default), the executable's path, the process id, the executable suffix, PATH
  lookup and case rules for paths;
- threads on large stacks (`host::startOnLargeStack`: the code generator's threads have 1 GB stacks on every host,
  as a Linux thread's default 8 MB is less than deep code needs; every thread kpp starts has the same stack,
  host::compilerStack) and a guard against stack overflow;
- files by any path, pipes to a shell command, a shell command run to its end (`host::shell`: cmd's whole-line
  quoting on Windows, `/bin/sh` on POSIX), a program run with its arguments (`host::run`: CreateProcess,
  posix_spawn);
- whether stdin is a person, Ctrl+C, the machine's description and load, a lock file held shared or alone, the
  language server's streams;
- the compile server's channel: a named pipe on Windows, a Unix domain socket on POSIX, both carrying the same
  protocol (server.cpp).

Not built yet: a watched listing of the source directories off Windows (inotify, kqueue; a compile server there
lists the files with their stamps, collectFiles), and FreeBSD as a host (host.cpp has its parts; nothing tested).

### Stage 2, the C calling convention for structs by value

- **Calls of C functions** (`extern "C"`, or an imported header's) pass and return a struct by value as the target's
  C does (codegen's `cPassing`), and the `declare` lines carry the same types:
  - **MS x64:** a struct of 1, 2, 4 or 8 bytes is one integer, both ways. Others are a pointer to a copy and a result
    slot.
  - **SysV x86-64:** a struct of up to 16 bytes goes in one or two registers by its eightbytes, INTEGER where an
    integer or pointer lies, SSE where only floats do (`float`, `<2 x float>`, `double`). That holds while enough
    registers are left; otherwise the whole struct goes on the stack (`byval`), as clang does. Larger, packed or
    unaligned ones go on the stack, and their results through the slot.
  - **AAPCS64 and Apple's arm64:** stage 7.

  A kpp *definition* of a C-callable function that takes or returns a struct where C passes it differently is an
  error.
- **Narrow integers:** where the target's C reads a char, short or bool from its whole 32-bit register (SysV x86-64
  as clang reads it, and Apple's arm64 as its ABI says; not MS x64, not Linux's AAPCS64), the caller extends such an
  argument and the callee such a result (LLVM's `signext`/`zeroext`, by the type's sign; bool `zeroext`): a C
  function's `declare` line has them on its narrow parameters and result, so every direct call extends; a call
  through a function pointer extends its narrow arguments at the call (the callee may be C's; a kpp callee ignores
  the upper bits); every definition extends its narrow result, so that a C caller of a kpp function, through a
  pointer too, reads it right; no definition counts on its narrow parameters being extended.
- **Function types of C's calling convention.** A kpp function passes a struct by value as a pointer to a copy; a C
  function as its target's C does. A function type that takes or returns a class by value is of C's convention when
  it is a C function's (an imported header's, or extern "C" in kpp), or a C header spells it (a typedef's, a field's,
  a parameter's function pointer). A call through a pointer to one is lowered as a direct C call is (codegen's
  callIndirectC), and it is another type than the function pointer type kpp code writes with the same signature: no
  conversion between the two, either way ("a pointer (extern C int32(S8)*) does not convert to int32(S8)*"), where
  the call would pass the struct as the function does not take it. kpp code holds such a pointer by `auto`,
  `decltype` or the header's typedef, and passes it to its own functions and templates. A signature that passes no
  struct by value is one type for both conventions. No syntax is added: the type prints as `extern C int32(S8)`,
  without quotes, since a type's printed form is part of codegen's quoted LLVM names.
- **A kpp function's result slot and argument copies are `noalias`.** kpp's own convention is a pointer to a copy
  and a result slot; a definition's slot and each class argument's copy carry `noalias` (a copy also `nocapture`),
  `dereferenceable` and the class's `align`, as clang's `sret` and `-fpass-by-value-is-noalias` give C++'s: both are
  objects no one else reaches during the call (the slot an object being initialized, a temporary or the caller's
  own slot; the copy made for the call). Only for trivially copyable classes (no destructor, no copy or move
  constructor of their own): a class whose copy constructor keeps `this` somewhere may be reached another way. The
  declarations carry the same attributes. The calls written by hand with an object's address pass a copy to a
  by-value parameter.

### Stage 2, the target's C headers

- **The C import** preprocesses with `--target` and `--sysroot` (both in the cache's key) and reads the target's own
  headers.
  - **`va_list`** is the target's: clang's `__builtin_va_list` becomes SysV's `__va_list_tag[1]` (24 bytes of
    register save area), AAPCS64's 32-byte struct on Linux arm64, a `char*` on Windows and Apple's arm64. Codegen's
    `va_start`, `va_copy` and `va_end` take its address, or the pointer a parameter holds, and `va_arg` is lowered as
    clang lowers it for the target (stage 7).
  - **`intrin.h`:** MSVC's header becomes clang's `immintrin.h` and `x86intrin.h` off Windows: the same SSE
    intrinsics.
- **An imported typedef of a name kpp builds in is kpp's type** when the two agree in width and signedness: glibc and
  FreeBSD declare `int64_t`, `ptrdiff_t`, `intptr_t`, `intmax_t` and `ssize_t` as `long` and `uint64_t`, `size_t`,
  `uintptr_t` and `uintmax_t` as `unsigned long` on LP64 targets (MSVC as `long long`), and with `long` a type of its
  own a C function taking `int64_t*` or `size_t*` would refuse kpp's `i64*` and `usize*`. The same C type on the target,
  so no call changes; one that differs in width stays the header's (glibc's 64-bit `int_fast32_t`), and C's `long`
  itself stays `long`.
- **Asm labels:** a function a header gives another symbol (`__asm("_" "freopen")`, macOS's __DARWIN_ALIAS; glibc's
  __REDIRECT) is declared, and every declaration of it, kpp's own `extern "C"` ones too, links the label
  (`@"\01_freopen"`, as clang writes it); two labels for one function are an error.
- `sizeof(L"ab")` is C++'s array size, its code units and the null.

### Stage 2, `long` and `wchar_t` as the target's C has them

- **Sizes:** `long` is as wide as the target's C long (`TypeTable::longBits`, 64 on LP64 targets). `wchar_t` (the
  type, the keyword, `L'x'` and `L"..."`, in the resolver, the constant evaluator and codegen's literals) is the
  target's C wchar_t (`TypeTable::wcharBits`): unsigned 16 bits on Windows; a signed 32-bit int (UTF-32) on x86-64
  Linux, FreeBSD and Apple's arm64, unsigned on Linux arm64.
- An imported header's `long` is kpp's `long`, and the library's C declarations say `long` where C does (`fseek`,
  `ftell`, `strtol`, `strtoul`, `lround`). The library's `kpp_atomic_*32` are sized by their names, 32 bits.

### GCC's builtins and asm statements

- **GCC's builtins:** clang declares them itself, so no header does, and C code calls them. The import declares the ones
  C code calls: `__builtin_clz`, `__builtin_ctz`, `__builtin_popcount` and `__builtin_ffs` with their `l` (the target's
  C long) and `ll` forms, `__builtin_bswap16`, `32` and `64`, `__builtin_expect`, `__builtin_prefetch`,
  `__builtin_alloca` and `__builtin_alloca_with_align` (whose alignment, in bits, is a constant power of two from 8 to
  2^30, as clang takes it, or an error), clang's rotations `__builtin_rotateleft8` to `64` and `__builtin_rotateright8`
  to `64`, `__builtin_memcpy`, `__builtin_memmove` and `__builtin_memset` (the C library's functions: llvm.memcpy,
  llvm.memmove, llvm.memset), `__builtin_return_address` and `__builtin_frame_address` of a constant level,
  `__builtin_trap` (which does not return, as abort), `__builtin_unreachable` (which ends the program where it is
  reached, as `__builtin_trap`: C++ leaves that undefined), `__builtin_nanf` and `__builtin_nan` (the quiet NaN of a
  narrow string literal, `""` the default one and a number its payload, as clang folds it; any other argument is given
  to the C library's `nanf` or `nan`), clang's bit reversals `__builtin_bitreverse8` to `64` and its
  `__builtin_readcyclecounter`; the code generator emits each as clang does, beside MSVC's intrinsics (gccBuiltin), and
  the bit counts, byte swaps and bit reversals of a constant and the NaNs are constants (the interpreter evaluates
  them). cpuid.h's `__get_cpuid_max`, `__get_cpuid` and `__get_cpuid_count` are its cpuid instruction, as MSVC's
  `__cpuid` is, and so are its macros `__cpuid(leaf, a, b, c, d)` and `__cpuid_count(leaf, subleaf, a, b, c, d)`, which
  store eax, ebx, ecx and edx into the four variables (the import brings no function-like macro: they are names the
  walker leaves undeclared, as GCC's atomic builtins below).
  `__builtin_constant_p(x)` is 1 where x is a constant expression kpp folds, an integer's or a floating value's, and 0
  for any other value, x not evaluated, as clang decides it without optimizing (an optimizer may make clang's 1 where
  inlining gave x a constant value: code that asks chooses between two ways to one value).
- **GCC's atomic builtins** (`__sync_bool_compare_and_swap`, `__atomic_load_n`, ...), generic over the integer or
  pointer their first argument points to, as no C declaration could be, are names the walker leaves undeclared without
  an error, as the SSE macros, and types a call to by what it gives (gcc_atomics.hpp: the type the first argument points
  to, bool or void); the code generator builds each as clang does (atomicBuiltin: cmpxchg, atomicrmw, an atomic load or
  store, a fence) on an integer or a pointer of 1, 2, 4 or 8 bytes or a bool. The __sync_ forms are sequentially
  consistent, but lock_test_and_set (acquire) and lock_release (release); the __atomic_ ones take their memory order,
  one that is no constant as __ATOMIC_SEQ_CST, and an order the operation has none of (a load's release) is an error,
  where GCC warns and takes another. The generic forms (`__atomic_load`, `__atomic_compare_exchange`) take the addresses
  of their values. Arithmetic on a pointer or a bool is "codegen does not support ... yet".
- **GCC's overflow builtins** `__builtin_add_overflow`, `__builtin_sub_overflow` and `__builtin_mul_overflow` are
  generic over their two operands' integer types and the one the third argument points to. Each gives whether the
  result, as if computed with integers of no bounds, does not fit there, and stores it there wrapped, whatever the
  types: the values decide. The walker types a call as bool (gccOverflow); the code generator builds it as clang does
  (overflowBuiltin): the operands, evaluated in order, extended to an integer that holds every value of the three
  types, LLVM's operation with overflow on it, the result truncated to the third argument's integer, and the overflow
  of either. An operand that is no integer, a result through a pointer to const or to bool, are errors, as clang's; a
  product of more than 64 bits (`u64` times `i64`) is an error until it is built: LLVM's 128-bit operation may call
  compiler-rt's __muloti4, which GCC's runtime has not. The fixed forms (`__builtin_sadd_overflow` and their kin) are
  undeclared.
- **clang's type-generic builtins** `__builtin_clzg`, `__builtin_ctzg` and `__builtin_popcountg` count the leading
  zeros, trailing zeros and ones of an unsigned integer of any width, an int; the first two take a second argument, an
  int, that a zero gives, and without one a zero gives its width, as `__builtin_clz` does here (clang leaves it
  undefined). `__builtin_assume(condition)` does nothing, its condition not evaluated (clang leaves one with side effects
  unevaluated, and only lets its optimizer assume one without). The walker leaves the names undeclared, as GCC's atomic
  builtins, and types a call as int or void (gccGeneric); the code generator builds it (genericBuiltin: llvm.ctlz,
  llvm.cttz, llvm.ctpop of the operand's width); the interpreter evaluates the counts of a constant, a zero's without a
  second argument no constant, as clang's. An operand that is no unsigned integer is an error, as clang's.
- **GCC's asm statement.** The parser reads GCC's form after asm, __asm or __asm__: the qualifiers volatile, inline
  and goto, then in parentheses the template and after colons the outputs, inputs, clobbers and an asm goto's labels,
  each operand `[name] "constraint" (expression)`; a string of it is string literals alone (adjacent ones joined, as
  C joins them). The code generator builds it as clang 19 does (asmStatement), on x86-64 and on arm64: one call of
  LLVM's inline asm, with clang's template (`%N`, `%[name]` and a modifier's `%k1` as `$N`, `${1:k}`; `%%`, `%{`,
  `%}` and `%=`; `$` doubled; on x86-64 the dialects' `{ | }`), clang's constraints (simplified as
  SimplifyConstraint does, x86's a to D as `{ax}` to `{di}`, an output that allows memory by its address, a `+`
  output an input tied to it), the clobbers (each register checked against the target's names, none an operand's
  register) after the target's own (x86-64's `~{dirflag},~{fpsr},~{flags}`), and clang's attributes (a side effect
  where the statement is volatile or has no outputs, else memory(none) or memory(read) by what it reads); the
  register outputs stored after it, an input tied to an output of another size extended or the result truncated, and
  an integer constant input in its type. What clang refuses is an error with clang's message (an invalid constraint
  or lvalue, an unknown register, a template's bad `%`, an immediate out of range, an input tied to a smaller output
  the template names); an `i` or `n` input that is no integer constant is an error too, which clang leaves to LLVM. A
  template is an IR string with `@`, `%` and `!` written as `\XX`, as the module's text is scanned for globals',
  types' and metadata's names. kpp's C++ back end writes no asm statement of a program's. Not built yet, each "codegen
  does not support ... yet": asm goto, MSVC's `__asm` (which the parser skips), x86's flag outputs and its k, Y, W, s,
  C and G, arm64's z, U, Y, Z and S, the constraints E, F, p, V, < and >, a class or a bit-field in a register, an
  input tied to an output in memory, a float tied to an integer, the clobber "unwind".

### Stage 6, FreeBSD: the sysroot, the static link and the C import

- **The version:** FreeBSD 14, the one kpp.net's host runs (14.3-RELEASE). The triple is
  `x86_64-unknown-freebsd14`; the sysroot is 14.3's.
- **The sysroot:** `tools/sysroot/freebsd.ps1` downloads 14.3's `base.txz` from
  FreeBSD's archive, its SHA-256 pinned from the release's MANIFEST, unpacks `lib`, `usr/include` and `usr/lib`
  into `compiler/build/sysroots/freebsd-x86_64`, replaces every link with a copy of its target, and strips the
  objects' and archives' debug sections (FreeBSD compresses them with zlib, which not every lld is built with). A
  release brings it (docs/build.md, "Installing").
- **Static by default:** a FreeBSD program links with `-static`. kpp.net's programs then need none of the host's
  shared libraries, and survive the host's upgrades; the GENERIC kernel runs older releases' programs
  (COMPAT_FREEBSD*), so a 14.3 program keeps running on 15.
- **The C import** reads FreeBSD's own headers through `--sysroot`, and FreeBSD's values come through, not Linux's:
  EAGAIN 35, AF_INET6 28, SOL_SOCKET 0xffff, SO_REUSEADDR 4, O_NONBLOCK 4, `sizeof(sockaddr_in6)` 28,
  `sizeof(pthread_mutex_t)` 8. FILE is the standard library's own opaque `_iobuf` (8 bytes) on every target, not the
  C library's struct.
- **Tests:** CI's freebsd_build job builds the spec and the libraries' tests for FreeBSD on Windows (a bundle with
  each program's expected output and a `run.sh` that runs them and compares), and freebsd_run runs it in a FreeBSD
  14.3 VM; tests/targets.ps1 checks a FreeBSD executable itself (a 64-bit x86-64 ET_EXEC, OS ABI 9, no interpreter
  and no dynamic section, FreeBSD's ABI note saying 1403000), hello world and a CGI program on the http and mariadb
  libraries alike. compiler/tests/spec/freebsd-known-failures.txt lists what does not build or pass there (no
  AddressSanitizer runtime for FreeBSD).
- An `extern "C"` variable declared in a scoped library has C's name, not the library's scope in it.

### Stage 3, exceptions on the Itanium model

Every target but Windows (section 2: two phases, the types matched in phase 1).
- **The personality**, `__kpp_personality_v0`, is C (Driver/Runtime.cpp), compiled once per target into the import
  cache and linked into every program off Windows. In C rather than IR text: it reads the LSDA (uleb128 and sleb128,
  the call-site, action and type tables).
  - **Phase 1** matches each catch clause's descriptor with `kpp_eh_offset`. `null` is catch (...), and a zero entry
    is null in every encoding, pc-relative too.
  - **The empty exception specification** of a noexcept function ends the program in phase 1 through
    `kpp_eh_terminate`, with the throw site on the stack.
  - **A call its function's table does not list** ends the program in phase 1 too, as C++ does: continuing would
    skip that frame's cleanups, silently.
  - **Phase 2** installs the handler's landing pad with the clause's index, and the other frames' pads for their
    cleanups with 0.
  - **Encodings:** the type table in any DWARF pointer encoding (2, 4 or 8 bytes, absolute, pc-relative, indirect:
    udata4 in FreeBSD's static non-PIC link, indirect pcrel sdata4 with glibc, indirect pcrel sdata8 on AArch64), the
    call sites uleb128. Anything else aborts with a message.
  - **Exception class:** only kpp's exceptions ("KPP\0KPP\0") are caught. Another language's pass through the
    cleanups.
  - **Linking:** `kpp_eh_offset` and `kpp_eh_terminate` are weak there, and an optimized program without exceptions
    drops the object (--gc-sections; an unoptimized one keeps its unused sections). Without `kpp_eh_terminate` (no
    throw of its own: another language's exception at a noexcept frame), the personality writes a line and aborts.
- **codegen** (`itaniumUnwindDestination`, `itaniumTry`, `finishExceptionRuntime`):
  - **Landing pads:** a call that may throw is an invoke whose landing pad has `cleanup`, the catch clauses of every
    try around it in the function (innermost first), and in a noexcept function's own body the empty filter. A lambda
    written there is not noexcept itself, nor is a helper emitted while it is. The pad keeps the exception and the
    selector in two slots and goes on to a chain of plain blocks destroying what the call leaves, shared as SEH's
    cleanup pads are. A noexcept function's pad with nothing to destroy goes to abort on the filter's selector, as
    clang's goes to `__cxa_call_unexpected`, so that the optimizer keeps it (a pad that only resumes is deleted, the
    filter with it).
  - **Try:** its dispatch compares the selector with each handler's `llvm.eh.typeid.for` in order. The handler it
    finds takes the exception into its record (`kpp_eh_enter`); with none, the chain goes on outward, to the
    enclosing try or to `resume`.
  - **Handlers** are plain code: `kpp_eh_end` frees the unwinder's header too, and leaving a handler is a branch.
  - **A destructor that throws** during a cleanup is invoked with a landing pad of the empty filter, so the program
    terminates in phase 1.
  - **Throw:** `kpp_throw` puts the object, its descriptor and its destructor after the unwinder's 32-byte header
    and calls `_Unwind_RaiseException`. When that returns (no handler), `kpp_eh_terminate` prints "unhandled
    exception of type T: message" from the throw site, then calls the terminate handler `setTerminate` installed, if
    any, and aborts if it returns. The handler is read through the standard library's `extern "C"
    kpp_terminate_handler` (core/Error.kpp), as the runtime names no kpp function; without the standard library
    (--no-std) there is none. With no memory for the header, it says so and aborts.
- **The unwinder:** FreeBSD's static link takes it from libgcc_eh (LLVM's libunwind), glibc's from libgcc_s, macOS's
  from libSystem. kpp's functions have unwind tables by default (they are not `nounwind`).
- **On Windows** an exception nobody catches ends the program from the search too: `@main`'s filter
  (`kpp.eh.filter.any`), which the search reaches only when no handler of the program takes a kpp exception, calls
  `kpp_eh_unhandled`: the report, the terminate handler, abort. A noexcept function's body unwinds, through its
  cleanups and its trys' handlers, to an outermost catchpad of its own whose filter (`kpp.eh.filter.noexcept`) ends
  the program in the search with the throw site on the stack ("exception of type T thrown through a noexcept
  function", the terminate handler, abort); every call of such a body that may throw is an invoke. Another exception
  (an access violation) passes the filter.
- A thread's function (Thread's start) is noexcept, as C++'s std::thread calls std::terminate for an exception that
  leaves it. Not built yet: a thread a program starts itself through CreateThread with a function of its own has no
  noexcept frame, so an exception leaving it on Windows ends the process with no report, unless the function is
  noexcept.
- `uncaught_exceptions()` counts kpp's own exceptions on every target.

### Stage 5, kpp on a Linux host

- **On a Linux host** the default target is the host's (`linux`, or `linux-arm64` on AArch64), and the sysroot the
  host's own system unless one sits beside kpp; the toolchain is KPP_CLANG's, else the clang on PATH (clang 19 and
  lld; a Linux release brings no toolchain of its own, section 17). The compile server and the language server run
  as on Windows, over a Unix domain socket. A Linux release is a tarball of kpp, its standard library, projectlib,
  libraries and the sanitizers' runtimes, one for x86-64 and one for arm64, each made on a host of its processor
  (tools/release/package-linux.sh; docs/build.md, "Installing").
- **Tested** on ubuntu-24.04 by CI's linux_build (kpp built with CMake and Ubuntu's LLVM 19), linux_spec (the spec
  built and run natively) and linux_host (hello world with `kpp --run`, the compile server, projects, the registry,
  the language server, code queries, C libraries, windows-gnu from Linux, a program for glibc 2.31 and one for Linux
  arm64 linked against Debian 11's sysroots, the x86-64 package), and on ubuntu-24.04-arm by linux_arm64 (kpp built
  natively, a program for glibc 2.31, the arm64 package) and linux_arm64_spec (the spec run natively, debug and
  release).
- **Windows programs from a Linux host:** `--target windows-gnu` with llvm-mingw's Linux build of the bundled
  toolchain's release (`tools/sysroot/llvm-mingw.sh`, pinned and SHA-256 checked, through KPP_CLANG or as an
  installation's bin/). The UCRT import library's llvm-dlltool and the C libraries' llvm-ar are named with the host's
  executable suffix; the C libraries' dialect is chosen by the target (windows-gnu: clang's GNU driver with
  `--target=x86_64-w64-windows-gnu`), not by the toolchain. Windows' headers are found without case, as on Windows
  (MinGW-w64's are lower case, and Windows code includes `<Windows.h>`, `<WinSock2.h>`): on a host whose file names
  have case, kpp writes a clang VFS overlay of the toolchain's system include directories, every file listed with
  `'case-sensitive': 'false'`, made once per toolchain and target in the imports' cache, and passes `-ivfsoverlay`
  to the C import and the C libraries' compiles (source.cpp's headerCaseOverlay).

### Stage 7, AArch64: Linux arm64

- `--target linux-arm64` is `aarch64-unknown-linux-gnu` (`config::arch` `Arch::Arm64`), linked as linux is against a
  glibc 2.31 sysroot: Debian 11's same packages for arm64 (`tools/sysroot/linux.ps1 -Arch arm64` on Windows,
  `linux.sh --arch arm64` on Linux, into sysroots/linux-arm64). A Linux host on AArch64 builds for itself, against its
  own system unless a sysroot sits beside kpp.
- **The release for Linux arm64:** every release carries `kpp-<version>-linux-arm64.tar.gz` beside the x86-64 one,
  built and packaged on an arm64 host, with LLVM 19.1.7's arm64 sanitizer runtimes; like the x86-64 one it brings no
  toolchain and needs glibc 2.39 or later (docs/build.md, "Installing").
- **The C calling convention (AAPCS64, codegen's cPassing):** a homogeneous floating-point aggregate (1 to 4 floats
  or doubles of one type, a union's members sharing places too) is `[N x float]` in that many vector registers
  (Linux's with `alignstack(8)`, as clang has it); any other struct of up to 16 bytes `i64`, `[2 x i64]`, or `i128`
  when 16-aligned, its bytes read and written within the struct (a 3-byte struct is loaded as 3 bytes and widened,
  stored narrowed); a larger one through a pointer to a copy, a larger result through the caller's slot, `sret`,
  which AAPCS64 passes in x8 (a C function's slot is `sret` off Windows at the call and the declaration as at the
  definition). LLVM keeps an array's registers together, all of them or all on the stack, as AAPCS64 says. A struct
  holding a vector is refused.
- **Apple's variant:** no `alignstack` on a float aggregate, varargs on the stack, va_list a char*, narrow arguments
  extended by the caller (Target::extendsNarrowIntegers), long double = double.
- **Varargs:** `va_arg` on Linux's AAPCS64 is lowered as clang lowers it (the general registers' save area while
  `__gr_offs` is negative, the vector registers' by `__vr_offs`, else the stack); on Apple's arm64 every variadic
  argument is in an 8-byte stack slot and va_list a pointer.
- **x86 alone:** an SSE intrinsic (`_mm_...`) or cpuid for an arm64 target is a compile error, never a stand-in;
  x86's headers (intrin.h, cpuid.h) refuse another processor. The spin of a static local's guard is AArch64's
  `yield`, not x86's `pause`. The spec snippets about x86 alone say `// arch: x86_64`.
- **wchar_t** is unsigned 32 bits in glibc on AArch64, so it promotes to unsigned int there; plain `char` stays
  signed (kpp's meaning, the type table above), so a `char` bit field kpp writes -1 into is 7 to glibc's C on
  AArch64, the same bits; C's long double (128 bits there) is refused as off Windows everywhere, but on Apple's
  arm64, where it is double.
- **The library:** glibc's arm64 layouts where they differ (PlatformLinux.kpp by `config::arch`): pthread_mutex_t 48
  bytes, struct stat asm-generic's (st_mode at 16, a 32-bit st_nlink at 20).

### Stage 8, the macOS targets

- **M0, the targets and the SDK check:** `--target macos` is `arm64-apple-macosx11.0.0` (data layout
  `e-m:o-...-Fn32`), `macos-x64` `x86_64-apple-macosx10.15.0` (Q6), and a triple `arm64-apple-macos...`,
  `-darwin...` or `x86_64-apple-...` names one of them by its processor. `config::platform` is `Platform::Mac`. The
  SDK (Q7): before any work kpp checks that the directory's SDKSettings.json says version 11.0 or newer (the first
  with arm64), that it has usr/include/stdio.h, and that usr/lib/libSystem.tbd lists the target's processor (a text
  stub's `targets:` or `archs:`). Otherwise one message: what was wrong, what a macOS SDK is, where one comes from
  (`xcrun --show-sdk-path` on a Mac, Xcode's or the Command Line Tools'; copied to another machine) and the two ways
  to give it.
- **M2, Mach-O objects:** no COMDATs (the type table's row); the rest comes from the triple through LLVM:
  LC_BUILD_VERSION macOS 11.0 (10.15 for x86-64), thread_locals as TLV descriptors (`__tlv_bootstrap`),
  `__compact_unwind` and `__eh_frame` with `__gcc_except_tab`, DWARF with --debug-info, ThinLTO bitcode in a release
  build. On arm64 the modules compile without GlobalISel (`-fno-global-isel`): LLVM 19's -O0 selector crashed on a
  float's bits read as an int and passed through printf's `...`.
- **M3, the link:** a build for macos or macos-x64 links with ld64.lld through clang's Darwin driver:
  `--target=<triple> -fuse-ld=lld -isysroot SDK -Wl,-dead_strip`, and the driver adds `-arch`, `-platform_version
  macos <oldest> <the SDK's version from SDKSettings.json>`, `-syslibroot` and `-lSystem` (libc, libm, pthreads and
  the unwinder are libSystem's). The SDK goes as -isysroot: given --sysroot the driver reads no version from it.
  ld64.lld signs arm64 output ad hoc itself (an unsigned arm64 program does not run); x86-64 output is unsigned. The
  personality's weak references to kpp_eh_offset and kpp_eh_terminate, which a program without a throw does not
  define, are allowed undefined (`-Wl,-U,_NAME`: dyld binds a missing weak import to null, as ELF does). A kept symbol
  (`--keep-symbol`) gets Mach-O's underscore. A release build's ThinLTO cache is `-cache_path_lto`, and a full LTO
  link has no partitions. An optimized build's DWARF stays in its module objects, which the executable's debug map
  names, until dsymutil gathers it into a .dSYM. A C library with C++ files links the SDK's libc++ (`-lc++`).
- **M7, the library's macOS layer:** stdlib/platform/PlatformMac.kpp and stdlib/clib/CMac.kpp: pthread_t a pointer,
  the locks 64, 48 and 200 bytes with their initializers' signatures (section 3), CLOCK_MONOTONIC 6,
  _SC_NPROCESSORS_ONLN 58, `__error()`, struct stat with 64-bit inodes (st_dev 32 bits at 0, st_mode 16 at 4,
  st_nlink 16 at 6, st_mtimespec at 48, st_size at 96), struct statvfs (its counts 32 bits: FilesPosix reads them by
  statvfsCountBytes, st_dev by statDeviceBytes, 8 on glibc and FreeBSD), dirent's d_name at 21, AT_FDCWD and
  UTIME_OMIT -2, macOS's errno values, FILE `struct __sFILE` and its __stdinp/__stdoutp/__stderrp, fpclassify by
  __fpclassifyd. The code generator: stderr through `__stderrp`, a thread_local's destructor through libSystem's
  `_tlv_atexit`, and the symbols macOS's headers give C functions (Emitter::cSymbol): on x86-64 the struct stat and
  dirent functions' `$INODE64` ones (stat, lstat, fstat, opendir, readdir ...: the plain ones fill the old
  32-bit-inode structs, a silent wrong layout), on both `fopen$DARWIN_EXTSN`, `realpath$DARWIN_EXTSN` (and fdopen,
  popen); a wrong name there is an undefined symbol at the link, never another function.
- **thread_local:** every access of a thread_local goes through `llvm.threadlocal.address`, as clang's does, never
  the global's own name as an operand: a user's thread_local, a static local's guard and object, a lifetime-extended
  temporary of one, and the runtime's own (kpp.eh.current, kpp.eh.depth and kpp.eh.stack, kpp.thread.exits).
  Without it an unoptimized build for macOS arm64 kept the address the TLV descriptor's call returned in a register
  across later calls, which clobbered it. Every target gets the same IR; LLVM lowers the call to the global's address.
- **Unwind tables:** on macOS kpp's functions get synchronous unwind tables (`uwtable(sync)`) and frame pointers
  (`"frame-pointer"="non-leaf"` on arm64, `"all"` on x86-64), and the modules' compiles and a release build's ThinLTO
  link write compact unwind for a personality that is not one of Darwin's (`-femit-compact-unwind-non-canonical`;
  `-Wl,-mllvm,-emit-compact-unwind-non-canonical`). LLVM writes compact unwind only for a frame it can describe
  without DWARF (no epilogue CFI, which asynchronous tables write; a frame pointer) and, unless told otherwise, only
  with `___gxx_personality_v0`; the rest gets DWARF FDEs in `__eh_frame`, which ld64.lld drops from a ThinLTO build's
  objects. compiler/tests/macoscode.ps1 checks both on any host.
- **AddressSanitizer on macOS arm64:** `--sanitize address` for `--target macos` links LLVM 19.1.7's
  `libclang_rt.asan_osx_dynamic.dylib`, which kpp brings beside itself at `lib/clang/19/lib/darwin`
  (tools/sysroot/llvm-macos.ps1 takes it out of LLVM's macOS arm64 release, pinned by the SHA-256 LLVM's signed
  attestation gives), by its path (`-fno-sanitize-link-runtime`), with an `@executable_path` rpath, and copies it
  beside the executable: dyld finds `@rpath/libclang_rt.asan_osx_dynamic.dylib` there, wherever the program is
  copied with it. Without one beside kpp, its clang's own. macos-x64 is an error: LLVM's x86-64 runtime needs macOS
  13.7, kpp's x86-64 target is 10.15.
- **Tests:** CI's macos_build job builds every spec snippet for macos and macos-x64 against a stand-in SDK beside the
  spec (a snippet that imports C headers is skipped there; one that links against the stand-in's libSystem.tbd, which
  lists the functions the kpp/macos_* programs link, is linked), and macos_spec builds and runs the spec on a Mac
  (stage 9).

### Stage 9, kpp on a macOS host

- **Built and tested** by CI's macos_host and macos_spec jobs on GitHub's macos-15 arm64 runners: kpp built with
  Apple's clang (CMake, Ninja) for macOS 13.3 (13.3's libc++ is the oldest with the floating-point std::to_chars kpp
  uses), its programs with the bundled LLVM; hello world with `--run`, the C library project in debug and release, the
  compile server (a Unix socket in $TMPDIR), the language server, Apple's framework headers through the C import,
  `--toolchain xcode`, iOS, and in macos_spec the spec built and run natively (output that differs goes in
  <name>.macos.expected, else <name>.linux.expected; compiler/tests/spec/macos-host-known-failures.txt lists what is
  another host's).
- **What it takes in kpp:** hostTarget() is macos or macos-x64 by the processor; the compile server's descriptors are
  made not inherited after socket, accept and pipe (macOS has no SOCK_CLOEXEC, accept4 or pipe2) and a file's time is
  st_mtimespec; the language server ends with std::_Exit; `--run` compares the target with the host's by system and
  processor. macOS has no default stack size for new threads (512 KB, which the compiler's deep recursions
  overflow), so kpp defines pthread_create there, giving a thread started without attributes compilerStack once
  useCompilerStackForThreads has run (host.cpp). The allocator: an executable's malloc does not replace libSystem's
  or libc++'s on macOS (two-level namespace), so kpp uses macOS's malloc there and `--version` says so.
- **The SDK:** `--sysroot`, else SDKROOT, else on a Mac the Mac's own, as `xcrun --sdk macosx --show-sdk-path` names
  it (source.cpp's macSdk, for the program and its C libraries alike). When none: install Apple's Command Line Tools
  (`xcode-select --install`) or give one.
- **The release for macOS:** every release carries `kpp-<version>-macos-arm64.tar.xz` beside the Windows and Linux
  packages. It brings its own toolchain, LLVM 19.1.7's clang, lld and llvm-ar with clang's headers and the macOS
  runtimes, from LLVM's own macOS arm64 release unchanged (pinned file by file), which kpp takes before the clang on
  PATH, as Windows' kpp takes llvm-mingw: a Mac needs nothing else but Apple's SDK (the Command Line Tools or Xcode).
  Apple's clang is refused for kpp's IR (kpp's IR needs LLVM 19's). LLVM's binaries are built for macOS 14, so the
  release needs macOS 14. `kpp --version` names the bundled toolchain `bundled: builds macos by default`. Apple
  Silicon only; unsigned, so a browser's download needs `xattr -dr com.apple.quarantine` once (its README.txt).
  docs/build.md, "Installing".
- Not built yet: signing and notarization of the macOS release (an Apple Developer ID), rpmalloc on macOS (it needs a
  malloc zone of its own), an x86-64 Mac as the host and its release, a .dSYM made by kpp itself (a project's step
  runs dsymutil: docs/build.md), the debugger's views in LLDB, and Xcode and CLion integration.

### Xcode's tools for what is not kpp code

A Mac developer's build must be compatible with the Xcode toolchain, updated every year with Apple's new SDKs. The
rule:
- **kpp compiles kpp code, Xcode's tools do the rest.** Under `--toolchain xcode` the C import's headers are
  preprocessed by Xcode's clang, the C libraries are compiled by it, and the link is its link: Apple's linker. kpp's
  own modules are compiled by the LLVM clang they are compiled by without the option (KPP_CLANG, an installation's
  own), which reads kpp's IR; what leaves kpp is Mach-O objects and the C calling convention, which Apple keeps from
  one Xcode to the next. Xcode's clang is the one `xcrun --find clang` names: the selected Xcode's, or the Command
  Line Tools'.
- **Every other platform is as it is**, and so is a Mac build without the option (lld, as stages 8 and 9 have it):
  building a Mac program on Windows or Linux has no Xcode to ask. The option on another host, or for another target
  than macOS and iOS, is an error.
- **Release builds:** the modules are ThinLTO bitcode as elsewhere, and Apple's linker finishes the optimization with
  its own LLVM. That works as long as Apple's LLVM is no older than the one that wrote the bitcode (LLVM reads older
  bitcode, not newer); a linker that cannot read it says so at the link, by name, never a silent difference. So
  kpp's LLVM for Apple targets must not run ahead of the oldest Xcode supported; finishing the optimization inside
  kpp before the link (native objects only) is the fallback, not built. With the C libraries compiled by Xcode's
  clang with `-flto`, the same linker optimizes across them and kpp's code.
- **Objective-C sources and frameworks:** a C library's `.m` and `.mm` files are sources in a build for macOS
  (`objcArc()` for automatic reference counting), and a target links frameworks (`framework("Metal")`,
  `weakFramework("CoreHaptics")`), with either toolchain: docs/build.md, "C and C++ libraries". kpp itself reads no
  Objective-C: what crosses into kpp code is C functions, as for every library.
- **A universal executable:** `cell.universal({"arm64", "x64"})` is a cell of the project's matrix that compiles
  nothing: its executable is those configurations' executables joined (lipo), built when one of them changed, and its
  own steps run on it (the dSYM of the universal executable). Typed, not a command step: a command step belongs to
  one cell and cannot make kpp build two others first. The bundle's resources are `linkDirectoryAfterBuild(FROM,
  TO)`, a step kpp does itself. docs/build.md, "C and C++ libraries" and "Steps after the build".
- **The system's version:** clang's `__builtin_available(macOS 10.15, *)` is the library's
  `std::osAtLeast(std::MacOS(10, 15))`: true on macOS of that version or later and on every other system, the
  system's own check on a Mac and on iOS (libSystem's `_availability_version_check`, which compiler-rt's function
  behind clang's form calls too), the constant `true` elsewhere; with iOS, `std::osAtLeast(std::IOS(15))` and
  `std::osAtLeast(std::MacOS(10, 15), std::IOS(13))` for both. docs/stdlib/osversion.md.
- **Apple's C framework headers through the C import:** a macro whose body is a pragma (CoreFoundation's
  `CF_IMPLICIT_BRIDGING_DISABLED`, `_Pragma("clang arc_cf_code_audited end")`) is no constant and is not expanded out
  of its place, where clang refuses it. `#pragma options align=power`, `natural` and `reset` leave every struct the
  layout it has anyway; `align=mac68k` and `packed` are errors. The library's `truncate` takes the platform's
  `off_t`, `long long` on macOS, so a program's import of unistd.h declares it the same way. Objective-C headers
  (AppKit, Metal, Foundation's classes) are not C and are not imported: a `.m` or `.mm` file of the project's reaches
  them.
- Not built yet: Xcode's tools as the default on a Mac (lld is, and the option is asked for), and `--lto full` and
  `--via-cpp` with it (errors).

### iOS as a target

- **Two targets:** `--target ios` (a device: `arm64-apple-ios15.0`) and `--target ios-simulator` (the simulator of an
  Apple Silicon Mac: `arm64-apple-ios15.0-simulator`). No x86-64 simulator. The oldest iOS is 15.0 (one line,
  target.hpp).
- **One platform in the code:** `config::platform == Platform::IOS` for both, in kpp code and in build.kpp
  (`source(..., Platform::IOS)`); macOS stays `Platform::Mac`. Under the program iOS is macOS's system (Mach-O,
  libSystem, the same arm64 ABI), so the compiler's target is macOS's with a flag (Target::ios), and the library's
  macOS layer serves both (`requires config::platform == Platform::Mac || config::platform == Platform::IOS`).
- **The SDK** is the iOS one of that kind: `--sysroot`, else SDKROOT, else on a Mac `xcrun --sdk iphoneos` or
  `iphonesimulator`; one that is another system's is an error by name (its libSystem.tbd lists no arm64-ios).
- **What kpp makes** is the executable, as elsewhere, with either toolchain (lld, or `--toolchain xcode`). The app
  around it, its signature for a device and the store are Xcode's, which links kpp's objects itself or takes the
  executable. Objective-C sources and frameworks are as on a Mac (UIKit in place of AppKit).
- **`--run` is an error:** no Mac runs an iOS program directly. In a simulator it runs through Apple's `xcrun simctl
  spawn`, which CI does (macos_host, "iOS, on a device and in the simulator": both targets with both toolchains, the
  Mach-O's platform 2 and 7, the simulator's program run in one).
- Not built yet: a static library or objects alone for Xcode to link (`--defer-link` writes the link command), the
  test runner in the simulator, sanitizers.

## Sanitizers and debug checks
- `--sanitize address` (AddressSanitizer: Windows, Linux and macOS arm64), `--sanitize thread` (ThreadSanitizer,
  Linux only), a configuration's `sanitize(NAME)` in build.kpp, and the constants `config::sanitizeAddress` and
  `config::sanitizeThread` (build.md, "Sanitizers"). A sanitizer kpp cannot give for a target is an error, never a
  build without it. kpp brings the runtimes the toolchains it links with lack, LLVM 19.1.7's, beside itself: Linux
  x86-64's ThreadSanitizer and AddressSanitizer runtimes and macOS arm64's AddressSanitizer runtime (stage 8).
- `--sanitize-callbacks PREFIX`, a configuration's `sanitizeCallbacks(PREFIX)`: a program that brings its own checker
  of memory accesses (a race detector) builds with AddressSanitizer, and each load and store calls the program's
  `PREFIXload4`, `PREFIXstore4`, ... in place of AddressSanitizer's check (build.md, "Sanitizers"). It is one typed
  call, which stands for the options of LLVM's pass that such a checker needs together, so that a configuration's
  build.kpp says all of its build: build.kpp gives clang no `-mllvm`. The prefix is an identifier, and without
  `--sanitize address` it is an error, never a build whose checker nothing calls.
- `--sanitize undefined`, kpp's own checks of division by zero and float to integer conversions, through the assert
  hook (no runtime library), and `--sanitize overflow` for signed overflow, which kpp wraps (so not undefined there,
  and a sanitizer of its own); `config::sanitizeUndefined` and `config::sanitizeOverflow` say they are on. A program
  may have a configuration for each, as its own debug build target.
- Debug containers check bounds in a debug build (the standard library's Vector, Array, String, StringView, Deque and
  the rest, with config::debug). There are no debug fills (MSVC's 0xCC in locals without an initializer, 0xCD/0xDD/0xFD
  around heap blocks): kpp zeroes what has no initializer (locals, members, `new T`), and that zero is the rule, so
  there is no garbage to show; a local's read before anything is assigned to it is a compile error instead (section
  7, item 8).
- A shift count is taken modulo the width of the shifted (promoted) type, at run time and in a constant: `x << n` is
  `x << (n & 31)` for an i32. C++ leaves a count outside 0 to the width minus one undefined; x86 and AArch64 mask it,
  and code relies on that (INT32_MIN << INT32_MAX is 0). kpp emits the mask (free on both), so an optimized build
  cannot fold LLVM's poison into anything else.

## kpp format

`kpp format` lays out kpp source in kpp's style, built on the compiler's lexer and parser (the parser's format mode,
ParsedFile::formatRoles). Its rules are in [format.md](format.md). The rules of the design:
- Only whitespace changes: the output is lexed again and must have the input's tokens and comments, else the file is
  left as it is and reported. A file with a parse error is left untouched, whole.
- The project's style is a `.kppstyle` file beside build.kpp, `key = value` lines; without one, kpp's default. 13
  settings (indent, columns, braces, case-indent, namespace-indent, access-label, wrap-operator, continuation,
  pointer, braced-list-spaces, template-space, initializer-commas, blank-lines-between-functions), each with a closed
  set of values; an unknown name or value is an error. `columns` takes only the widths the tests cover (130, 100, 80,
  160).
- The default writes braced lists `{1, 2}` and `template<typename T>`.
- One-liner or expanded is the writer's choice, kept by every style.
- The formatter wraps long lines itself; the writer's breaks inside a statement are not kept. A function's parameters
  are all on one line or one per line, never in between, and call arguments likewise (no greedy filling); each nested
  list decides on its own, an argument that is a call staying whole on its line or wrapping its own arguments one per
  line, aligned after its `(`.
- The git filter lets a file that does not parse through as written.
- The formatter changes only what its rules cover, and is extended as nuances are found.
- Line ends are kept per file. Not built yet: kpp's code and the game formatted by it, once kovarex has seen what it
  changes (`kpp format --stats`), and then `kpp format --check` in run_tests instead of kppstyle.py's layout rules.
- A constructor's initializer list or base clause is one item to a line exactly when its `:` starts a line (that is
  the kept fact); `namespace-indent` is about `namespace` only; `braces = end-of-line` leaves `else` and `catch` on
  the line after the `}`; with a numeric `continuation` the `(` of a control statement stays aligned. An empty line is
  kept in every style, since a round trip through a personal style must bring it back: inside a statement it is a
  line break no wrapping removes, next to an operator it goes to the side `wrap-operator` breaks on, and before a
  body's `{` it keeps that brace on its own line under `braces = end-of-line`.
- Tests: each setting has its own golden files (one input, an expected file per value), plus the few combinations
  that interact (indent tab with continuation, braces with one-liners, columns with wrap-operator); the round-trip,
  idempotence and perturbation checks run per configuration tested.

## More language rules

### Two-phase lookup of a template's non-dependent calls

C++ binds a call in a template that depends on no template parameter where the template is defined, to the
declarations before it: `int helper(double); template<class T> int call(T) { return helper(1); } int helper(int);`
makes `call(0)` 1. kpp's lookup sees every declaration of the name, as all of its lookup does (symbols are
order-independent), so the same `call(0)` is 2. C++ that relies on the earlier overload says it explicitly in kpp: a
cast of the argument, or a qualified name.

### No text mode

kpp's file streams are binary on every platform: `"\n"` is written as LF on Windows too, and nothing is translated
when reading. getline with the newline as its delimiter drops a `\r` right before it, on every platform, so CRLF files
still read as lines ([streams](stdlib/streams.md)).

### noexcept in the function type

As in C++17, `void() noexcept` and `void()` are two types (TypeTable::function's noexcept, printed in the type, so two
instances or overloads never meet in one LLVM name). A function's name has the type it declares, noexcept as the
instance says (`noexcept(cond)` under the template's arguments); declaredTypeOf stays the signature without it, which
calls, overrides and redeclarations compare.
- A conversion drops noexcept, as one adds a qualification (rank 1, worse than the identity, so overloads on it
  choose), for a pointer, a member pointer and a reference, and none adds it: a function or a closure whose call
  operator may throw, given where a noexcept one is wanted (an assignment, an argument, a return, a static_cast), is
  an error; a C cast and reinterpret_cast are not.
- A template deduces it (T as the whole type; `R (*)(A...) noexcept(N)` binds N; a plain `R (*)(A...)` parameter
  takes a noexcept function, as a call converts it), a partial specialization matches it exactly, a conditional of the
  two types is the plain one, and `+closure` and a closure's conversion carry its call operator's.
- The condition, as that of `implicit(...)`, is a constant bool or integer, or an object that converts to one
  ([expr.const] 10). One that names nothing (for an instance's arguments too), reads a variable, or is a pointer or a
  function (`noexcept(quiet)` of a `constexpr bool quiet()`) is an error.
- The noexcept operator reads it through a pointer, a member pointer and a closure.
- An overrider of a noexcept function is noexcept, with `override` or without, and every declaration of a function
  says the same.
- An exception leaving a noexcept lambda's body ends the program, as one leaving a noexcept function does.
- A handler of `void (*)()` takes a thrown noexcept pointer ([except.handle] 3.3).

### A destructor's exception specification

As in C++ ([except.spec] 8): a noexcept-specifier says, defaulted or not; with none, written or implicit, a
destructor may throw exactly when a base's or a member's may, the variant members of a union and of an anonymous union
among them, pointers, references and statics not. A declaration without a specifier says what the implicit one would,
so `S::~S() noexcept(false) {}` of `~S();` says otherwise than its declaration, an error. `~S() noexcept = default;`
over a member whose destructor may throw is noexcept through the destructor helper that destroys its members.

One answer, the resolver's destructorMayThrow, cached as a trait. A closure's parts are the code generator's, so the
checker does not know a class holding a closure by value (its override is not refused, and the noexcept operator says
it does not decide), and Emitter::destructionMayThrow walks such a class itself. Three things read it:
- the noexcept operator: `x.~X()`, `p->Base::~Base()`, `delete p` with a deallocation function that says otherwise,
  a call returning a class by value;
- the body, as a noexcept function's (emittingNoexcept): an exception leaving a destructor that may not throw ends the
  program;
- the override check: a destructor that may throw over a noexcept virtual one is an error, an implicit one too, by a
  member's noexcept(false) ([except.spec] 4). A class of no template is checked where it is written, an instance when
  it is laid out (collectVtables), as naming it does not instantiate it.

### No implicit fallthrough

Every group of statements after a label ends with an implicit `break`:
1. Each label begins a group of its own: `case A: case B: build();` runs build() for B alone, and an empty `case A:`
   is a case that does nothing. A body several values share is one label, `case A, B, C: build();`, as in Go and C#
   (C++'s case takes a conditional-expression, so the comma is no comma operator): each value is a case of the
   label's block, and a kpp enum's exhaustive switch counts every value. A value that two labels of a switch share,
   or one label lists twice, is an error, as C++'s duplicate case value ([stmt.switch] 2; Walker::checkCaseValues),
   and so is one that the type switched on has not (`case 300:` of a u8), whose case is never taken. `case A ... B:`
   is a label of every value from A to B, GCC's and clang's range (C2y's): it shares no value with another label, holds
   at least one, and names the enumerators it spans.
   A label of another enum in a switch on an enum class, a kpp enum or a union enum's tag is an error too, as C++'s
   scoped enums convert to no other type (Walker::checkCaseTypes), and a qualified name whose qualifier names nothing
   says which part is not declared.
2. `fallthrough;` is the last statement of a group with another group after it (Go's rule), a group of `fallthrough;`
   alone too, and runs on into it; anywhere else, inside an `if`, in the last group or outside a switch, it is an
   error.
3. A label nested in another statement (Duff's device) is an error: it means nothing with implicit breaks. The
   converter writes one as a label of the function that a case of the switch jumps to: `case 3: goto switch1Case3;`.
4. Each group is a scope of its own: `case 1: Foo f; ...` needs no braces, two groups may declare one name, and a
   group's objects are destroyed at its end. A `for constexpr`'s element is its group. What the body declares before
   its first label is in scope through the body, as in C++'s one block: `switch (ty) { using enum Kind; case Motion:
   ...`.
5. `break;` keeps only its early-exit meaning (inside an `if`, in the middle of a group); a `break;` that is a group's
   last statement, also as the last statement of a block that ends it, is an error naming the fix ("every case ends
   with a break: remove `break;`"). `case A: break;` is written `case A:`.
6. `[[fallthrough]];` is an error: `fallthrough;` alone says it ("write `fallthrough;`, not `[[fallthrough]];`").

The code generator and the evaluator break at a group whose end is reached and run on into the next group after a
`fallthrough;` (Walker::checkCaseEnds checks the rules). C and C++ text keep C's switch (SwitchStmt::cRules, set by
the parser): an imported C header's inline function, the C++ that a conversion reads and a C++ corpus given to kpp.
Their labels side by side share one group and a case runs on into the next, and in C++ text a case that can reach the
next label must say so, by the statements alone: `break`, `return`, `continue`, `goto`, `throw`, `[[fallthrough]];`,
a block or both branches of an `if` ending so. `--no-implicit-fallthrough` is accepted and does nothing.

The converter writes C++'s switches by these rules (FileConverterBodies.inl's walkSwitchBody):
- A group's trailing `break;` goes, also as a block's last statement and as a group's only statement (`case A:
  break;` becomes the empty `case A:`), with a `break;` right before it, which C++ never reaches (`break; break;`),
  and so does one a macro's expansion writes where the text proves it ends a case (dropTrailingBreaksInExpansion):
  after a label of the expansion, or at its top level where the use is the last statement of its group, with the
  empty statements after it (`} break;;`).
- C++'s running on into the next case is written `fallthrough;`, after the brace of a block that ends the case; none
  follows a macro's use whose expansion ends its case, nor declarations before the first label that run nothing (a
  using-declaration, `using enum`, an alias, a class).
- A `case` label directly followed by another (comments between too, and C++'s `[[fallthrough]];` as its only
  statement) is one label with it (shareLabels): the text from its `:` to the next one's value is `, `, the comments
  in it go on lines of their own above the label, and in a macro's expansion `case a: case b:` is `case a, b:`. Two
  labels stay apart, the first given `fallthrough;`, beside a `default` (`case A: fallthrough; default:`, as
  `default: fallthrough; case B:`), where a macro's use writes the next, for a range (`case 1 ... 5:`), and where a
  preprocessor line is between them (an `#if` the conversion may drop with what follows).
- A declaration among a case's statements that a later case names (`case 0: int count; ... case 1: count = 2;`, one
  scope in C++, whose jump past it is allowed as it runs nothing) goes before the switch's first label: a variable
  without an initializer, a static one of a literal, a type, another name; not where a case before it has the name for
  something else, whose later uses stay an error.
- A switch without a `default` whose cases leave enumerators of its enumeration out gets an empty `default:` after
  its last case (defaultForEnumeratorsLeftOut). C++ lets their values fall out of the switch, where a kpp enum's names
  every value (8.4) and an unscoped enumeration's is a likely slip (section 7, item 8). One that names every value
  gets none: a value outside the enumeration stops the program there if it is a kpp enum, as in kpp's own code. Nor
  does one with a range, or with a label that a macro writes or that is nested in a statement.

### Explicit by default

A constructor or a conversion operator converts implicitly only when marked `implicit`; an unmarked one is what
C++'s `explicit` one is.
1. Braced lists. A function argument's outermost braces name their type, whatever they reach: a constructor, an
   aggregate, a class through an InitializerList constructor without `implicit`, or `{}`: `move(Point{1, 2})`,
   `reset(Color())`, not `draw({1, 0, 0})`, which is an error naming the fix ("write `Point{1, 2}`, not `{1, 2}`").
   Three exceptions:
   - A parameter that is an InitializerList itself, `max({a, b, c})`, or a reference to an array, `clear({v, v, v, v})`
     of a `const u32 (&)[4]`: the braces are the list or the array's elements.
   - A class that has no name, `struct { void* instance; } data;`, or a member class of one, and a lambda's: no code can
     write its type, so a constructor's `data({nullptr})` stays as in C++, and `Query<i32, decltype([](i32) {})> query(5, {});`.
   - A list given where a list is wanted: braces that build the parameter's class through its InitializerList
     constructor marked `implicit`, as every container of the standard library marks its own (Vector, the maps and
     sets, Deque, List, ForwardList, a Span of const elements), name none: `fill({1, 2, 3})`, `fill({})`,
     `lookup({{"a", 1}, {"b", 2}})`, `Holder h({1, 2})` of a `Holder(const Vector<i32>&)`. Only through that
     constructor: braces whose elements it does not take (`{3, "x"}` of a `Vector<String>`, which C++ makes
     Vector(3, "x"), three copies of "x") and a class whose list constructor has no mark name their type. An
     overload added beside, whose class the same braces build (a HashSet's beside a Vector's, a Color's beside a
     `Vector<f32>`'s), makes the untouched call ambiguous, an error as in C++, never another choice made silently;
     an InitializerList parameter's overload added beside takes the call, as in C++.

   A parameter whose type is the function template's own parameter is no exception once the call has decided that
   type, from another argument or the parameter's default: `std::exchange(handle, Handle{})`, not
   `std::exchange(handle, {})`; a container's list is unnamed there too. Braces that deduce an array's bound or an
   InitializerList's elements are that parameter's own (`count({1, 2, 3})` of `const T (&)[N]`). A list is checked
   against the parameter as the call makes it, its narrowing and the constructors that it calls: `fill<i32>({1.5, 2})`
   of a `fill(const Vector<T>& values)` is the error that `Vector<i32> values = {1.5, 2};` is.

   A call of a function's value, that is of a lambda, through a pointer or a reference to a function or by an object's
   `operator()`, takes braces that name no type: `f({1, 2})` with `auto f = [](Point p) {...}` is checked as
   `Point p = {1, 2};` is.

   What a requirement or a function's signature asks is whether the list initializes the parameter, as in C++, not whether
   its braces name a type: `requires { draw({1, 0, 0}); }` holds where `draw(Color{1, 0, 0})` does.

   In parentheses a list is the argument of a constructor of a class that has constructors (its own or inherited),
   never the object's own list, as C++'s direct-initialization has it: `new Pick({1, 4})`, `: pick({3, 4})`,
   `: super({7, 8})` and a delegating `: Pick({2, 9})` give Pick(Sum) the list as `Pick p({1, 4});` does, at run
   time and at compile time. An aggregate's list, which only its copy constructor would take, stays its own, as in
   C++, and this rule refuses it.

   Inside a braced list whose element type is known (an InitializerList's elements, a struct's members, an array's
   elements) nested braces never name a type, at any depth (Go's rule):
   `Values values({{"hello", Color(5)}, {"foo", Color(7)}});`.

   In `return {x, y};`, a variable's `Color c = {1, 0, 0};` and an assignment's `c = {1, 0, 0}` the braces stay
   unnamed: a list of two or more values takes a constructor with no mark, and `{a}` needs `implicit`, as `= a`
   does, also as an element of a list or a default argument. An assignment gives the list as the argument to each
   operator= of the class, the implicit one among them, and the one that takes it best is called (C++'s [expr.ass]
   10, [over.ics.list]); two alike are an error. The implicit one takes the temporary that the list initializes, and
   `{b}` with b an object of the class takes b itself: the list is checked as the variable's and the assignment as
   `c = Color{1, 0, 0}` (a const object, or a class with a const or reference member, is an error), and its value is
   the object (`a = b = {}`). A class whose default constructor only section 29 keeps takes `{}` after one that has
   it in C++. `x = {v}` of a number, an enumeration or a pointer is `x = t` with `T t = {v}`.
2. A default constructor is never a conversion: `T x = {};` and `return {};` take an unmarked one.
3. A constructor or a conversion operator has no `explicit`: plain `explicit` is an error naming the fix
   ("constructors are explicit by default, remove explicit"), and `explicit(cond)` is written `implicit(cond)`, the
   positive form: `implicit(isConvertible<U, T>) Optional(U&& v)`. `implicit` twice, or `implicit(cond)` beside a
   plain `implicit`, is an error.
4. A contextual conversion (`if`, `while`, `!`, `&&`, `||`, `?:`) takes an unmarked `operator bool`, as C++'s
   `explicit operator bool`; `switch` on a class needs a marked conversion, as C++ needs a non-explicit one
   ([stmt.switch] 2). A copy (`bool b = x;`, an argument, a return, an assignment) takes only a marked one (an
   `implicit operator int()` beside it gives the bool).
   Every argument converts by this rule, whatever is called: a function by its name, a lambda, a pointer to a function,
   an object's `operator()`, a constructor; written out or an element of a pack (`take(args...)`), in each instance.
5. Class template argument deduction by copy (`Box b = 5;`) takes marked constructors only, as C++'s explicit guide
   is no candidate there ([over.match.class.deduct] 3); written guides are as in C++, `explicit` on one included.
6. Inherited constructors keep their base's mark; a copy or move constructor is never a conversion. The base's own copy
   and move constructors are not inherited ([over.match.funcs.general] 9): `Heir heir{base};` is an error, as
   `Heir heir(base);` is. The arguments of an inherited constructor are evaluated before anything of the object is made
   ([class.inhctor.init] 1), then the bases that stand before the one it comes from are made, that base by it, and the
   rest as a default constructor makes it.
7. An aggregate's members are copy-initialized from its values, a parenthesized list as a braced one (C++'s
   [dcl.init.general] 16.6.2.2): `Target t(source)`, `Target{source}`, `Target t = {source, 1}`,
   `new Target{source}` and `emplace_back(source)` take only a marked constructor or conversion operator of the
   member's type. So do an array's elements, an InitializerList's, the parameters of a constructor that a list
   chooses, and all of these in lists inside a list, with braces of their own or left out. The braces after a member's
   name, `.held{v}`, initialize it directly, as `Held held{v};` does, by an unmarked one too ([dcl.init.aggr] 4.2);
   `.held = v` and `.held = {v}` are copies.

An unmarked constructor or conversion operator is explicit (isExplicit), except a copy or move constructor (not a
template, its one parameter a reference to the class itself) and one of no parameters. The checks run in template
code too (a template's own walk for what is not dependent, each instance for the rest), and a requirement's probe of
an assignment the value reaches by no implicit conversion is not met (`requires { t = u; }`, which Vector's assign
and insert ask). The errors name their fix, which the converter applies:
- Plain `explicit`: "remove `explicit`". `explicit(cond)`: "write `implicit(...)`", the condition turned round (a
  negation's operand, `a && b` for `!a || !b`, else `!cond`).
- A function argument's outermost braces that name no type, of a call, a construction, `new` or a member
  initializer: "write `Point{1, 2}`, not `{1, 2}`", or for a long or multi-line list "write `Point{`, not `{`". The
  type is one the call can write:
  - as the parameter writes it, a name declared in a namespace or a class qualified by them
    (`NetworkHelper::Values`), each name found from the parameter's own scope, so that the fix is the same whatever
    file is walked first;
  - else (a class template's member alias, a template parameter, a template argument written by a name its
    namespaces or classes qualify) the type in kpp's spelling (`Pair<RecordID, f32>`, `Vector<i32>`,
    `Vector<agui::AreaAlign>` for a parameter's `Vector<AreaAlign>`; `Box<int>` stays as written), the last
    arguments left to the template's defaults where they give them, as C++ writes `std::span<int>`, and an unsigned
    value as its number (`Masked<i32, 18446744073709551615u>` for u64(-1)); a type declared in a class template's
    instance after that instance (`Timer<Calendar>::Trigger`, `Timer<i32>::Box<f64>::Lid`) and a full
    specialization by its template and the arguments it writes (`FlatSet<IndustryID, std::Less<void>>`);
  - a function's local class by its bare name in that function, where the name is visible (`UpgradeCount{...}`);
  - for an aggregate of one part that is an aggregate itself, given two or more values, the braces brace elision
    dropped (`Array<C, 5>({ {1, 2}, {3, 4} })`: write `Array<C, 5>{{ {1, 2}, {3, 4} }}`, as
    `Array<C, 5>{ {1, 2}, {3, 4} }` has more values than Array has members); a long or multi-line list, whose fix
    names its `{` alone, gets the type there where no value is a list itself, brace elision giving the part the
    values as C++'s copy of the list did (`std::Array<i32, 256>{`), and no fix where one is, as its `}` would need a
    second one too;
  - for a pointer `nullptr`, or the value of `{p}`;
  - in template code, as its instances decide: one error where they agree; no fix where the type differs by
    instance (`Helper<T>::select({a, b})`, a specialization's parameter each) or one instance's type is one the
    template's line cannot name (a function's local class), each instance naming its own, for a hand edit. A class
    template's constructor written in its class that gives the braces to its own instance, delegating
    (`: Range({}, last)`) or initializing a data member (`: compares({})`), gets the type as the template writes it,
    the parameter's or member's dependent type (`Tenum{}`, `std::Span<SortFunction * const>{}`), which every
    instance agrees on.
- A list of two or more values that no constructor takes, for want of its elements' conversions to the
  InitializerList's type, is that conversion's error (`Box<Strict> b = {5, 6};`); `{a}` in a copy-initialization
  needs `implicit`, `{a, b}` and `{}` do not.
- A conversion through an unmarked conversion operator is the checker's error, as one through an unmarked
  constructor: a copy-initialization (`Target t = s;`, an argument, a return, `int n = s;`) and a non-const
  reference bound through `operator Base&` name the direct-initialization (`Target(...)`, `int32(...)`,
  `static_cast<Base&>(...)`); a built-in operator's class operand (`1.0 + value`, `kind = result`, `values[index]`,
  `index[values]`) says "the built-in + takes Value only by its conversion operator to double"; a call of an object
  through its conversion to a function (`caller(4)`) likewise.
- A function argument's braces for a parameter that is a reference to an array name a type C++ cannot write as
  `T{...}` (`const int[3]{...}`): the error has no fix clause, and an alias's braces
  (`using Three = const int[3]; sum(Three{1, 2, 3})`) pass a temporary array, which code generation does not make
  yet.

`--explicit-by-default` is accepted and does nothing. `--convert` reads its C++ as C++, an unmarked constructor
converting: it marks such a constructor or conversion operator `implicit` (after an attribute and a template's head,
which a macro may write, `LIB_TEMPLATE(typename T) LIB_NODISCARD Box(T v)`), drops an `explicit` and writes
`explicit(condition)` as `implicit(!condition)`, also where a macro's expansion declares one in a class's body, or in a
class the expansion defines.

`--implicit-uses FILE` lists each `implicit` mark with its uses (the places code generation converted through it)
and how often whether it converts implicitly was asked (isExplicit: every conversion, overload candidate, requires
clause and trait, whatever the answer, so one asked about keeps its mark even when no conversion took it); one never
asked about changes nothing when it goes. The asked counts vary with -j (cached answers); their 0 does not, nor the
uses. The converter keeps `implicit` only where a build asks about it: programs/factorio/implicit-dropped.cmd builds
the converted program with `--implicit-uses` in every configuration of every platform, since code a false `when`
leaves out asks nothing, and implicit-dropped.py lists each mark that no build asks about in
overrides/implicit-dropped.txt, by file, class and parameter names (two marks sharing a key go only if both can),
which the converter then leaves out. A new or changed declaration is not on the list and keeps its mark, so the list
can only be stale in the safe direction.

### What an object of another class converts to

What makes a T of an object s of another class, or binds a reference to T to it, is one decision, which the checker,
the constants, the type traits and code generation ask (`GlobalScope::objectFrom`, `referenceFrom`, `assignedFrom`):
- **A copy-initialization** (`T t = s;`, an argument, a return, a member of an aggregate) weighs T's marked constructors
  that take s without a conversion function against s's marked conversion functions that give a T, a reference to one
  or an object of a class derived from it, by how each takes s; the best is taken, two alike are an error
  ([over.match.copy]). A T that a function gives by value is t itself; what it gives by reference, or of a derived
  class, T's own constructors then copy or move.
- **A direct initialization** (`T t(s)`, `T{s}`, `T(s)`, a cast, `new T(s)`, a member initializer) takes the constructor
  of T that takes s as it is, a template too, marked or not. Where none does, it takes what s's best conversion
  function gives for the parameter of T's copy or move constructor: a T by value is t itself, a reference to one is
  copied or moved. Only then comes another constructor of T that takes what s converts to ([over.match.ctor]).
- **An object of T itself, or of a class derived from it,** is given to T's constructors alone: a conversion function
  to its own class or to a base of it is never called ([class.conv.fct] 4).
- **Among conversion functions** the one is taken that takes the object best (const, `&`, `&&`), then the one whose
  result needs the better conversion ([over.match.best] 2.2, [over.ics.rank]): a pointer without an added const before
  one with it, a nearer base's before a farther one's; then a function before a template's, the more specialized of
  two templates by the types they convert to, and the more constrained of two that one class declares. One whose own
  requires clause does not hold converts nothing. Two alike are an error: those of two bases too, though one class
  template declares both, and two specializations of one template (`f(s)` of `f(i32)` and `f(f64)`, given s with a
  `template<typename T> operator T()`).
- **A derived class's function hides a base's** where both convert to exactly one type (`operator const i32()` hides
  no `operator i32()`), whatever their const, `&`, `&&` and requires clauses, one that does not hold too; the types of
  two templates are the same but for the parameters' names (`operator T*()` in both). What is hidden converts nothing.
- **`s.operator T()`** names the functions that convert to exactly T, a template's too, its parameters deduced from T
  as it is written (`operator const i32&()` is `template<typename U> operator U&()` with U a `const i32`); those of a
  class hide its bases'. s picks one of them as a call of any member function does: by its const and its value
  category, a function before a template's, the more specialized of two templates, by requires clauses, and ambiguously
  where two bases have one each. `s.Base::operator T()` and `super::operator T()` name the base's.
- **An unmarked function** converts s in a direct initialization and a cast alone, and only where it gives the type
  itself, or a pointer that a qualification conversion makes it: one that gives a class derived from T makes no T
  ([over.match.conv] 1, [over.match.ref] 1).
- **A number, an enumeration or a pointer** is the result of one conversion function and at most one standard
  conversion; braces around s narrow after the function as they do before it. `switch (s)`, `delete s` and the count of
  `new T[s]` take the one type of their kind that s's marked functions name, none or several being an error ([conv] 5).
  An operand of a built-in operator is what the function gives, with no second conversion ([over.match.oper] 9), and
  the index of a subscript an integer or an unscoped enumeration. A template that takes s takes part in that choice for
  each type it can give ([over.built]): beside an `operator i32()` it gives every other number, so `s + 1` is ambiguous,
  and beside an `operator i32*()` a `const i32*`, so `*s`, `s[0]` and `s == nullptr` are. Where C++ forms no such
  conversion, the checker itself says why (`checkClassToScalar`): two functions alike, one that is not marked
  `implicit` where nothing is written, a const object or a temporary that the function does not take, a reference that
  binds nothing it gives. So a requirement that writes the conversion is not met, and a signature that writes it does
  not form.
- **A reference to a T** given s binds what a function gives as an lvalue of T (for a `T&&`, as an object that ends);
  a `const T&` or a `T&&` binds a temporary otherwise, which is made as a copy-initialization makes a T. Where s's best
  function gives an lvalue, a `T&&` binds nothing: an error ([dcl.init.ref] 5, [over.match.ref]). Direct
  initializations take unmarked functions for it too, never unmarked constructors.
- **Two overloads** `f(const T&)` and `f(T&&)`, given s, are alike where two different functions serve them, an
  error, unless the function that takes s best of all gives an lvalue and the `T&&` would bind a new object. An
  assignment `t = s` picks one of T's implicit operators, the copy's and the move's, by the same rule.

### What a reference binds, and how long a temporary lives

A reference to T binds an object of T, of a class derived from T, or of a similar type (`const i32* const&` of an
`i32*`), itself; a list of one such object binds that object. What else converts to T without a cast, a number, an
enumeration, a pointer, an array, a function or a lambda, is converted into a temporary, which a `const T&` or a `T&&`
binds, in a cast (`static_cast<const f64&>(count)`) and in a reference member that a list initializes (`struct Hold {
const i64& r; }; Hold h{count};`) as in a variable.

A reference drops no const and no volatile, at any level, whether it refers to the object's class or to a base of it (an
array's are its elements'); a `T&` binds no value, a `const volatile T&` neither, and a `T&&` no lvalue of its own type
([dcl.init.ref] 5). That is an error wherever a reference is initialized: a variable, a member, an argument, a default
argument, a result, a cast, a range-for's variable, whose elements are const where it runs over a list
(`for (i32& n : {1, 2})`). One decision, GlobalScope::bindingFault, which the checker and code generation ask.

Which of two parameters takes an argument the better is said above, "How two functions compare for an argument": a
reference to the argument's own type, const and volatile aside, is no conversion, and one to a pointer counts as the
pointer does (`char* const&` before `const char*` for an array of char). A template's parameter that is a reference to a
pointer, `T* const&`, deduces nothing from an array or a function, which become pointers for a parameter `T*` alone
([temp.deduct.call] 2).

A cast in parentheses to a reference type, or by the type's name (`Ref(x)`), names what a static_cast or a const_cast
to it names, or one after the other; where they make none, x's own bytes, as a reinterpret_cast does ([expr.cast] 4):
`(const u32*&&)p` of an `i32* p` is p itself. Where that cannot be meant it is an error: the scalar read is larger than
x, a bool is read of what is no bool, or a class has a constructor for x that is not marked implicit. (`Color(x)` makes
one of the value, a reinterpret_cast names the bytes.) `Ref{x}` names what the variable `Ref r{x}` would.

A temporary ends with the full expression that makes it, but one that a variable's references name lives as long as
the variable ([class.temporary] 6):
- a reference variable's own, whole or a part of it: a member, an element, through parentheses, a comma's right
  operand, the operand a conditional picks, a cast that converts nothing. What a function returns by reference names
  no temporary of the caller's, and a reference member of a temporary neither.
- those that reference members of the variable's own object name, at any depth, where a list, parentheses or a default
  member initializer that the list leaves in place initializes them, or an init-capture `[&r = make()]` of its closure;
  and the array of an InitializerList.
- those of a static or a namespace's variable end with the program, a thread_local's with its thread.
- A range-for's range is a variable of the loop's own; each variable of a declaration ends its own other temporaries.

They end after the variable, the last made first; where the variable's initializer throws after one was made, it is
destroyed then. A constructor's member initializer that binds a reference member to a temporary, itself or through a
default member initializer, is an error: the temporary would end with the constructor ([class.base.init] 8). Constants
follow the same rule.

### What braces narrow

Braces give no value to a type that may not hold it ([dcl.init.list] 7): no floating value to an integer, and no
integer to a narrower one, to one of the other signedness that does not hold all its values, or to a floating type. A
constant is given where the type holds its value: `u8{200}`, `f32{16}`. Constant is what the compiler evaluates, by
whatever name: a const variable, a reference to one, a call, an element of a constexpr array. Any other value is an
error: `const i32 count = given; u8{count}` is one for the parameter `given`; a cast, `u8(count)`, says that it is
meant. Each element that a pack's expansion gives is judged for itself: `u8 list[]{Ns...}` takes 1 and 200 and refuses
300, and so are the values of each list that one makes, `Box boxes[]{{Ns, 1}...}`. A template's own walk, which does
not know its arguments, refuses only what has no constant value whatever they are (`Walker::surelyNotConstant`): what
is written there reads a parameter, a variable that is not const, a const one or a reference that such a value
initializes, a volatile object, an element of an array that is not constexpr, a structured binding, or calls a function
that is not constexpr.

### The noexcept operator

As in C++ ([except.spec] 6), it answers for any operand: what the operand names and what it calls without naming it
(Walker::canThrow): a class's operators, constructions, implicit and defaulted constructors by their parts and default
member initializers, a by-value parameter's copy or conversion (a template's parameters as the call deduces them, a
function object's and a lambda's too), a conversion operator, default arguments (a template's under its arguments), a
temporary's destructor, new (an allocation function that may throw, unless it is a placement one), a dynamic_cast to a
reference that needs a check, typeid through a pointer. A lambda expression copies what it captures by copy where it is
made (a variable's copy from it as an lvalue, an init-capture from its initializer), and its closure, a temporary, is
destroyed. In a template's own walk it stays undecided; a noexcept-specifier's `noexcept(noexcept(a = b))` is answered
under the instance's arguments, by a copy of the expression typed under them (the evaluator's NoexceptExpr, as
typeOfSignatureExpression does for decltype).
- A function written `= default` may throw where one that it calls may ([except.spec] 11): an operator= by those of the
  bases and members, a comparison by theirs, an `==` that a defaulted `<=>` declares and a struct's implicit one too. One
  that says noexcept itself is what it says. Its address has the type that this makes.
- A comparison that C++ rewrites (`a != b` as `!(a == b)`, `a < b` as `(a <=> b) < 0`, the operands turned round) is the
  operator that it calls.
- Not built yet: a comparison rewritten by an operator<=> whose result is a class of the program's own, a braced list as
  an argument, a lambda whose captures are not known and a fold are errors naming what the operator does not decide.

### What `c ? a : b` is

One of its operands, or an object of its own, as C++ has it ([expr.cond]):

- Two operands of one type that are both lvalues, or both objects that end (`c ? std::move(a) : std::move(b)`), are
  one of them: `(c ? x : y) = 5` writes the one picked. Of a const one and one that is not, it is const; of a class
  and one derived from it, the base's part of the derived one. A const lvalue beside an object that ends is a const
  lvalue, so either is copied, never moved from (CWG 2226; clang and g++ make an object of its own).
- An operand of another class, whose conversion function gives a reference to the other operand's type (`implicit
  operator const Text&() const`), is what that refers to.
- Any other mix is an object of its own, which the operand picked initializes: `text = c ? name : Text(1);` copies
  name, and `c ? std::move(a) : b` moves a or copies b.
- Two pointers meet as pointers to the base, to void or to the more qualified type, two pointers to members as pointers
  to a member of the derived class ([expr.type] 4, `compositePointer`), and a comparison of two converts both so.
- A reference bound to a conditional, or to a part of one, keeps the temporary that the operand picked is, or is a
  part of, as long as itself, as a reference bound to that operand does.

### A bit field given to a reference

A `const T&` or a `T&&` given a bit field refers to a temporary of its value ([dcl.init.ref] 5), which later writes to
the field do not change; through a comma, an assignment and a conditional (`c ? x.a : y.b`) too. Errors: a `T&` given
one, a capture by reference of one, and a constructor's initializer that binds a reference member to one, whose
temporary would end with the constructor ([class.base.init] 8). Not built: a conditional of bit fields as an lvalue,
`(c ? x.a : y.a) = 5`.

### A member function's qualifiers are part of its pointer's type

As in C++, `R (K::*)()`, `R (K::*)() const`, `volatile`, `&` and `&&` are five types (TypeTable::function's
memberQualifiers, printed in the type), so a partial specialization or an overload on them is chosen by them. As with
noexcept, declaredTypeOf stays the signature and a function's name carries them (namedFunctionType); no conversion
joins them. A pointer to a member function is a template argument too (`template<int (A::*M)()>`), by what `&A::f`
is, a thunk for a virtual one.

### Editors

kpp works in editors through the Language Server Protocol, `kpp --lsp` ([editors.md](editors.md)). An editor of
kpp's own comes only once kpp is mature, with all its features.

## Open questions

- **A braced list as an operator's operand** other than an assignment's (`m[{..}]`): not refused; whether its braces
  name their type, as a function argument's do, is open.
- **Braces for a parameter that is a reference to an array** (`sum({1, 2, 3})` of `const i32 (&)[3]`): whether they
  stay unnamed, as an InitializerList's do ("Explicit by default").
- **String's small-string member at run time:** the library's String reads its small-string union's inactive member
  at run time, which C++ makes undefined (a constant evaluation keeps the heap representation instead:
  "isConstantEvaluated"); whether that is acceptable is open.
- **What a used library's build.kpp sees** (section 12, "What a library's build.kpp can do"): whether it gets the
  command line's `--set` values or none, and whether `kpp update` shows what changed in a library's build.kpp and C
  imports when an update is taken.
- **SDL3's dynamic API in its kpp conversion:** SDL3 builds with its dynamic API on by SDL's default (SDL_dynapi.h):
  each public function calls through a table that the SDL3_DYNAMIC_API environment variable can fill from another SDL
  library. The conversion turns it off (programs/factorio/c-libraries/SDL3/source-edits.txt, as SDL_dynapi.h says a
  build may), so SDL's calls go direct and that variable swaps in nothing. Keeping it on needs the converter to learn
  a file's own view of the headers it includes first: SDL_dynapi.c sees SDL as a program does, not as SDL's own files
  do.
- **Wube's utility code in the standard library (parked):** once the game's code changes along with the standard
  library, Wube's handwritten utility code moves, not a fresh implementation: PropertyTree and a generic versioned
  serialiser into the standard library, decoupled from the game. Open until then: the licence label of the moved
  code, the standard library or libraries/ for each piece, PropertyTree's node size, JSON numbers (double or
  integer), which pieces come next.

## Planned

Decided, not built yet:
- **One definition for const and non-const:** `both_const` writes a getter once for both constnesses
  (`both_const B* getB() both_const`), `class_const` a class once for both (an iterator and its const iterator). Their
  details are not decided yet.
- **Named arguments**, passing only the defaults a call changes, by name; the syntax is not chosen yet.
- **A name's audience beyond its file** (section 15): `private(package)`, `private(library)`, `private(namespace)` and
  lists of functions and classes, in the order section 15 lists them.
- **A localisation library**, with its own tools, for text whose word order changes per language (section 14).
