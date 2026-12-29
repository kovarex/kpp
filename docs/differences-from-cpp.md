# kpp's differences from C++

For a reader who knows C++. kpp is C++ with a few rules changed and a few things added: what this
page does not list is meant to work as in C++. Each entry gives C++'s rule, kpp's rule, an example
where one helps, the reason and where it is decided or tested. [primer.md](primer.md) is the short form:
what to write differently, on one page.

Each entry has a status:

- **built**: works today. Every built entry has a passing snippet in `compiler/tests/spec/` or was tried on kpp, and
  every example here is built and run by the specification suite: a snippet of `compiler/tests/spec/docs/` holds its
  lines as this page writes them.
- **later**: decided, not built yet.
- **undecided**: proposed or under consideration, with no decision yet.

The readme's [Planned](../readme.md#planned) lists what is planned, design.md's [Planned](design.md#planned) the
language's part of it.

Not here: bugs and missing C++ features, unless the refusal is deliberate; platform ABI choices that
match what a C++ compiler does on that target. Where the standard library falls short of its own
specification is [stdlib-conformance.md](stdlib-conformance.md). A spec named below is a file under
`compiler/tests/spec/`. A change that adds or removes a deliberate difference from C++ updates this
page in the same commit, with its status; an example added or changed here goes into its snippet in
`compiler/tests/spec/docs/` with it (`python compiler\tests\spec\run_spec.py --check-doc` names a line that
is in none, and CI fails on one).

- [Programs and files](#programs-and-files)
- [Configurations instead of macros](#configurations-instead-of-macros)
- [Grammar](#grammar)
- [Types and literals](#types-and-literals)
- [Classes](#classes)
- [Enums, switch and typed unions](#enums-switch-and-typed-unions)
- [Expressions](#expressions)
- [Templates and compile time](#templates-and-compile-time)
- [Exceptions](#exceptions)
- [ABI and layout](#abi-and-layout)
- [Text and the standard library](#text-and-the-standard-library)
- [Tests](#tests)
- [Often expected, but as in C++](#often-expected-but-as-in-c)

## Programs and files

### No includes, and order does not matter (built)

- **C++:** a name must be declared before its use, through headers and forward declarations.
- **kpp:** the program is a set of files, and every top-level name is visible in every file, in any
  order. A forward declaration is allowed and never needed. A class declared and never defined is
  opaque: pointers to it work, an object of it is an error. An enumerator's value may name a later
  enumerator of its enumeration (`enum class E { X = K, K = 3 };`). Only a function's own declaration does not find it
  for the arguments that it is declared for there: `template<typename T> requires (rank(T()) > 2) i32 rank(T)` asks the
  other functions named rank, also where C++'s argument-dependent lookup finds this one, which is ill-formed there. For
  other arguments it is found where no other function of the name takes them, at most 12 deep.
- **Why:** it is what lets one multithreaded compiler parse each file once.
- **See:** [design 2][d2]; specs `classes/pointer_to_declared_only_class_is_opaque`,
  `kpp/enumerator_names_a_later_enumerator`, `templates/a_function_is_no_candidate_in_its_own_declaration`.

```cpp
int main() { Late late; return later(late); }
int later(Late& late) { return late.x; }
struct Late { int x = 0; };
```

### No preprocessor (built)

- **C++:** `#include`, `#define` and `#if` run before the language.
- **kpp:** there are no macros. Constants, `config::` values, `if constexpr`, `when`, `assert` and
  `for constexpr` do their work (next section). The converter turns a C++ program's macros into these.
- **Why:** the macros of a C++ program fall into a few kinds of use, and each has a feature of the language instead;
  none needs text substitution.
- **Rule:** a `#` line in kpp source, `%:` too, is a compile error, each one reported. Spec
  `language/preprocessor_directive_is_error`.
- **See:** [design 7][d7].

### One global scope: a name clash is an error (built)

- **C++:** two files can each define a `const` or `static` of one name, which have internal linkage;
  two definitions with external linkage are an ODR violation, often undiagnosed.
- **kpp:** all top-level names of the program, the standard library and C imports share one scope.
  Two declarations of one name in different files are a compile error, `const` and `static` ones
  too (a constant written alike in two files is one constant). Overloads are no clash.
- **Why:** a name means one thing in every file, and a clash is found at build time.
- **See:** [One global scope][dglobal]; spec `language/function_defined_twice_is_error`.

```cpp
// a.kpp
const int limit = 1;
// b.kpp
const int limit = 2;   // error: top-level names are global
```

### `private` makes a name local to its file (built)

- **C++:** file-level `static` and anonymous namespaces.
- **kpp:** `private` before a top-level declaration, or one in a named namespace's block (a name of the namespace its
  file alone sees). A declaration at namespace scope is never `static`: the word is an error that says to write
  `private` for a name of its file, or nothing for a global one (with C linkage, nothing). An anonymous namespace makes
  no name local, and `private` is an error in one: two files' names in one are a clash. A top-level
  using-declaration or using-directive is the program's, as C++'s in a header is; `private using` and `private using
  namespace` keep one to its file, as C++ keeps a source file's. An operator is private at the top level only; in a namespace
  it is an error. A private function overloads the global functions
  of its name in its file's calls, as a static one does those its headers declare, but a call it takes that a global
  one takes better is an error, where C++ calls the global one if the file includes it: kpp sees every file's global
  names, so it cannot tell. A library template's instance made in a file does not see that file's private operators
  for a global class, where C++ finds a static one from the point of instantiation: the instance is one for the
  program, and its call is an error; a lambda written in the file passes the comparison. A private operator whose
  operands such an instance takes without it (a global or member operator, a struct's implicit ==, an enumeration's
  built-in comparison) is an error at its declaration, as the instance would call that one.
- **Why:** one word for every kind of declaration, and C's many reused static names convert directly.
- **See:** [design 15][d15]; specs `kpp/private_names_of_two_files_do_not_clash`,
  `kpp/private_using_declaration_names_in_its_file_only`, `kpp/private_using_directive_finds_in_its_file_only`,
  `kpp/private_name_from_another_file_is_error`, `kpp/top_level_static_is_error`,
  `kpp/static_in_a_namespace_is_error`, `kpp/private_operators_of_two_files`,
  `kpp/private_function_taking_a_call_a_global_function_takes_better_is_error`,
  `kpp/private_operator_of_a_global_class_in_an_instance_made_in_its_file_is_error`,
  `kpp/private_operator_beside_a_structs_implicit_equality_is_error`,
  `kpp/private_operator_hiding_a_global_one_is_error`, `kpp/private_names_in_a_namespace_of_two_files_do_not_clash`,
  `kpp/private_operator_in_a_namespace_is_error`.

```cpp
private int helper() { return 1; }   // another file may have its own helper
```

### A name's audience: `private(AUDIENCE)` (file, package, library, class and lists built, also on a class's label; namespace later)

- **C++:** a name is a translation unit's (`static`) or everyone's; a member is its class's, its derived classes' or
  everyone's, and `friend` lets a whole class or function in.
- **kpp:** every name has one audience, written `private(AUDIENCE)`: `file` (bare `private` at namespace scope),
  `package` (a directory and its subdirectories), `library`, a list of functions and classes
  (`private(Inserter::update, Belt)`), `class` on a label (bare `private:`), and later `namespace`. On a class's label,
  `private(file):`, `private(package):`, `private(library):` and `private(Belt, Crane::lift):` make the members below it
  visible to the class and to that audience's code: the last says member by member what C++'s `friend` says of the whole
  class. A name private to a list hides no other name: one of its spelling that the listed code sees too is an error.
  `private(namespace)` is an error that says what to write instead.
- **Why:** a subsystem's helpers are visible to the subsystem alone, without a friend for each class, and one word
  covers every level; a helper of one function or class says so where it is declared.
- **See:** [design 15][d15]; specs `kpp/private_file_audience_is_bare_private`,
  `kpp/private_package_names_hide_wider_ones_within_their_package`,
  `kpp/private_library_names_of_libraries_and_of_the_program`,
  `kpp/private_package_label_members_named_in_their_package`,
  `kpp/private_list_names_named_by_the_listed_functions_and_classes`,
  `kpp/private_list_label_members_named_by_the_listed_code`, `kpp/private_list_name_named_by_other_code_is_error`,
  `kpp/private_audience_not_built_yet_is_error`, `kpp/private_audience_misplaced_or_unknown_is_error`,
  `classes/struct_private_audience_label_is_error`.

```cpp
private(file) i32 helper() { return 1; } // the same as private i32 helper()
private(Inserter::update, Belt) const i32 REACH = 3; // Inserter::update's and Belt's
```

### A template's calls see every declaration (built)

- **C++:** a call in a template that depends on no parameter binds where the template is defined, to
  the declarations before it.
- **kpp:** it sees every declaration of the name, as all of kpp's lookup does.
- **Why:** order matters nowhere else in kpp. Converted code that relied on the earlier overload
  writes it explicitly (a cast or a qualified name).
- **See:** [Two-phase lookup of a template's non-dependent calls][dlookup].

```cpp
int helper(double) { return 1; }
template<class T> int call(T) { return helper(1); }
int helper(int) { return 2; }
// call(0) is 2; in C++ it is 1
```

### Libraries are qualified by their name (built)

- **C++:** a library chooses a namespace, or none, and users can write `using namespace`.
- **kpp:** a library's names are `NAME::x` by default, whatever its sources say, and it may declare
  itself unscoped, as the standard library is. `using namespace zlib;` and `namespace z = zlib;` of a
  library are errors. Namespaces written in code work as in C++.
- **Why:** adding a library never changes or breaks existing code, and `zlib::close` says what it is.
- **See:** [design 16][d16]; spec `kpp/using_namespace_of_a_library_is_error`.

### The standard library is the library `std` (built)

- **C++:** `std` is a namespace; `using namespace std;` is allowed, and a program may not add to it, apart from
  specializations.
- **kpp:** `std` is a scoped library, so `using namespace std;` is an error, as for every library. Its names are kpp's
  (`std::String`, `std::Vector`, `std::println`), and C's stay global, never `std::sqrt`. A top-level `using
  std::String;` is allowed and reaches the whole program.
- **Why:** a program's own `Map` or `Vector` stands beside the library's.
- **See:** [design 16][d16]; specs `kpp/std_scope_names`, `kpp/std_scope_using_namespace_is_error`.

### C is the only foreign language (built)

- **C++:** C++ libraries are linked, and C headers are `#include`d.
- **kpp:** `extern "C" import "header.h";` anywhere imports a C header for the whole program, its
  object-like constant macros as `const auto` constants. Function-like macros are not imported, and a
  header's inline functions are declared, not compiled. A C++ library needs a thin C wrapper or a port.
  Only `extern "C"` names link externally. Attributes may stand before `extern "C"` and the one declaration
  it gives C's linkage, which C++ refuses, and are that declaration's, as before `private`; before an
  `extern "C" { ... }` block they are an error.
- **Why:** the C ABI is the one stable boundary, and no C++ ABI has to be followed (see
  [No C++ ABI](#no-c-abi-built)).
- **See:** [design 5][d5]; specs `interop/c_import_stdlib`, `interop/c_macro_casts`,
  `kpp/extern_c_after_attributes`, `kpp/attributes_before_an_extern_c_block_is_error`.

```cpp
extern "C" import "math.h";
int main() { std::println(sqrt(2.0)); return 0; }
```

## Configurations instead of macros

### `config` constants and `requires` at a file's top (built)

- **C++:** `-DNAME` and `#ifdef`.
- **kpp:** typed `config::` constants, set by `build.kpp` or `--config name=value`. A program or
  library declares its own at top level with a default: `config i32 level = 6;`. A file may start
  with `requires config::platform == Platform::Windows;`.
- **Why:** a typed value the compiler checks, listed by `kpp options`.
- **See:** [design 7][d7], [design 12][d12]; specs `kpp/config_values`, `kpp/config_default_declared`.

### `if constexpr` at every scope, its false branch unchecked (built)

- **C++:** only inside functions, and outside a template a discarded statement is still checked.
- **kpp:** also at namespace and class scope, where the condition is made of config constants, the
  enumerators they are compared with and integer literals ([design 19][d19]). In any function the
  branch a constant condition discards is not checked, so it may name what only the other
  configuration declares. It must still parse.
- **Why:** one source holds debug and release code, as a C++ program's `#ifdef DEBUG` does.
- **See:** [design 7][d7]; specs `language/discarded_branch_in_plain_function`,
  `kpp/config_debug_branch_names_debug_only_members`.

```cpp
struct Line
{
  int length = 0;
  if constexpr (config::debug) { int checks = 0; }
};
```

### The rest after an `if constexpr` that leaves is its implicit else (built)

- **C++:** only the `else` of an `if constexpr` is discarded; the statements after
  `if constexpr (c) return x;` are instantiated for every instance, so they must compile for the
  types that return early too, or be written inside an `else`.
- **kpp:** when every branch but one always leaves (`return`, `throw`, `break`, `continue`, `goto`),
  the statements after the if in its block, up to the next case label, belong to the one that does
  not, and are discarded with it. A label among them is an error.
- **Why:** an early return for the types a template does not handle, without nesting the rest in an `else`. C++ code
  means the same; kpp only accepts more.
- **See:** [design 7][d7]; specs `kpp/if_constexpr_early_exit_discards_the_rest`,
  `kpp/if_constexpr_early_exit_label_in_the_rest_is_error`.

```cpp
template<class T> std::Optional<std::String> structToCode(const T& value)
{
  if constexpr (!std::isStruct<T>)
    return {};
  std::String code; // from here on not instantiated for an i32
  for constexpr (auto m : members(T))
    code << m.name << " = " << value.[m] << "; ";
  return code;
}
```

### `when`: a declaration that exists under a condition (built)

- **C++:** `#ifdef` around a declaration; `if constexpr` opens a scope of its own.
- **kpp:** `when (condition) declaration;` in a block, a class or a namespace. When the condition holds
  it is an ordinary declaration of that scope, with that scope's lifetime; when it does not, it has
  no storage and its initializer is unchecked, and the name still hides outer names, so a use is an
  error in that build. `when` is a keyword.
- **Why:** a debug-only local or an RAII timer must live in the enclosing scope.
- **See:** [design 19][d19]; specs `kpp/when_object_lives_to_the_end_of_its_scope`,
  `kpp/when_false_name_hides_outer_names`, `kpp/when_member_exists_per_configuration`.

```cpp
when (config::timeMeasuring) TimeMeasurer timer("buildPhase");
```

### The system's version: `std::osAtLeast` (built)

- **C++:** clang's `__builtin_available(macOS 10.15, *)` (Objective-C's `@available`), a compiler built-in
  with its own syntax.
- **kpp:** a library function, `std::osAtLeast(std::MacOS(10, 15))`: true on macOS of that version or
  later and on every other system. The same check at run time on a Mac; the constant `true` elsewhere.
- **Why:** it needs no syntax of its own. clang's warning for a use without the check is not there.
- **See:** [stdlib/osversion.md](stdlib/osversion.md); spec `library/os_at_least`.

### `assert`, `conditional` and `CallerLocation` (built)

- **C++:** macros: `assert`, logging macros that vanish, `__FILE__` and `__LINE__`, or
  `std::source_location`.
- **kpp:** `assert(e);` and `release_assert(e);` are statements, and take a message as Text pieces after the
  condition, made only when it fails (`assert(n > 0, "n = ", n);`). A `conditional(constant)` function's calls compile
  to nothing when it is false, arguments unevaluated. `std::CallerLocation here = caller` as a parameter is filled at
  the call site, and `caller.line()` (`file_name()`, `column()`, `function_name()`) in a default argument is the call
  site's, what clang's `__builtin_LINE()` defaults convert to. Of a part's constructor that an implicit constructor
  calls it is the place that makes or copies the object around the part, where `std::source_location` gives the class's.
- **Why:** these are the macros no function can replace.
- **See:** [design 7][d7]; specs `kpp/asserts_and_config`, `kpp/assert_message_pieces`.

```cpp
conditional(config::debug) void trace(std::Text text);
trace("cost ", expensive());   // nothing is evaluated in a release build
```

### `_` is a name you can repeat (built)

- **C++:** every local needs its own name (C++26 adds this).
- **kpp:** `_` may be declared any number of times in a scope, each an unnamed local that lives to the
  end of the scope.
- **Why:** it replaces macros that made a unique name for a scope guard.
- **See:** [design 7][d7]; spec `kpp/underscore_locals`.

### `[[noinline]]` and `[[forceinline]]` (built)

- **C++:** each compiler's own spelling (`__forceinline`, `__declspec(noinline)`, `[[gnu::always_inline]]`),
  usually behind a macro.
- **kpp:** the attributes `[[noinline]]` and `[[forceinline]]` on a function, the same on every target.
  `[[vectorcall]]`, `[[optimize]]` and `[[no_sanitize]]` are accepted and do nothing yet.
- **See:** [design 7][d7], item 8; spec `kpp/attributes_inline`.

### The build's number and commit are constants (built)

- **C++:** a header a script writes before the build, or `-D` definitions.
- **kpp:** a program whose `build.kpp` asks for them (its executable's `buildInfo()`) has `buildInfo::number`,
  `buildInfo::revision` and the texts it names (`buildInfo::version` from a file) as constants: kpp reads git
  itself, and no script runs before a build.
- **See:** [build.md](build.md), "Build information".

## Grammar

kpp parses every file before it knows any name, so where C++ asks whether a name is a type, kpp
decides by syntax alone, and the resolver rejects what does not fit. These rules hold in kpp's own
sources; the converter's C++ input keeps C++'s reading.

### `a * b;` is a declaration (built)

- **C++:** a product or a declaration, depending on what `a` is.
- **kpp:** always a declaration of `b`; with `a` a variable it is an error. So are `a & b;`, `a && b;`
  and `a ^ b;`.
- **Why:** parsing needs no name lookup, and a dropped product is useless anyway.
- **See:** [design 22][d22]; specs `language/statement_type_star_name_is_declaration`,
  `language/statement_variable_star_name_is_error`.

### `T(x);` is an expression (built)

- **C++:** declares a variable `x` of type `T`.
- **kpp:** a temporary `T` made from `x`. Parentheses in a declarator only group, so `int (x);` is
  the expression `int(x)`.
- **Why:** the same, and it is what the line looks like.
- **See:** [design 22][d22]; spec `language/functional_cast_statement_is_expression`.

### A parameter `T(U)` whose U is a type is an error (built)

- **C++:** `void f(It(hint))` declares a parameter `It hint` where `hint` names no type, and an unnamed parameter of
  the function type `It(hint)` where it names one.
- **kpp:** a parameter's name in parentheses is its name, as in C++ where it names no type; where it names one (a
  class, an alias, an enumeration, a template's type parameter, a number type) it is an error. A parameter of a
  function type is written `It (*)(Hint)`.
- **Why:** parsing needs no name lookup, so the parser reads the name, and the reading C++ would take instead is
  refused rather than changed.
- **See:** [design 22][d22]; specs `language/parameter_name_in_parentheses`,
  `language/parameter_name_in_parentheses_that_names_a_type_is_error`.

### `A::f(*p) = x;` is a declaration (built)

- **C++:** a call of `A::f` assigned through the reference it returns, or a declaration of `p`, depending on
  what `A::f` is.
- **kpp:** after a qualified or a template name, a parenthesised declarator followed by `=`, `[` or `(` declares
  `p`; with `A::f` a function it is an error. The call is written `(A::f(*p)) = x;`, as the converter writes
  C++'s.
- **Why:** parsing needs no name lookup, and a declarator such as `std::Array<i32, 3> (*rows)[2]` reads that way.
- **See:** [design 22][d22]; spec `language/parenthesised_declarator_after_a_function_name_is_error`.

### `row(*p)[0] = v;` is a call after a plain name (built)

- **C++:** a declaration of `p` when `row` is a type (`uint (*tris)[3] = nullptr;`), a call indexed and assigned
  when it is a function.
- **kpp:** after a name of one part, a parenthesised declarator followed by `[` or `=` declares only when the name is a
  number type's (`f32 (*rows)[4] = grid;`) or a local type's; after another name it is a call. Another type's
  declarator is written after its qualified name, `::Cell (*cells)[2] = cellGrid;`, as the converter writes C++'s.
- **Why:** parsing needs no name lookup, and a name of one part may be a function's.
- **See:** [design 22][d22]; specs `language/local_pointer_and_reference_to_array`,
  `language/pointer_to_an_array_after_a_number_type_declares`.

### The most vexing parse goes by scope (built)

- **C++:** `T x();` declares a function, anywhere.
- **kpp:** in a body `T x(...)` is always a variable, `T x();` too (value-initialized); a body declares
  no function. At namespace and class scope `T f(...)` is always a function, so a variable there is
  written with `=` or `{}`: `int x(3);` at namespace scope is an error.
  The converter refuses C++ that C++ itself reads as a function there and kpp as an object
  (`Guard guard(Lock(mutex));`, a function with a parameter `Lock mutex`), where it would make an object
  the C++ program never made.
- **Why:** one rule per scope instead of a guess from the parentheses.
- **See:** [design 22][d22]; specs `language/most_vexing_parse_by_scope`,
  `language/namespace_scope_parentheses_declare_a_function`.

```cpp
Widget global{1, 2};   // namespace scope: braces or =
int main()
{
  Widget local();      // a variable
  return 0;
}
```

### A type's name declares a function only with `extern` (built)

- **C++:** `using Unary = i32(i32); Unary twice;` declares the function `twice`, a member function or a friend too.
- **kpp:** `Unary twice;` is an object, and there is none of a function's type: an error. With `extern`,
  `extern "C" Unary abs;`, it declares a function of C.
- **Why:** kpp has no forward declarations: a function that kpp code calls has its body where it is declared.
- **See:** [design 3][d3]; specs `language/a_type_that_cannot_be_is_error`,
  `language/a_function_declared_by_the_name_of_its_type`.

### No chained comparisons (built)

- **C++:** `a < b < c` is `(a < b) < c`.
- **kpp:** a relational operator with a relational operand, or an equality operator with an equality
  operand, is an error without parentheses. `a < b == c < d` stays as in C++.
- **Why:** it almost never means what it says, and `a < b > c` looks like a template-id.
- **See:** [design 22][d22]; spec `language/chained_comparison_is_error`.

### `a < b >> c` needs parentheses (built)

- **C++:** the comparison of `a` with `b >> c`, unless `a` is a template.
- **kpp:** an error naming both readings: `x < (y >> 2)` or `x<y> > 2`. `>>` still closes nested
  template arguments, as in `std::Vector<std::Vector<int>>`.
- **Why:** without knowing what `a` is, either reading is a guess.
- **See:** [design 22][d22]; spec `language/less_than_then_shift_needs_parentheses`.

### `(T)(x)` before `.`, `->`, `[`, `(`, `++` or `--` is an error (built)

- **C++:** with `T` a type's name, `(T)(x).m`, `(T)(x)->m`, `(T)(x)[i]`, `(T)(x)(y)` and `(T)(x)++` cast
  the whole postfix expression: `(T)((x).m)`.
- **kpp:** an error that asks for `T(x)` or `(T)((x)...)`, also after casts one after another,
  `(Box)(Count)(item).kind`. Without a postfix operator `(T)(x)` is the cast `T(x)`; casts one after
  another, `(u64)(u32)(x)`, and a cast to a type written with a keyword, a `*` or a number type's name
  (`(i32)(box).value`, `(Box)(i32)(item).kind`) read as in C++.
- **Why:** without name lookup the parser cannot tell `(T)` from a parenthesised function, so it would read a call
  that the postfix applies to: `(Counter)(count)++` would increment a copy, silently.
- **See:** [design 22][d22]; specs `language/parenthesised_type_before_a_postfix_expression_is_error`,
  `language/chained_casts_of_parenthesised_type_names`,
  `language/casts_one_after_another_before_a_postfix_expression`,
  `language/casts_one_after_another_before_a_postfix_expression_is_error`.

### Template arguments by the token after `>` (built)

- **C++:** `name<` opens template arguments when `name` is a template.
- **kpp:** in an expression, as in C#, by the token after the matching `>`: `f(a<b, c>(d))` calls the
  template `a`, and `f(a < b, c > d)` passes two comparisons. An argument that can only be a type
  decides it whatever follows.
- **Why:** no name lookup, and the two errors above remove the cases where this could misread silently.
- **See:** [design 22][d22]; spec `language/template_arguments_by_the_token_after`.

### `typename` and `template` are not needed (built)

- **C++:** required before a dependent type or member template.
- **kpp:** the compiler knows what a dependent name is. Writing them is accepted. A requirement for a type keeps its
  `typename`, which asks something else: a type meets `requires { typename T::Own; }`, a value `requires { T::Own; }`.
- **Why:** they are noise that exists for C++'s parser.
- **See:** [design 3][d3]; the [readme](../readme.md#less-boilerplate).

```cpp
template<typename Container>
Container::value_type first(const Container& container) { return container[0]; }
```

### C's ellipsis has a comma before it (built)

- **C++:** `int f(int...)` is `int f(int, ...)`: the `...` after a type that names no pack is C's ellipsis, in a
  function's type and a lambda's parameters too.
- **kpp:** it is an error: a `...` after a type expands a pack, and the message names the way to write C's ellipsis,
  `i32 f(i32, ...)`.
- **Why:** a `...` that expands nothing is a mistake everywhere else, and in a template nothing tells the two apart but
  whether a name is a pack's.
- **See:** [design 3][d3]; spec `templates/an_expansion_that_names_no_parameter_pack_is_error`.

## Types and literals

### The number types are `u8` to `u64`, `i8` to `i64`, `f32`, `f64` (built)

- **C++:** `int`, `long` and friends, with `uint32_t` from a header.
- **kpp:** built-in names, each one of C++'s types under another name (`i32` is `int`, `i64` is
  `long long`), so overloads and layouts are C++'s. `usize` is `u64`. `int`, `long`, `size_t` and the
  like keep C++'s meanings for C interop and are deprecated elsewhere: `--c-type-warnings` warns at
  each, off by default so far. Like C++'s `int`, the names are built in: only a data member, a member
  function or an enumerator may take one (`typedef uint8_t u8;` or a local `i16` is an error, which the
  converter drops or renames), and a bare name of one is kpp's type in every file.
- **Why:** each name says its size and whether it is signed, where C's do not (`long` is 32 bits on Windows and 64 on
  Linux).
- **See:** [design 13][d13]; specs `language/kpp_number_names_are_types_to_the_parser`,
  `language/c_type_names_outside_extern_c_warn`, `language/integer_types_are_distinct`,
  `language/kpp_number_name_declared_is_error`, `language/kpp_number_name_as_a_member_or_enumerator`.

### A character literal holds at most four characters (built)

- **C++:** `'abcde'` is conditionally supported; clang and g++ warn and keep the last four.
- **kpp:** two to four characters are an `int` as there (`'ABCD'`, the first the highest byte). More is
  an error.
- **Why:** an int cannot hold them; dropping characters would be a silent wrong answer.
- **See:** [design 11][d11]; spec `language/multicharacter_literals`.

### The literal 0 is no pointer (built)

- **C++:** `0` and `NULL` are null pointer constants.
- **kpp:** only `nullptr`. An integer 0 becoming a pointer or member pointer is an error at the 0.
  Among overloads C++ finds alike, one that would take the 0 as a pointer is no candidate, so
  `take(0)` with `take(u64)` and `take(const char*)` is `take(u64)`, where C++ finds it ambiguous.
  Imported C keeps C's rule.
- **Why:** a null pointer is written `nullptr`, which says what it is, and no overload takes a 0 as a pointer by
  surprise.
- **See:** [The core language][dv0]; specs `language/zero_literal_as_pointer_is_error`,
  `language/literal_zero_never_chooses_a_pointer_overload`.

### A string literal does no pointer arithmetic with `+` (built)

- **C++:** `"abc" + 1` is a pointer into the literal.
- **kpp:** an error. `"x = " + value` is text when the other side is a String or StringView, and C text plus C text
  (string literals, char arrays, char pointers: `"names." + kind.str()`) is a new String, where C++ adds no two
  pointers; any other pointer plus a pointer is an error, as in C++; `&"abc"[n]` is the pointer.
- **Why:** a reader expects text, and the program gets the wrong address silently.
- **See:** [design 14][d14]; spec `language/string_literal_plus_integer_is_error`.

### The library's literal suffixes need no using-directive (built)

- **C++:** `"text"sv` and `"text"s` call the standard library's `operator""sv` and `operator""s`, found only after
  `using namespace std::literals;` (or one of its inline namespaces).
- **kpp:** they are a `std::StringView` and a `std::String` (`L"text"s` a `std::WString`) in every file, with no
  using-directive, which kpp has none of for a library; C++'s of these namespaces, where converted code keeps it,
  brings nothing in. Any other suffix that does not start with `_` is an error, as in C++, and a program's literal
  operators keep the `_` (`operator""_km`).
- **Why:** a library has no per-file imports (design 16), and converted code keeps C++'s `"text"sv`.
- **See:** [design 4][d4]; specs `language/string_literal_sv_suffix_is_a_string_view`,
  `language/string_literal_s_suffix_is_a_string`, `language/string_literal_unknown_suffix_is_error`.

### `T^` is `std::UniquePtr<T>` (built)

- **C++:** `std::unique_ptr<T>`.
- **kpp:** `T^` is sugar for the library's class, one type with it. `^` is a declarator beside `*`, `&`
  and `&&` where what follows cannot start an operand; `x ^ 3` stays exclusive or. Errors, hover and
  the debugger print it back as `T^`. `const T^` is a unique pointer to a const T, as `const T*` is a pointer
  to one, and a range for's `const T^&` over `T^` elements refers to the element itself, where C++'s
  `std::unique_ptr<const T>&` binds no `std::unique_ptr<T>`.
- **Why:** `std::Vector<Item^>` reads better, and a library class keeps every library pointer first-class.
- **See:** [design 20][d20]; specs `language/unique_pointer_caret`,
  `language/unique_pointer_caret_printed_in_errors`,
  `library/range_for_over_const_vector_of_unique_pointers`.

### `long double` is `double`, and `char` is always signed (built)

- **C++:** both follow the target: 80-bit `long double` on x86-64 Linux, unsigned `char` on Linux arm64.
- **kpp:** `long double` is `double` on every target; a C function that uses a different `long double` (imported, or
  declared `extern "C"` in kpp with no kpp body) is an error where it is used, as an imported C struct that stores one
  is where its size is needed (`max_align_t` of clang's headers off Windows), and the library's `strtold` is
  `strtod`'s value. `char` is signed on every target, Linux arm64 too. `kpp --convert` of a build whose `char` is
  unsigned (`-funsigned-char`, Linux arm64: its predefines define `__CHAR_UNSIGNED__`) warns at each place where a
  `char` of 128 to 255 gives another result (an index, a widening, a comparison by size, a division, a shift right) or a
  floating value becomes one, to be written `unsigned char` (`u8`) there by hand; `--char-sign-warnings` says the same of
  kpp code. What a C++ file declares for both types (two specializations, overloads or conversion operators) the
  conversion writes once, the one for `double`.
- **Why:** kpp's meaning does not change with the target.
- **See:** [Targets and hosts][dtargets]; specs `interop/c_long_double_function_off_windows_is_error`,
  `interop/c_long_double_function_declared_in_kpp_off_windows_is_error`, `library/strtold_on_every_target`,
  `language/char_sign_warnings_mode`, `language/char_sign_warnings_of_a_floating_value`,
  `kpp/char_sign_warnings_of_a_check`.

### `void` is a value (built)

- **C++:** `void` has no values: no parameter has type void (a lone `(void)` means none), and a void expression
  is no argument.
- **kpp:** `void()` is the one void value. A function may take a parameter of type void beside others
  (`Out& operator<<(Out&, void)`), and a void expression is passed to it (`out << f()` for a `void f()`); a lone
  `(void)` still means no parameters. A function's type has such a parameter too: `i32(i32, T)` with T = void is a
  type, where C++ makes none. A typed union's alternative of type void reads as the void value (`out << u[a]`), so code
  over every alternative needs no `if constexpr` for those without data.
- **Why:** generic code over a typed union's alternatives handles those without data as it handles the rest.
- **See:** [design 8.5][d8]; specs `kpp/void_value`, `kpp/typed_union_void_alternative`.

### Undecided number types (undecided)

- **`float` and `double`:** deprecated like `int`, or plain synonyms of `f32` and `f64`. Both are accepted.
- **`char`:** proposed to stay as the UTF-8 code unit, with no warning; the alternative is a `c8`.
- **`u128` and `i128`:** proposed, not built. `f16` is proposed for later.
- **`--c-type-warnings`:** on by default once the converter and the library have moved; whether it ever becomes an
  error is not decided.
- **See:** [design 13][d13].

## Classes

### `struct` is a public value type (built)

- **C++:** `struct` and `class` differ only in default access.
- **kpp:** a struct's members and bases are all public, it has no virtual functions, and it cannot derive from a
  polymorphic class: each is an error, "make it a class". Constructors, a destructor, methods, operators and friends
  are fine. `class` is as in C++, access checked. `std::isStruct<T>` tells the two apart in a template, so generic
  code can read a struct's members by inspection (`for constexpr (auto m : members(T))`) and leave a class to its own
  code; C++ has no such trait.
- **Why:** the keyword tells the reader something, and most structs of C++ code already fit.
- **See:** [struct and class][dstruct]; specs `classes/struct_private_member_is_error`,
  `classes/struct_virtual_function_is_error`, `classes/struct_base_not_public_is_error`,
  `classes/struct_deriving_from_polymorphic_class_is_error`, `kpp/is_struct_trait`.

### No virtual bases (built)

- **C++:** `class B : public virtual A`.
- **kpp:** an error. A base reached along two paths is two subobjects, as for a non-virtual base in C++.
- **Why:** deliberately left out.
- **See:** [design 9][d9]; spec `classes/virtual_base_is_not_supported`.

### `[*this]` is refused (built)

- **C++:** a lambda captures a copy of the object.
- **kpp:** an error. A copy of the object is an explicit init-capture, `[copy = this]`, used as `copy.x`; `[&this]`
  captures it by reference, and `[this]` is the error "write `&this`, not `this`". `[=]` never captures the object.
- **Why:** a silent copy of the object would be a trap, so a copy is written out.
- **See:** [design 6][d6]; spec `language/lambda_capture_of_this_by_copy_is_error`.

### Returning a local is guaranteed to build it in place (built)

- **C++:** the compiler may elide the copy (NRVO), and the class must stay copyable or movable.
- **kpp:** when every `return` returns the same local of the result's class (or closure), it is built in the
  caller's result: no copy or move, in debug and release alike, and the class needs neither. Otherwise a return
  moves, as C++'s. `--return-copy-warnings` names the returns that copy or move.
- **Why:** what a return costs must not depend on the optimizer.
- **See:** [design 23][d23]; specs `language/named_return_elided`,
  `language/named_return_of_non_movable_type`.

```cpp
struct Pinned { Pinned() {} Pinned(const Pinned&) = delete; Pinned(Pinned&&) = delete; };
Pinned make() { Pinned p; return p; }   // compiles: an error in C++
```

### Placement new (built)

- **C++:** the place is a `void*`, so a const pointer needs a cast. Replacing a const object is undefined.
  Since C++20 old names reach the new object, with exceptions, and `std::launder` covers the rest.
- **kpp:** a place that visibly names an object declared const is a compile error. Over an object with
  const or reference members the replacement is transparent, without exceptions, and there is no
  `launder`. Any object pointer is a place, a const one too.
- **Why:** a const object may be folded or read-only, and the generator never assumes members unchanged.
- **See:** [design 21][d21]; specs `language/placement_new_over_const_object_is_error`,
  `language/placement_new_replaces_transparently`.

### An `operator delete` whose requires clause does not hold is none (built)

- **C++:** [expr.delete] 10 chooses among a class's usual ones by their parameters alone, so two that their requires
  clauses tell apart are ambiguous (clang).
- **kpp:** `delete` calls the one whose clause its class's arguments meet, as every other call does.
- **Why:** the clause says for which arguments the function is there.
- **See:** spec `classes/operator_delete_is_chosen_by_its_requires_clause`.

### Required `override` (built)

- **C++:** `override` is optional.
- **kpp:** every function that overrides a virtual one says so, `override` or `final`, but a destructor
  (below), checked in each instance of a class template whose base is its parameter. One that overrides in some
  instances alone says in which, `override(condition)`, as `noexcept(condition)` does: where the constant is false it
  is a new virtual function if it says `virtual`, else a plain one, and a condition that tells otherwise than the
  function does is an error.
- **Status:** an error ([design 23b](design.md)).
- **Why:** a change in a base cannot silently unhook an override.
- **See:** [design 6][d6]; the [readme](../readme.md#safer-by-default); specs
  `classes/override_with_a_condition_is_asked_for_each_instance`,
  `classes/override_with_a_condition_that_tells_otherwise_is_error`.

```cpp
template<typename T>
class List : public T
{
public:
  virtual i32 collect() const override(std::isBaseOf<Collector, T>) { return 2; }   // overrides where T has a collect
};
```

### `super` names the first base (built)

- **C++:** no such name; code writes `using super = Base;` in each class (MSVC has `__super`), and a class
  without it inherits its base's, which names the grandparent.
- **kpp:** every class with a base has the member alias `super`, its first listed base. Nothing may declare
  `super`; another base is named by its own name.
- **Status:** built ([design 23f](design.md)); the converter drops a C++ class's `using super = FirstBase;`.
- **Why:** one line less in every derived class, and `super` never silently skips a level.
- **See:** specs `kpp/super_names_the_first_base`, `kpp/super_without_a_base_is_error`, `kpp/super_declared_is_error`.

### A polymorphic class's destructor is virtual (built)

- **C++:** a destructor is virtual only when declared so, its own or a base's; `delete` through a base
  whose destructor is not virtual is undefined behaviour.
- **kpp:** a class with a virtual function, its own or a base's, always has a virtual destructor, written or not.
  `virtual ~X()` is allowed and redundant, and so is `~X() override` over a base whose destructor is virtual by the
  rule. Such a destructor is trivial when it does nothing (implicit, every base and member trivially destructible), so
  `std::isTriviallyDestructible<Shape>` answers as C++ does. A derived class's destructor that may throw needs the base's to say `noexcept(false)`, as C++
  requires of a virtual one.
- **Status:** built ([design 23b](design.md)). A destructor virtual by the rule takes its vtable slot after the
  class's own virtual functions when it is implicit, where it is declared otherwise.
- **`[[foreign_vtable]]`:** a class whose vtable an outside ABI fixes (a COM interface) says so, inherited:
  it gets no destructor in its vtable, and `delete` through a pointer to it is an error.
- **Why:** deleting through a base always runs the right destructor.
- **See:** specs `classes/polymorphic_class_destructor_is_virtual`,
  `classes/polymorphic_class_destructor_that_does_nothing_is_trivial`, `interop/c_object_with_a_foreign_vtable_keeps_its_slots`.

### Required `this.` and `This` (built)

- **C++:** a member is named bare; a class names itself by its name and arguments.
- **kpp:** an instance's member is written `this.x`, so adding a local or a global never changes an existing line.
  `This` is a type keyword for the class around the code, the current instance of a class template (`This` for
  `Vector<T>`), in the class's own base clause too (CRTP: `class Widget : public Counter<This>`), and inside an enum's
  methods the enum (`This::North`), in an enumerator's value the class around the enum; a static is `This::count` or
  `Train::count`, never `this.count`; nested types and enumerators stay bare. `This` is built, and reserved in kpp
  code (not in imported C, where it stays a name): C++ that names something `This` must rename it. A bare name is a
  local, a parameter or a global, never a member: `void setX(i32 x) { this.x = x; }`. The member a member initializer
  names stays bare (`: speed(speed)`), as do `using` declarations and declared types. All kpp code follows it, the
  stdlib and libraries too; imported headers are exempt. A member function is called `this.update()`, a static one
  `This::create()`.
- **Status:** built, the only meaning: in every kpp file, the stdlib's too; `--this-pointer` gives a program's own
  files C++'s meaning for `--this-warnings`, which lists each bare member with its fix ([design 23c](design.md)).
- **See:** [design 6][d6]; the [readme](../readme.md#safer-by-default).

### `this` is a reference (built)

- **C++:** `this` is a pointer.
- **kpp:** `this` is a reference everywhere: `this.x` is the member access and `this->x` the class's `operator->`;
  `return this;` where C++ writes `return *this;`, and `*this` is the class's `operator*`, an error when it has none;
  `&this` is the pointer (`foo(&this)`, `delete &this`); `this == other` compares the objects; `[&this]` captures it
  by reference and `[copy = this]` copies it, while `[this]` and `[*this]` are errors, and `[=]` never captures it;
  `this` is never null, so `if (this)` is an error. In an enum's methods it is the value.
- **Status:** built, the only meaning, in every kpp file, the standard library's too; C++ read by the converter and C
  headers keep C++'s pointer. `--this-pointer` gives a program's own files the pointer back, for
  `--this-reference-warnings`, which lists each use that changes ([design 23d](design.md)). Specs
  `language/this_is_a_reference`, `this_is_a_reference_through_bases_and_constants`,
  `this_reference_old_forms_is_error`, `this_reference_capture_of_this_is_error` and
  `this_reference_old_form_in_a_requires_expression_is_error`.
- **Why:** one meaning of `this` in every place, and `*this` gone from the code.
- **See:** [design 6][d6]; the [readme](../readme.md#safer-by-default).

### Explicit by default (built)

- **C++:** a constructor or conversion operator converts implicitly unless marked `explicit`.
- **kpp:** it converts implicitly only when marked `implicit`, and `explicit` is gone: plain `explicit` is an error,
  and `explicit(cond)` is written `implicit(cond)`. A function argument's braces name their type: `draw(Color{1, 0,
  0})`, not `draw({1, 0, 0})`, a template parameter's too once the call decided it (`std::exchange(handle, Handle{})`,
  where C++ takes `{}` as the default `U = T`), unless the parameter is an InitializerList (`std::max({a, b, c})`) or
  they are a container's list, which its InitializerList constructor marked `implicit` takes (`fill({1, 2, 3})` of a
  `const std::Vector<i32>&`: every std container's is marked); nested braces never need one. In `return {x, y};`,
  `Color c = {1, 0, 0};` and the call of a lambda, a pointer to a function or an object's `operator()`, whose braces
  name no type, a list of two or more values takes any constructor, and `{a}` needs `implicit`, inside a list too. A
  default constructor is never a conversion; `if (x)` takes an unmarked `operator bool`, a `switch` a marked
  conversion; `Box b = 5;` deduces from marked constructors only.
- **Status:** built, with every rule's error. An unmarked constructor converts only in the C++ that `--convert` reads.
- **Why:** an implicit conversion should be something the author asked for, and a keyword that does nothing goes.
- **See:** [design 6][d6] and its "Explicit by default" entry; specs `kpp/implicit_constructors`,
  `kpp/implicit_condition`, `kpp/explicit_by_default` and its `_is_error` ones,
  `kpp/explicit_by_default_braced_argument_of_a_container_names_no_type`.

```cpp
struct Celsius { implicit Celsius(double degrees); };
```

### A class keeps its implicit default constructor beside its other constructors (built)

- **C++:** declaring any constructor drops the implicit default constructor ([class.default.ctor] 1), so a
  class that adds `T(int)` writes `T() = default;` back to keep `T x;` working.
- **kpp:** other constructors leave it. It is gone only when the class declares its own `T()` (or one whose parameters
  all have defaults, or one whose requires clause does not hold for an instance, which then has none, as in C++) or
  deletes it with `T() = delete;`, and, as in C++, when a part cannot be default-initialized (a
  reference or const scalar member without an initializer, a member or base without one). `std::isConstructible<T>`
  and the other traits answer by it (`std::isTrivial<T>` and `std::isPod<T>` too, so a class with only other
  constructors is trivial where C++ has it not). Where a class has none, `T x;` and `new T` are the checker's error
  naming why. A kpp enum with constructors keeps its implicit default the same way, which makes the zero value.
  `--convert` writes `T() = delete;` in a C++ class that declares constructors and no default one, so converted code
  keeps C++'s answers.
- **Why:** a `T() = default;` written back only to keep `T x;` working is noise, as with the union enum class's
  creators below; nothing is dropped, nothing is written back.
- **See:** [design 29][d29]; specs `classes/implicit_default_constructor_beside_others`,
  `language/default_initialized_variable_without_default_constructor_is_error`.

```cpp
struct View
{
  int surface;
  int zoom = 3;

  View(int surface) : surface(surface) {}
};
View v;               // surface 0, zoom 3: the implicit constructor, which C++ would have dropped
struct Handle
{
  int id;

  Handle() = delete;  // must be built from a value
  Handle(int id) : id(id) {}
};
```

### A struct keeps its member-wise construction beside its constructors (built)

- **C++:** declaring any constructor makes a class no aggregate ([dcl.init.aggr] 1), so a struct that adds a
  loading constructor writes the member-wise one back by hand.
- **kpp:** a struct's members take values in order (`S(a, b)`, `S{a, b}`, `return {a, b};`, `new S(a, b)`), a value
  for each, wherever no constructor it declares takes them; designated names (`S{.b = x}`) may leave members out. A
  declared constructor that takes them is chosen first, a deleted one turns the member-wise construction off for its
  arguments, and `std::isConstructible` answers by both. A class keeps C++'s rule.
- **Why:** a constructor written only to store its parameters says nothing; a struct is a public value type, so
  nothing it hides is bypassed.
- **See:** [design 30][d30]; specs `classes/struct_memberwise_construction_beside_constructors`,
  `classes/struct_memberwise_construction_errors_is_error`.

```cpp
struct OpenTrainsGuiData
{
  TrainsGuiParameters trainsGuiParameters;
  PlaySound playSound;

  OpenTrainsGuiData(Deserialiser& input) { input >> this.trainsGuiParameters >> this.playSound; }
};
OpenTrainsGuiData data(parameters, playSound); // member-wise: C++ needs a constructor written for it
```

### A struct has an implicit `==` (built)

- **C++:** a class compares only by an `operator==` it declares, written or `= default`.
- **kpp:** a struct that declares none compares its bases and members in order, as a defaulted `==` would, unless one
  of them is a pointer, a reference, an owning pointer (`T^`), an anonymous union or of a type with no `==`: then
  comparing it is an error naming the member. A struct that declares or inherits an `==`, or converts implicitly,
  keeps what it had. No `<=>` is implicit.
- **Why:** most `==` written for a struct only repeat the default; a pointer or reference member would compare
  addresses where a reader may expect the objects, so such a struct gets none.
- **See:** [design 31][d31]; specs `kpp/struct_implicit_equality`, `kpp/struct_implicit_equality_excluded_is_error`.

```cpp
struct Pos { i32 x; i32 y; };
bool same = Pos{1, 2} == Pos{1, 2}; // true: C++ needs `bool operator==(const Pos&) const = default;`
```

### Arguments matched by type (built)

- **C++:** arguments go by position, so a default in the middle cannot be skipped, and options in any order need a
  constructor template folding over overloads, one instance per combination of argument types.
- **kpp:** a call no candidate takes by position is tried by type: the parameters without a default take the first
  arguments, and each argument after them goes to the one defaulted parameter of its type (exact, else the one it
  converts to); the rest take their defaults. Two parameters an argument fits alike, a parameter given twice and two
  candidates taking it so are errors. A struct's member-wise construction goes by type too, and so do arguments
  forwarded through a pack (`std::makeUnique<T>(...)`, a creator). Every call C++ accepts keeps its meaning;
  `std::isConstructible` and requirements answer by it too.
- **Why:** options in any order with no constructor template, whose instances multiply with the combinations of
  argument types.
- **See:** [design 32][d32]; specs `language/arguments_matched_by_type`,
  `language/arguments_matched_by_type_memberwise`, `language/arguments_matched_by_type_errors_is_error`.

```cpp
Build(MapPosition position, Direction direction = Direction::North, BuildMode mode = BuildMode::Normal);
Build b(position, BuildMode::Forced); // direction takes its default: C++ has no such call
```

### Explicit types (built)

- **C++:** `using Index = uint16_t;` is the same type as every other alias of `uint16_t`, so two kinds of index mix
  silently; a distinct one needs a wrapper class template, an instance and operator functions per type.
- **kpp:** `using ItemStackIndex = explicit u16;` is a type of its own with u16's representation: made from a number
  and turned back into one only by a cast, arithmetic and comparisons with its own type only, overloaded and deduced
  as its own type. Two `explicit u16` aliases are two types. `explicit bool` has False and True, is a condition's bool
  and is made of a pointer too, as bool is. `class SurfaceIndex : explicit u32 { ... };` is one with members
  (constructors, methods, conversion operators, member operators), its value the u32 itself, which C++ cannot derive a
  class from.
- **Why:** two kinds of index that must not mix, and a named bool, without a template: a wrapper template costs an
  instance and an operator call per use in a debug build, the built-in a declaration.
- **See:** [design 33][d33]; specs `kpp/explicit_type`, `kpp/explicit_type_overloads`, `kpp/explicit_bool`,
  `kpp/explicit_bool_of_a_pointer`, `kpp/explicit_type_conversions_need_a_cast`,
  `kpp/explicit_type_is_made_of_a_number_alone_is_error`, `kpp/explicit_type_in_braces_keeps_its_value`,
  `kpp/explicit_type_class`, `kpp/explicit_type_class_errors_is_error`.

```cpp
using ItemStackIndex = explicit u16;
using InventoryIndex = explicit u16;
ItemStackIndex stack = ItemStackIndex(3);
InventoryIndex slot = stack; // error: a value of type ItemStackIndex does not convert to the explicit type InventoryIndex without a cast
```

### One definition for const and non-const (later, details not decided)

- **C++:** a getter is written twice, and C++23's deducing `this` helps a little.
- **kpp:** `both_const B* getB() both_const` for a getter, `class_const` for a class such as an iterator.
- **See:** [design 6][d6]; the readme's Planned.

### Named arguments (later, syntax not chosen)

- **C++:** arguments go by position, so a default in the middle cannot be skipped.
- **kpp:** passing only the defaults you change, by name.
- **See:** [design 6][d6]; the readme's Planned.

## Enums, switch and typed unions

### Enums with methods (built)

- **C++:** an enum has values only.
- **kpp:** the values go in an inner block, then methods, in which `this` is the value and the enumerators are in
  scope. It has `count`, `values`, `str()`, `enumeratorName()` and `fromStr()`, generated or hand-written, and the
  underlying type is `i32` unless written. It may declare constructors, whose default one makes each value declared
  without an initializer (`Direction() { this = None; }`; `E(x)` of one number stays the conversion), conversion
  operators and member operators (`Dir operator+(const Dir&) const`), as a class's. The constant evaluation runs them
  all. An `enum class` written as C++ writes it, without the inner block (`enum class BuildMode : u8 { Normal, Forced
  };`), is the same kpp enum: the block only makes room for members after the values. Every kpp enum has `bool
  isValid() const`, whether the value is one of the enumerators (the check after loading a value; `E(x)` stays the
  unchecked conversion), and `checkValid<X>()`, the value or a throw of X with one message ("Invalid AI::Distraction
  value: 7."). An unscoped `enum`, C's and an imported header's keep C++'s rules.
- **Why:** it replaces the hand-written tables and macros beside each enum.
- **Names:** outside the enum an enumerator is `Direction::North`, in a case label too; no bare label and no `.North`
  shorthand. Inside the enum's own methods `North`, `Direction::North` and `This::North` all name it. A bare one
  outside is an error naming the fix (spec `language/scoped_enumerator_needs_its_enum`).
- **No plain enums** (later): kpp code is to have scoped enums only: first every enum becomes `enum class`, then
  whether the keyword `class` goes is decided; imported headers keep theirs, and `[[c]] enum` (built) keeps C's rules
  for an enum written in kpp. `--plain-enum-warnings` lists the plain ones ([design 8.4](design.md)).
- **An enum indexes an array** (built): `counts[Color::Green]` on a built-in array or std::Array, with no cast,
  checked against the bound in a debug build; C++ needs `counts[size_t(Color::Green)]` for an enum class (spec
  `kpp/enum_indexes_an_array`); std::Vector too.
- **Enumeration templates** (built): `template<class Tag> enum class NamedBool : u8 { {False, True}; };`, each
  instance a type of its own; C++ allows no enum template (spec `kpp/enum_template`).
- **See:** [design 8.4][d8]; specs `kpp/enum_from_str`, `kpp/enum_constructors`,
  `kpp/enum_class_written_as_cpp_is_a_kpp_enum`; the [readme](../readme.md#less-boilerplate).

```cpp
enum class Direction : u8
{
  { North, East, South, West }
  bool isVertical() const { return this == North || this == South; }
};
```

### `switch` on such an enum is exhaustive (built)

- **C++:** a missing value is at most a warning, and an invalid one falls out of the switch.
- **kpp:** on a kpp enum (every `enum class` written in kpp, with the inner block or without it), or a typed union,
  a `switch` without `default` must name every value, and a value outside them aborts at run time. Unscoped enums
  keep C++'s rule.
- **Why:** adding a value finds every switch, and a corrupted byte stops the program where it is seen.
- **See:** [design 8.4][d8]; spec `kpp/typed_unions_switch_copy`.

### A shift count is taken modulo the width (built)

- **C++:** a shift by a negative count, or by the width of the promoted left operand or more, is undefined.
- **kpp:** the count is taken modulo the width, at run time and in a constant: `x << n` is `x << (n & 31)` for an
  int32, `x << (n & 63)` for an int64, so `1 << 33` is 2 and `INT32_MIN << INT32_MAX` is 0.
- **Why:** x86 and AArch64 shift so, and programs written for them rely on it; defined, an optimized build cannot turn
  it into something else.
- **See:** spec `language/shift_count_taken_modulo_width`.

### Running off the end of a function that returns a value stops (built)

- **C++:** undefined behavior: an exhaustive `switch` over a plain enum given a value no case names, and the
  function goes on with whatever its result holds.
- **kpp:** the end of such a function, reached, calls the assert hook (`kpp_assert_failed`) with the line and column
  of its closing brace and "control reached the end of a function that returns a value", which stops the program;
  a lambda's too. `main` returns 0, as in C++.
- **Why:** a corrupted value stops the program where it is seen, as a kpp enum's `switch` does, never a silent zero.
- **See:** spec `language/end_of_value_function_reached_stops`.

### No implicit fallthrough (built)

- **C++:** a `case` runs into the next without `break`.
- **kpp:** each label begins a group of statements of its own, which ends with an implicit `break`: an
  empty one does nothing (`case A: case B: x();` runs `x()` for B alone). Falling through, and a body
  two labels share, is `fallthrough;` as a group's last statement (`case A: fallthrough; case B: x();`).
  A `break;` that ends a group, `[[fallthrough]];` and a label nested in another statement are errors,
  and each group is a scope of its own.
- **Status:** built (`--no-implicit-fallthrough` is accepted and does nothing). A switch in an imported C header, and
  the C++ the converter reads, keep C's meaning.
- **Why:** falling through by accident is a bug class; a keyword that does nothing goes.
- **See:** [design 6][d6] and its "No implicit fallthrough" entry; specs
  `language/switch_case_ends_written`, `interop/c_header_inline_switch_keeps_c_fallthrough`,
  `kpp/no_implicit_fallthrough` and its `_errors_is_error`, `_labels_side_by_side_are_two_cases`,
  `_shares_a_body_by_fallthrough`.

### `case A, B, C:` (built)

- **C++:** one value per `case`; a body several values share is labels side by side, `case A: case B:`.
- **kpp:** `case A, B, C:` is one label of several values, its statements theirs, as in Go and C# (labels
  side by side are cases of their own). C++'s `case` takes a conditional-expression, so the comma is no
  comma operator. A value two labels
  share, or one label lists twice, is an error, as in C++. So is a value that the type switched on has not (`case 300:`
  of a `u8`), whose case C++ accepts and never takes. `case A ... B:`, the range of GCC, clang and C2y, is one label of
  every value from A to B.
- **Why:** with no implicit fallthrough, labels side by side do not share a body; one label of a list says it where a
  `fallthrough;` after each label would.
- **See:** [design 6][d6]'s "No implicit fallthrough" entry; specs `kpp/case_label_list`,
  `kpp/case_label_list_under_no_implicit_fallthrough`, `kpp/case_label_list_duplicates_is_error`,
  `language/case_ranges`, `language/case_values_and_ranges_the_switch_cannot_take_are_errors`.

### Typed unions (built)

- **C++:** `std::variant`, a template read through `std::get` and `std::visit`.
- **kpp:** `union enum` is an enum whose values each carry a type: built from a value, read with `p[Name]` (a
  release_assert on another tag), switched on exhaustively. Several tags may share a type. A value sets the one
  alternative of its own type (a function's: its pointer's), where `std::variant`'s converting constructor takes a
  conversion that one alternative alone accepts without narrowing: in kpp `"text"` sets no `std::String` alternative
  and an `i32` no `i64` one. Inside `p[...]` a lone name that is one of p's alternatives names it before any other
  lookup (a class or another enum's enumerator of that name does not take it; a variable of that name is an error),
  and the subscript takes only a tag of p's own, never an integer. Comparison, assignment and the valueless state are
  `std::variant`'s, except that `p = p` leaves p as it is, that an alternative with no `operator=` for the value (a
  const one, one of a class with a const member) is destroyed and built anew, where `std::variant` has no assignment,
  and that `p[Name] = x` makes an alternative of another type's x as `Item item = x;` does, by a constructor marked
  `implicit` alone. `std::variant`'s `emplace` is the union's destructor and placement new from a tag.
- **Why:** a tag whose values each carry data of their own type is a common shape, written here without templates.
- **See:** [design 8.5][d8]; specs `kpp/typed_unions_switch_copy`, `kpp/typed_union_comparisons`,
  `kpp/typed_union_subscript_names_its_alternative_first`, `kpp/typed_union_const_alternative_is_built_anew`,
  `kpp/typed_union_alternative_is_made_by_a_constructor_marked_implicit`.

```cpp
union enum Property : u8
{
  { {Integer, int}, {Double, double}, {Text, std::String} }
};
Property p = 5;
p[Property::Text] = std::String("hello");
```

### A union enum class makes its creators, and your own of one signature replaces just that one (built)

- **C++:** the compiler's special members follow all-or-nothing rules: declaring any constructor drops
  the implicit default constructor, and declaring a copy or move operation drops others, so a class that
  adds one constructor writes the others back with `= default`.
- **kpp:** a `union enum class U` makes a static creator per alternative, `U::Name(args...)`, which builds
  that alternative from its value or its constructor's arguments (`InputAction::CloseGui(data)`,
  `InputAction::OpenGui()` for a void one). A member you declare replaces only the creator of its own
  signature (`Name()` for a void alternative, a function of one parameter pack for one with a value); any
  other member of that name is an overload beside it, and the rest are made as before. Nothing is dropped,
  nothing is written back.
- **Why:** declaring one creator must not drop the others, as declaring a constructor drops C++'s generated ones, so a
  union writes only the creators that differ.
- **See:** [design 8.5][d8]; specs `kpp/typed_union_creators`, `kpp/typed_union_creator_declared_by_the_union`.

```cpp
union enum class Action : u8
{
  { {Move, int}, {Stop, void} }

  // Beside the creator Move(int): both exist.
  static Action Move(int left, int right) { return Action::Move(left - right); }
};
Action a = Action::Move(3), b = Action::Move(10, 4), c = Action::Stop();
```

### An alternative may be an anonymous struct written in place (built)

- **C++:** a `std::variant`'s alternatives are named types; a payload used by one alternative alone is
  still a struct of its own, with its constructors and its save and load written beside it.
- **kpp:** `{Close, struct { Browsing browsing; Sound sound = Sound::Off; }}` declares the payload where it is used.
  The struct has no name to write (`const auto& data = u[U::Tag::Close]`), and messages and the debugger show it as
  `U::Close`. It holds data members alone, one per declaration. A union enum class's creator takes them as parameters,
  in order, and the members whose initializers end the list may be left out: `U::Close(Browsing::Yes)`; `U::Close()`
  builds it default-constructed. Built from a tag, it takes a value for every member, as any struct's member-wise
  construction does.
- **Why:** a payload type used only as one alternative's type is written where it is used, completely encapsulated,
  with no name to make up.
- **See:** [design 8.5][d8]; specs `kpp/typed_union_anonymous_struct_alternative`,
  `kpp/typed_union_anonymous_struct_alternative_errors`.

```cpp
union enum class Action : u8
{
  { {Close, struct { Browsing browsing; Sound sound = Sound::Off; }}, {Stop, void} }
};
Action a = Action::Close(Browsing::Yes), b = Action::Close(Browsing::No, Sound::On);
```

### `u[]`: a statement once per alternative (built)

- **C++:** `std::visit` with a generic lambda: a `return` leaves the lambda, not the function, and an
  alternative the call does not fit is an error inside the template's instance.
- **kpp:** `u[]` repeats the statement it is in once per alternative of the typed union u, in a switch on
  its tag: `this[].save(output);`, `return this[].getPrototype();` (each converted to the function's
  type), `describe(this[])` (the overload of each). u is evaluated once. In an expression statement, a
  return, the initializer of a variable of a written type, or an if's or while's condition. A statement
  some alternatives do not fit is one error naming them: "not all of UpgradeID's alternatives have the
  member save: Fluid (FluidID) has none; Entity (EntityID) and Item (ItemID) have it".
- **Why:** a switch that repeats `case Entity: this[Entity].save(output); case Item: this[Item].save(output);` is
  easily copied wrong, reading `this[Item]` in the Entity case.
- **See:** [design 8.5][d8]; specs `kpp/typed_union_every_alternative`,
  `kpp/typed_union_every_alternative_missing_member_is_error`.

```cpp
union enum class UpgradeID : u8
{
  { {Entity, EntityID}, {Item, ItemID} }
  void save(Serialiser& output) const { output << this.tag(); this[].save(output); }
};
```

### A typed union's own members, constructors and storage (built)

- **C++:** a `std::variant` holds its alternatives and nothing else: data that every alternative shares goes in
  a class around it, and an alternative too large to keep in place is a `unique_ptr` by hand.
- **kpp:** a typed union may declare data members after its alternatives (`bool reloadController = false;`),
  built by their initializers and copied, moved and destroyed with the alternative held; a union that has
  them declares its own `==`, since the built-in comparison would leave them out. It may declare
  constructors (the first alternative is built before the body, which may set another: `this[Item] = ...`);
  its copy and move constructors, assignments and destructor are the compiler's, and declaring one is an
  error. `union enum Action : u16 inline(112)` keeps an alternative of at most 112 bytes in the union and a
  larger one on the heap, read as any other (`u[Big]` is the value). `union enum class alignas(8) U` is
  aligned as a struct written so.
- **Why:** data that every alternative shares belongs with them, and a few large alternatives need not make every
  value large: without `inline` everything is in the object, and `inline` sets the limit.
- **See:** [design 8.5][d8]; specs `kpp/typed_union_data_members`,
  `kpp/typed_union_data_members_compared_is_error`, `kpp/typed_union_own_constructor`,
  `kpp/typed_union_own_copy_constructor_is_error`, `kpp/typed_union_inline_boxes_larger_alternatives`,
  `kpp/typed_union_alignas`.

## Expressions

### Falling off the end of a function that returns a value (built)

- **C++:** undefined behavior; compilers warn (-Wreturn-type), and the caller gets whatever is left.
- **kpp:** a compile error, as in C# and Java: every path of a function returning a value ends in a
  return, a throw, a call of a `[[noreturn]]` function, an endless loop, or a switch that names every
  enumerator of its enum or has a default. A `[[noreturn]]` function that returns or reaches its end is an
  error too. main's end returns 0, as in C++.
- **See:** [design 7][d7], item 8; specs `language/end_of_a_value_returning_function_is_error`,
  `language/noreturn_ends_a_path`, `language/noreturn_function_that_returns_is_error`.

### Unused names are errors (built)

- **C++:** compilers warn, where asked (-Wunused-variable, -Wunused-parameter, -Wunused-but-set-variable,
  -Wunused-lambda-capture, clang's -Wunused-private-field).
- **kpp:** a local nothing uses, a local only ever assigned, a parameter nothing uses and a lambda capture nothing
  uses are compile errors; `(void)x;` or `[[maybe_unused]]` keeps one, and the unnamed `_` needs neither. Not a
  parameter of an empty body, a virtual function, an override or main, nor a class object whose making or ending does
  something (a guard). `tools/unused/fix.py` marks what a compile reports. A private data member nothing names but its
  own initializers is an error too.
- **See:** [design 7][d7], item 8; specs `kpp/unused_names_are_errors`, `kpp/unused_names_kept_or_exempt`,
  `kpp/unused_private_fields_are_errors`, `kpp/unused_private_fields_kept_or_exempt`.

### A local without an initializer is zero, and reading it first is an error (built)

- **C++:** a local of a scalar type declared without an initializer has an indeterminate value; reading
  it is undefined, and compilers warn (-Wuninitialized, -Wsometimes-uninitialized).
- **kpp:** kpp zeroes it, and the zero is the rule. A read the compiler can prove comes before anything is assigned to
  it, on every path from its declaration, is a compile error: `int x; return x + 1;`. Write `int x = 0;` when the zero
  is meant. A read that only some paths reach unassigned (`if (c) x = 1; return x;`) is not an error and reads the
  zero. Class objects and arrays are not judged.
- **See:** [design 7][d7], item 8; specs `language/read_before_assignment_is_error`,
  `language/read_before_assignment_only_where_certain`.

### Reading a local in its own initializer, or a member before its initializer, is an error (built)

- **C++:** undefined behavior; compilers warn (-Wuninitialized).
- **kpp:** a compile error: `int x = x + 1;`, and a constructor's initializer reading a member of a scalar type
  that is initialized later (members are initialized in their declaration order, after the bases). Taking its
  address is no read.
- **See:** [design 7][d7], item 8; specs `language/local_read_in_its_own_initializer_is_error`,
  `language/member_read_before_its_initialization_is_error`.

### Returning a reference to a local or a temporary, and sizeof of an array parameter, are errors (built)

- **C++:** undefined behavior (the reference dangles), and a pointer's size; compilers warn
  (-Wreturn-stack-address, -Wsizeof-array-argument).
- **kpp:** compile errors: a reference or pointer to a local, a parameter taken by value or a temporary (a call's
  result by value, what a conversion makes), or to a part of one, returned, and sizeof of a parameter declared as
  an array.
- **See:** [design 7][d7], item 8; specs `language/reference_to_a_local_returned_is_error`,
  `language/reference_to_a_part_of_a_local_returned_is_error`, `language/reference_to_a_temporary_returned_is_error`,
  `language/sizeof_of_an_array_parameter_is_error`.

### A constant division by zero or index outside an array is an error (built)

- **C++:** undefined behavior; MSVC refuses `x / 0` and clang warns (-Wdivision-by-zero, -Warray-bounds).
- **kpp:** a compile error where it runs: an integer `/`, `%`, `/=` or `%=` whose divisor is a constant 0,
  and a constant index outside a built-in array (`a[3]` of 3 elements, `a[-1]`; `&a[3]` is the pointer past
  the end). A branch a constant decides away is not judged (`if (shards != 0) h % shards`). A shift by more
  than the width is not an error: kpp takes the count modulo the width.
- **See:** [design 7][d7], item 8; specs `language/constant_division_by_zero_is_error`,
  `language/constant_index_outside_an_array_is_error`, `language/constant_mistakes_only_where_they_run`.

### A lambda is no bool (built)

- **C++:** a lambda without captures converts to a pointer to its function, and that to a bool, which is always true:
  `bool done = [] { return false; };` compiles.
- **kpp:** an error: such a lambda converts to a pointer to its function, and to nothing else.
- **See:** [The core language][dv0]; spec `language/lambda_given_where_a_bool_is_wanted_is_error`.

### A cast to a reference that reads what is not there is an error (built)

- **C++:** `(const T&)x`, where no static_cast makes it, names x's own bytes as a T ([expr.cast] 4), whatever x is:
  `(const i32&)kind` of an enumeration of one byte reads four, `(const Color&)number` takes a number's bytes for a Color
  whose constructor from a number is explicit.
- **kpp:** an error where the scalar read is larger than x, where a bool is read of what is no bool, and where the class
  has a constructor for x that is not marked `implicit`. A cast to the type itself (`Color(number)`) makes one of the
  value, a reinterpret_cast names the bytes.
- **See:** [What a reference binds][dbinds]; spec
  `language/cast_in_parentheses_to_a_reference_whose_bytes_cannot_be_meant_is_error`.

### Likely slips are errors (built)

- **C++:** compilers warn, some by default: a function's name as a condition (-Wpointer-bool-conversion), a
  dangling `else` (-Wdangling-else), `return std::move(local)` (-Wpessimizing-move), `if (x = f())`
  (-Wparentheses), `if (x);` (-Wempty-body), a switch on an enum leaving enumerators out (-Wswitch), an
  integer division stored in a `double` (clang-tidy).
- **kpp:** each is a compile error where it runs. `if ((x = f()))` says the assignment is meant, `{}` an empty body,
  `default:` the enumerators left out, `double(a / b)` the truncation.
- **See:** [design 7][d7], item 8; specs `language/function_name_as_a_condition_is_error`,
  `language/else_indented_as_an_outer_if_is_error`, `language/return_std_move_of_a_local_is_error`,
  `kpp/slip_checks_are_errors`, `kpp/slips_that_are_not`.

### `?->` and `?:` (built)

- **C++:** neither (`?:` is a GNU extension).
- **kpp:** `a?->b?->foo()` calls `foo` only when `a` and `a->b` are set: the rest of the postfix chain is skipped as
  one piece, its arguments not evaluated. When it is skipped, a pointer result (raw, or a class with `operator->` and
  a bool conversion: UniquePtr, `T^`, SharedPtr) is null and a bool result false; any other result makes the
  expression `std::Optional<T>`: `i32 s = t?->engine->power;` is an error, `i32 s = t?->engine->power ?: -1;` works,
  as `?:` on an Optional gives its value or the right side. As a statement, its value unused (`a?->f();`), it builds
  no Optional and copies nothing: `f` runs when `a` is set. `a ?: b` is `a ? a : b` with `a` evaluated once.
- **See:** design 23a; specs `language/safe_navigation_gives_an_optional`,
  `language/safe_navigation_statement_copies_nothing`, `language/elvis`.

### Three-way comparison has one result type (built)

- **C++:** `<=>` gives `strong_ordering`, `weak_ordering` or `partial_ordering`.
- **kpp:** `strong_ordering` is the one type, and the other two names are the same type. An unordered
  result, a NaN's, compares false with 0 every way, as in C++. The name that a defaulted `operator<=>` is declared
  with still says what two parts with only `==` and `<` are that are neither equal nor less than each other:
  unordered for `std::partial_ordering`, greater for the others, as in C++.
- **See:** [design 4][d4]; spec `expressions/three_way_comparison_with_nan_is_unordered`.

### `!=` is always `!(a == b)` (built)

- **C++:** a class may declare its own `operator!=`, which can do anything; since C++20 a class with only
  `==` gets `a != b` as `!(a == b)`.
- **kpp:** declaring an `operator!=` that returns bool is an error, a member or a free function, written, defaulted or
  a template: `a != b` is always `!(a == b)`, which kpp already does for a class with only `==`. An `operator!=`
  returning another type stays allowed: a SIMD mask or an expression object, where `!(a == b)` does not apply.
- **Why:** a written `!=` returning bool can only repeat `==` or disagree with it by mistake (a field added to one and
  not the other); no use for a different answer is known. The error stops people and machines from writing it by
  habit.
- **Status:** an error ("operator!= returning bool is not declared in kpp: write only ==; a != b is !(a == b)"); the
  converter drops a C++ class's. Declaring a `!=` also turns off C++20's reversed `==` candidates, so dropping one can
  change which `==` a call picks in rare cases.
- **See:** [design 4][d4]; spec `kpp/operator_not_equal_returning_bool_is_error`.

### `std::move` of a const object is a warning (built)

- **C++:** `std::move(x)` of a const `x` compiles silently: the result is a const rvalue, which the copy
  constructor takes, so `x` is copied. Only a linter says so (clang-tidy's performance-move-const-arg).
- **kpp:** the same meaning, and a warning at the call. Not in a template's instance, whose argument may be
  what made the object const, and not for `std::forward` or `std::asConst`.
- **Why:** the code says move and does a copy.
- **See:** spec `kpp/move_of_a_const_object_is_a_warning`.

### A range-for finds the `begin` and `end` its code sees (built)

- **C++:** over a class without both as members, `begin(range)` and `end(range)` are looked up in the namespaces of the
  range's type alone.
- **kpp:** there first; where they have none that takes the range, those that a call written in the loop's code finds:
  its file's `private` pair, or its own namespace's.
- **Why:** a program adds no function to a library's namespace, so this is how it makes a library's class a range.
- **See:** [The core language][dv0]; specs
  `language/range_for_free_begin_and_end_found_through_the_range`,
  `kpp/range_for_calls_the_private_begin_and_end_its_code_sees`.

### A range-for's list takes pointers that convert to its first one's type (built)

- **C++:** `for (const Schedule* s : {&constant, &object})` is an error where `constant` is const and `object` is not:
  the list's type is deduced from elements of one type.
- **kpp:** the list's type is its first element's, and a pointer that converts to it without a cast is taken. An element
  of any other type is an error, as in C++: `{1, 2.5}`, `{text, label}`.
- **Why:** a pointer loses nothing by such a conversion, and the loop's variable names the type meant.
- **See:** [The core language][dv0]; specs `language/range_for_over_a_list_takes_pointers_that_convert_to_its_first`,
  `language/range_for_over_a_list_refers_to_const_elements_is_error`.

## Templates and compile time

### Any function can run at compile time (built)

- **C++:** only `constexpr` and `consteval` functions.
- **kpp:** any function with a body, `constexpr` optional. Signed overflow at compile time is an
  error, as in C++. Floating point at compile time is the host's IEEE `+`, `-`, `*`, `/` and `sqrt`,
  and nothing else of the C math library.
- **Why:** one interpreter runs ordinary code, so templates need not be a computation language.
- **See:** [Compile-time evaluation][dconst]; spec `language/consteval_signed_overflow`.

```cpp
int twice(int x) { return x * 2; }
static_assert(twice(4) == 8);
```

### SFINAE works, kpp code writes `requires` (built)

- **C++:** a candidate whose substitution fails is dropped, and `enable_if` and `void_t` lean on it.
- **kpp:** the same, kept for C++ compatibility: imported C++ libraries rely on it. kpp's own code
  constrains with `requires`; `std::EnableIf` and `std::VoidT` stay in the library for imported or unconverted
  code.
- **Why:** imported C++ libraries rely on SFINAE; `requires` states the condition that SFINAE hides in a type.
- **See:** [design 3][d3].

### Instantiation depth is 64 (built)

- **C++:** implementations allow about 1024 nested instantiations, counted less strictly.
- **kpp:** more than 64 instantiations in a chain is an error naming the last two.
- **Why:** templates as computation are dropped, and a runaway template gets slower with each step.
- **See:** [design 3][d3].

### A function's explicit instantiation asks for nothing (built)

- **C++:** `template int twice<double>(double);` makes the instance in its source file for the others to link with, and
  is checked as a use of it is.
- **kpp:** each instance is made once for the program, where it is used, so the line has no effect, and its names are
  not looked up. One of a class template's instance or of a static data member builds those members at startup, as in
  C++.
- **Why:** there are no other source files to make the instance for.
- **See:** [design 3][d3]; specs `templates/explicit_instantiation_declares_nothing`,
  `templates/explicit_instantiation_builds_nested_classes_and_single_members`.

### Constants nest 1024 deep, counted with nothing made before (built)

- **C++:** about 1024 nested instantiations, counted as the compiler meets them: an instantiation
  already made costs nothing, so `Sum<1100>::value` compiles after `Sum<25>`, `Sum<50>`, ... were
  used, and not alone (clang 19).
- **kpp:** constants whose values need each other nest at most 1024 deep (the one asked included)
  and calls 512, counted as if
  nothing had been evaluated before: a cached value keeps how deep its own computation went.
  `Sum<1100>::value` is no constant wherever it is asked. Declarations' types, specialisations,
  layouts and traits nested in one another count as levels, at most 4096: a member alias naming
  its class's next instance's (`using T = W<typename S<N - 1>::T>;`) compiles 4000 deep, where clang
  stops at 1024 nested instantiations; past 4096 it is an error saying so.
- **Why:** kpp's declarations have no order and its threads take work in no fixed one: counting
  what happened to be made first would make an answer depend on which thread asked first.
- **See:** [compile-time evaluation][dconst].

### A base clause does not depend on its own class (built)

- **C++:** a class is not complete in its own base clause: `struct Own : Num<(HasValue<Own> ? 2 : 1)>` takes Own for a
  class without members. Where the complete class would give another answer, the program is ill-formed, and no compiler
  has to say so: the clause's answer is everyone's, or the clause is told what somebody was who asked before.
- **kpp:** the clause finds the members that the class itself declares, as the order of declarations does not matter,
  and no others: a question about its bases is answered as of a class without any, and asked again once they are known.
  Where they change the answer, the clause is an error at the class: "the base clause of Own depends on Own itself: a
  class is not complete in its own base clause". So is one that asks for the size of its class, and one that asks
  another class whose own clause asks this one.
- **Why:** kpp's declarations have no order, so no asker is the first one, and a base must not depend on which thread
  asked.
- **See:** [instantiations][dinst]; specs `templates/base_clause_that_depends_on_its_own_class_is_error`,
  `templates/its_own_base_clause_finds_a_class_without_bases`, `templates/what_a_base_clause_asks_of_its_own_class`.

### A class template's name with its namespace is its instance in its own code (built)

- **C++:** in a class template's code its name alone is the injected class name, the instance whose code it is;
  written with a namespace (`::Wrapper::Variant`) it names the template, which needs its arguments there.
- **kpp:** in the template's own code (its members, its nested classes, their lambdas) the name written with its
  namespace is the instance too. Elsewhere a class template's name without its arguments before `::` is an error,
  as in C++, but in a class derived from one of its classes, where the name alone is that class.
- **Why:** kpp's converter writes the alternatives of a `std::visit` it lowers with their full names
  (`::Wrapper::Variant::First`), also in a class template; the instance is the only class that name can mean there.
- **See:** specs `templates/class_template_name_alone_before_colons_in_its_own_code`,
  `templates/class_template_named_without_arguments_before_colons_is_error`.

### A template template parameter takes a class template of fewer parameters (built)

- **C++:** `template<template<typename, typename> typename S, typename V, typename A> class Helper { S<V, A> storage; };`
  takes no class template of one parameter ([temp.arg.template] 3).
- **kpp:** it does, and `S<V, A>` with S a `Store<T>` is `Store<V>`, the class of the arguments that the template
  takes. A partial specialization and a pattern (`const S<V, A>&`) match as in C++, and a function template that asks
  for as many parameters as the template has is chosen before one that asks for more.
- **Why:** code converted from C++ names the standard containers with their allocator, which the library's have not.
- **See:** spec `templates/template_template_parameter_of_more_parameters_than_its_template`.

### A pack of parameters in parentheses needs no name (built)

- **C++:** `void call(void (*... callbacks)(Ts));` declares a pack of pointers to functions, but the grammar has no such
  declarator without its name ([dcl.name] 1). clang takes `void (*...)(Ts)`, g++ does not.
- **kpp:** `void (*...)(Ts)`, `const Ts (&...)[2]` and `i32 (Held<Ts>::*...)()` are packs as with a name, among the
  parameters of a function, of a function type and of a template.
- **Why:** a parameter that nothing uses is left without a name, and a function type's parameters have none.
- **See:** specs `templates/pack_of_parameters_without_a_name_is_a_pack`,
  `language/pack_declared_by_what_is_no_parameter_is_error`.

### `std::isInstanceOf<T, Template>` asks whether T is an instance of a class template (built)

- **C++:** no trait (std::is_specialization_of is a proposal); code asks by overloads or partial
  specializations matched by template (`void load(std::Vector<T>&)`), whose order beside an `if constexpr`
  chain is the reader's to work out.
- **kpp:** `if constexpr (std::isInstanceOf<T, std::Vector>)`, through const and a reference, an
  instance of a partial or explicit specialization counting as its primary template's; the template
  is written without arguments or is a template template parameter.
- **Why:** one `if constexpr` chain reads in its order; beside overloads, a case added to the chain can take a type
  before the overload meant for it.
- **See:** [design 9, isInstanceOf][dstruct]; spec `kpp/is_instance_of_trait`.

### `std::hasConstructor<T, Args...>` asks whether T declares a constructor taking Args (built)

- **C++:** std::is_constructible only, which also counts the implicit constructors, aggregate
  initialization and an argument's conversion operator giving a T.
- **kpp:** `std::hasConstructor<T, Args...>`: a constructor T declares (or inherits by `using`) takes
  Args; none of isConstructible's other ways, false for a type that is no class.
- **Why:** a loader that converts to any struct makes every struct constructible from it, so only this tells a struct
  with a loading constructor of its own from one to load member by member.
- **See:** [design 9, hasConstructor][dstruct]; spec `kpp/has_constructor_trait`.

### Compile-time loops and reflection (built)

- **C++:** recursion over packs, macros, or C++26's reflection.
- **kpp:** `for constexpr` over `types<A, B>`, a list of constants, `members(T)` or `alternatives(U)`, with `m.name`,
  `m.type`, `m.offset`, `m.initializer` (the member's default value alone, no object made), `m.hasInitializer`
  (whether it has a default member initializer) and `object.[m]`; `members(T)[i]` (the i-th descriptor anywhere, not
  only in a loop) and `members(T).size`; `ownMembers(T)`, T's own members without its bases', in the same forms;
  `object.[m]` reads a private or protected member too (the descriptor is the permission); `methods(T)`, the public
  member functions declared in T, with `f.name`, `f.pointer` (the pointer to it, a constant usable as a template
  argument), `f.isNoDiscard` and `f.parameterNames` (its parameters' names, for a binding's error messages), in the
  same forms; `enumerators(E)`, an enum's values (one entry per value) with `e.name` and `e.value`, in the same forms
  (C++26's `enumerators_of`); `nameof(x)`; `qualifiednameof(T)`, a type as source names it (a template's instance by
  its alias closest to the global scope, `EntityID`). C++26 has `has_default_member_initializer` but no way to read
  the value, and C++ has no portable type name. Inside functions; not built yet at namespace or class scope. In a
  switch's body a `for constexpr` writes a case per element: `case a.tag:` over `alternatives(U)`, `case e.value:`
  over `enumerators(E)`, `case T::kind:` over `types<A, B>`.
- **Why:** save, load and display are written once per class, without X-macros; methods(T) lets a binding register a
  class's functions from the functions themselves; enumerators(E) makes an enum's name strings (std::snakeName,
  std::kebabName) at compile time instead of a hand-written switch per enum.
- **See:** [design 8][d8]; specs `kpp/for_constexpr_types`, `kpp/reflection_members`, `kpp/nameof`,
  `kpp/reflection_member_initializer`, `kpp/reflection_member_index`, `kpp/reflection_methods`,
  `kpp/reflection_enumerators`, `kpp/qualifiednameof`, `kpp/qualifiednameof_alias`, `kpp/for_constexpr_switch`,
  `kpp/typed_union_switch_over_alternatives`.

```cpp
for constexpr (auto m : members(T))
  result << std::format("{}={} ", std::StringView(m.name), object.[m]);
```

### Structured bindings: two simplifications (built)

- **C++:** the hidden object is passed to `get` as an xvalue when it is no reference, and a binding's
  type comes from `std::tuple_element`.
- **kpp:** it is passed as an lvalue, and a binding's type is what `get` gives without its reference.
  The two agree whenever `get` returns the element by reference.
- **See:** [design 4][d4]; spec `language/structured_binding_tuple_protocol`.

## Exceptions

### A C function does not throw (built)

- **C++:** the language allows an `extern "C"` function to throw, and what happens depends on the
  compiler and its flags (MSVC's /EHsc assumes it does not).
- **kpp:** a C function (an imported one, or one declared `extern "C"` that no kpp body defines) throws no kpp
  exception: calls to one stay plain calls, and an exception leaving one ends the program. An `extern "C"` function
  that a kpp body defines is kpp's own and may throw, as clang's and GCC's C++ have it: its callers unwind as any
  function's do (Lua converted to kpp keeps C's names and throws its errors out of lua_error).
- **Why:** nothing on the way out of C is compiled for unwinding.
- **See:** [design 9][d9]; spec `language/extern_c_function_defined_in_kpp_throws_to_its_callers`.

### An uncaught exception reports itself (built)

- **C++:** `terminate` calls the handler alone, and the default handler says what it likes.
- **kpp:** kpp prints the type and message on stderr, then calls the handler `std::setTerminate` installed.
  The search ends the program before anything unwinds, with the throw site on the stack.
- **Why:** a crash report needs them.
- **See:** [stdlib-conformance.md](stdlib-conformance.md); spec
  `language/uncaught_exception_calls_the_terminate_handler`.

## ABI and layout

### No C++ ABI (built)

- **C++:** the platform's ABI: MSVC's or Itanium's names, vtables and exceptions.
- **kpp:** no name mangling across kpp code, since everything is one program. The vtable follows
  MSVC's and COM's order, but a virtual destructor's slot is a plain destructor, overloads keep
  declaration order, and a class argument goes as a pointer to a copy. Exceptions are kpp's own.
  `extern "C"` calls follow the C ABI exactly.
- **Why:** kpp shares objects with C alone. A COM interface can still be declared as a kpp class.
- **See:** [design 9][d9]; spec `interop/c_object_with_vtable`.

### Every empty base takes no storage, on Windows too (built)

- **C++:** MSVC gives only the first empty base none, unless the class says `__declspec(empty_bases)`.
- **kpp:** Itanium's rule on every target.
- **Why:** kpp shares classes with C alone, which has no bases.
- **See:** [design 9][d9]; spec `classes/empty_base_optimization`.

```cpp
struct E1 {}; struct E2 {};
struct T : E1, E2 { char c; };   // 1 byte; 2 with MSVC's layout
```

### A base's padding holds nothing of a derived class (built)

- **C++:** MSVC lays a derived class's members into the padding an `alignas` base adds, and Itanium into
  a non-POD base's tail padding.
- **kpp:** the derived class's own parts start after the base's whole size, on every target.
- **Why:** copying a base subobject by its size never touches the derived class's members.
- **See:** [design 9][d9].

```cpp
struct alignas(16) B16 { char x; };
struct S1 : B16 { int y; };   // 32 bytes; 16 with MSVC's layout
```

### `[[no_unique_address]]` works on every target (built)

- **C++:** MSVC ignores it, and honours `[[msvc::no_unique_address]]`, which clang and g++ ignore on the
  other targets. Itanium also places a repeated empty member inside the class.
- **kpp:** an empty member takes no storage, as an empty base. A member whose class another part of the
  class holds keeps its byte, so some classes are larger than Itanium's. Anywhere but on a non-static
  data member that is no bit field it is an error. `[[msvc::no_unique_address]]` is the same attribute,
  on every target.
- **See:** [design 9][d9]; specs `classes/no_unique_address_empty_member_takes_no_storage`,
  `classes/msvc_no_unique_address_is_no_unique_address`.

### A pointer to a member of an incomplete class (built)

- **C++:** MSVC gives it the 24-byte unknown inheritance model.
- **kpp:** every class is known, so it has its class's own size: 8 or 16 bytes.
- **See:** [design 9][d9].

### Floating point is strict IEEE (built)

- **C++:** a compiler may contract `a * b + c` into one operation.
- **kpp:** no fast-math flags and no contraction in any build: every operation rounds as written.
- **Why:** a deterministic simulation depends on it: the same operations give the same bits in every build.
- **See:** [design 2][d2].

## Text and the standard library

### A standard library of kpp's own (built)

- **C++:** the standard library, with allocator and traits parameters and snake_case names.
- **kpp:** `std::String`, `std::Vector`, `std::Map`, `std::HashMap` (std::unordered_map), `std::Optional`,
  `std::UniquePtr` and the rest, in the library `std` ([above](#the-standard-library-is-the-library-std-built)),
  with no allocator, traits or char-type template parameters. A type's name is C++'s in UpperCamelCase and a
  free function's in lowerCamelCase (`std::makeUnique`, `std::toString`); member functions keep C++'s names
  (`push_back`, `emplace_back`, `find`, `size`), and an algorithm takes iterators (`std::sort(v.begin(),
  v.end())`). Each type keeps the guarantees of the std type it replaces (invalidation, complexity, return
  values), and a faster type that breaks one has its own name (`std::FastMap`). `std::String` is UTF-8, and
  sizes are `u64`.
- **Why:** converted code relies on the guarantees.
- **See:** [design 4][d4], [design 16][d16]; [stdlib/](stdlib/).

### Printing takes arguments in sequence (built)

- **C++:** `printf` format strings, streams with `<<` and state, or `std::format`.
- **kpp:** `std::println("x = ", x)`, nothing parsed. A function takes text as a `std::Text` parameter (`void
  log(std::Text text)`, called as `log("x = ", x)`), valid during the call only, and storing one is an error.
  `std::format` exists only with a literal format, checked against its arguments at compile time; a pattern known only
  when the program runs (a translated text) is `std::formatRuntime(pattern, values...)`, in {fmt}'s grammar, checked
  when it runs. C's `printf` is there only when imported; `std::cout` and the other streams are for converted code
  ([streams][dstreams]). A bool prints as
  `true`, an enum as its name, a `u8` or `i8` as its number (a character comes only from a `char`), and a pointer only
  through `std::address(p)`, but a char pointer, which prints its C text as C++'s `<<` does (a null one stops, where
  C++'s is undefined).
- **Why:** a text that is not a literal can contain `%` or `{}`.
- **See:** [design 14][d14]; specs `language/text_parameter_takes_arguments`,
  `language/text_parameter_placement_is_error`.

### A type becomes text through `appendTo` (built)

- **C++:** `operator<<` for streams, `std::formatter` or `to_string`.
- **kpp:** `void appendTo(std::String& out) const`, one member, which `std::print`, `std::toString`, `<<`, `+`
  and `std::Text` all use. Printing a type without it is a compile error, and a free `appendTo` is an error.
- **Why:** one method writes a deep hierarchy in one buffer, and templates need no special case.
- **See:** [design 14][d14]; spec `language/append_to_on_built_in_types`.

### A set of flags is a declaration of its own: `flags` (built)

- **C++:** an enum of masks (`1 << n`) or a class of `static constexpr` integers, combined with `|` and `&`
  on the raw integer; a library type such as `std::bitset` indexed by an enum.
- **kpp:** `flags Name : u16 { A, B, C = 7 };`: the type is the set, each name the set of its bit (by position, or by
  hand), with `|`, `&`, `~`, `has`, `hasAny`, `set`, `clear`, a debugger view of a row per flag and printing as `A |
  C`; members after the flags' own block, as a kpp enum's. No integer converts to a set or back but through `fromBits`
  and `bits()`.
- **Why:** the names and the type are one thing, nobody writes `1 << n`, and the debugger and logs show names.
- **See:** [design 27][d27].

### A type says what the debugger shows through `debugValue` (built)

- **C++:** a .natvis file, GDB or LLDB Python, written apart from the type and per debugger.
- **kpp:** `T debugValue() const`, a member the language knows: the debugger shows the type as what it returns;
  `debugItems() const` lists its children (a Span or a member container), else its begin() and end() do. Its body is
  translated into each debugger's description and must be translatable (no calls but of const member functions with
  such bodies, no writes), or it is a compile error. It may name any member of its class and its bases, private ones
  too, which C++'s access rules refuse in another function: the debugger sees them all. Built for Visual Studio's
  natvis ([debugging.md][dbgv]); not built yet: LLDB's and GDB's views.
- **Why:** one description in the type's own code, checked by the compiler, for every debugger.
- **See:** [design 26][d26].

### `<<` is String's only append (built)

- **C++:** `s += 65` appends a character.
- **kpp:** `std::String` has no `+=`. `s << 65` appends the text "65", and a character comes only from a
  `char`. A `<<` chain into a String mixed with `&`, `|` or `^` without parentheses is an error.
- **Why:** `s += 65` can be read two ways.
- **See:** [design 14][d14]; spec `language/shift_chain_with_bitwise_operator_is_error`.

### A float prints its shortest exact text (built)

- **C++:** `to_string(0.1)` is `0.100000`.
- **kpp:** `std::toString(0.1)` is `0.1`, the shortest text that reads back to the same value, and `0.1 + 0.2`
  is `0.30000000000000004`. `std::fixed(x, 6)` chooses decimals.
- **Why:** by default a printed value carries all its information.
- **See:** [design 14][d14]; spec `library/to_string_shortest_round_trip`.

### Text is UTF-8 at the edges too (built)

- **C++:** on Windows `argv` and `getenv` are in the ANSI code page.
- **kpp:** `main`'s arguments and `getenv` are UTF-8 on every target.
- **See:** [Targets and hosts][dtargets]; specs `interop/main_arguments_are_utf8`, `interop/getenv_is_utf8`.

### File streams have no text mode (built)

- **C++:** on Windows a text stream writes `\n` as CRLF.
- **kpp:** every file stream is binary, and `std::getline` drops a `\r` before the newline on every platform.
- **Why:** a file holds the same bytes on every platform: kpp writes LF, and CRLF files still read as lines.
- **See:** [No text mode][dtextmode]; spec `library/file_streams_have_no_text_mode`.

### Streams are small (built)

- **C++:** iostreams with locales, stream buffers, wide streams and virtual bases.
- **kpp:** InStream, OutStream, IoStream, the file and string streams and cout, cin, cerr and clog, with C++'s state,
  formatting flags and manipulators, reading and writing as libstdc++'s do in the C locale. No locales (`imbue`), no
  stream buffers (`rdbuf()` serves `out << in.rdbuf()` alone), no wide streams: naming one does not compile. An
  IoStream (a StringStream, a FileStream) has two Ios bases, as kpp has no virtual bases, so it converts to no `Ios&`.
  `hex`, `fixed` and `scientific` are objects, both the manipulators and the text pieces `hex(x)`, `fixed(x, n)`.
- **Why:** converted code reads and writes through streams; locales and stream buffers are a large machinery few
  programs use, and kpp's own code prints with `std::println`.
- **See:** [streams][dstreams]; specs `library/out_stream_formats_integers_by_its_flags`,
  `library/in_stream_reads_numbers_as_std`.

### Library behaviour that differs by decision (built)

- **Containers allocate with malloc:** a program replacing `::operator new` sees its new-expressions only.
- **A path is wide text on every target**, converted to UTF-8 at each system call: a name's bytes that are not UTF-8
  are kept as U+DC80 to U+DCFF and given back as the same bytes, so its `wstring()` holds lone surrogates where
  libstdc++'s conversion throws ([stdlib/filesystem.md](stdlib/filesystem.md)).
- **HashMap and HashSet iterators survive growth** for dereferencing, which `unordered_map`'s need not
  (`library/hash_map_iterator_after_growth`).
- **HashMultiMap and HashMultiSet keep a key's entries in the order they were inserted**, which
  `unordered_multimap` and `unordered_multiset` leave unspecified (libstdc++ visits the newest first)
  (`library/hash_multimap_keeps_every_entry_of_a_key`).
- **A container holds at most `std::maxContainerSize`**, for every element type, where `max_size()` depends
  on it.
- **A debug build checks the containers:** `operator[]` past the end of a Vector, Array, Span, String, StringView or
  Deque, `front()`, `back()` and the pops of an empty one, and `*` of an empty Optional are assertion failures where
  C++ leaves them undefined; a release build checks none of it
  (`library/container_index_out_of_range_asserts_in_debug`).
- **Regex has one grammar, ECMAScript's:** basic, extended, awk, grep and egrep are not declared, so a program that
  names one does not compile. A pattern and a text are bytes in the C locale, its iterators are `const char*`, and
  there is no wregex, regex_traits or locale (`library/regex_grammar_other_than_ecmascript_is_error`,
  [stdlib/regex.md](stdlib/regex.md)).
- **A StringView converts implicitly to a String**, which C++'s string takes only explicitly, so a conditional of the
  two is ambiguous, an error as C++'s of any two classes converting to each other, where C++'s is the string_view:
  `crashlog ? std::StringView(path) : directory()` names the type meant
  (`expressions/conditional_of_two_classes_converting_to_each_other_is_error`). A WString and a WStringView the same.
- **A real operand of a complex operation is a real number:** `r - z` of an f64 r and a `std::Complex<f64>` z is
  (r - x) - iy, whose imaginary part is -0 where y is +0, where C++ computes (r + i0) - z and gives +0
  (`library/complex_arithmetic`, [stdlib/complex.md](stdlib/complex.md)).
- **`pow` of a complex number and an `int` multiplies:** `std::pow(z, n)` is z multiplied by itself in z's own type,
  by repeated squaring, where C++ takes both as `complex<double>` and computes exp(n log z): the last bits differ,
  `pow(z, 0)` is 1 for every z, and a `Complex<f32>`'s power is a `Complex<f32>` (`library/complex_mixed_types`).
- **Not in the library:** `<chrono>`'s calendars and time zones (`std::CivilTime` is the
  calendar). A duration is `std::Milliseconds(10)`, with no literals, and an imaginary number is
  `std::Complex<f64>(0, 2)`, with no `2.0i`. No owning_view: a view of a temporary
  container is an error (`library/view_of_a_temporary_container_is_error`).
- **See:** [stdlib-conformance.md](stdlib-conformance.md); [stdlib/common.md](stdlib/common.md).

## Tests

### Tests are in the language (built)

- **C++:** a framework and its macros.
- **kpp:** `test name { ... }`, `suite`, fixtures and `generate` are declarations, compiled only in a
  test build. `check` goes on after a failure, `require` ends the test, and both print the operands.
  `check` and `require` stay ordinary names outside test code. A class lets in a suite's helper by the suite's name,
  `friend class SuitePump::PumpAccessor;`. A friend whose name the program does not have, as that one in a build
  without tests, is nobody, where C++ refuses a qualified name of nothing.
- **Why:** a C++ test suite's macros become declarations the compiler knows, and a build without tests compiles none
  of them.
- **See:** [design 8.6 and 8.7][d8]; specs `kpp/tests_in_compiler`, `kpp/test_fixture`, `kpp/friend_class_of_a_suite`.

```cpp
test square
{
  check(square(3) == 9);
}
```

### Comparisons inside a check (built)

- **C++:** `-1 == 4294967295u` is true, and two `char*` compare addresses.
- **kpp:** a comparison that is a check's whole expression compares a signed and an unsigned integer by
  value, as `std::cmp_equal`, and `==` or `!=` between two char pointers there is a compile error.
- **Why:** a check means the values: `-1` is not `4294967295u`, and of two C strings it means their text, which `==`
  of the pointers never compares.
- **See:** [design 8.7][d8]; specs `kpp/test_check_mixed_sign`, `kpp/test_check_char_pointers_is_error`.

## Often expected, but as in C++

These look like candidates for this page and are not differences: evaluation order (C++17's),
argument-dependent lookup and hidden friends, class template argument deduction, `noexcept` as part
of a function's type, concepts and `requires`, multiple inheritance, `dynamic_cast` and `typeid`,
destruction of globals at exit, and `friend`.

Where clang and g++ disagree on a conversion, kpp follows the standard's reading, rejecting where it rejects (the
specs say which compiler's output they hold):

- `const double& r = c;` (and `f(const long&)` given such an object) of a class with `operator int&()`
  beside `operator double()`: clang binds the int& one's value, g++ and kpp take `operator double()`;
  of `operator int&()` beside `operator double() &&`, clang takes the int& one for the parameter and
  calls `long x = A{};` ambiguous, g++ and kpp call both ambiguous.
- `A x = {b};` of a class B with an explicit `operator A()` beside a constructor of A reached through
  another conversion: clang calls the explicit operator, as kpp does; g++ calls it ambiguous.
  `A x(b);` and `A x{b};` take the conversion function in both (CWG2327; spec
  `language/direct_init_takes_the_conversion_function_over_a_constructor`).
- `const double& x(D{})` and `int&& x{a}` take an explicit conversion function to the referenced type
  (a direct-initialization, [over.match.ref] 1.1, [dcl.init.list] 3.10), as clang; g++ 13 takes only
  the implicit ones (spec `language/reference_to_a_scalar_bound_through_a_conversion_function`).
- `T t(s)`, `T{s}` and `T(s)` where T has a constructor that takes s as it is (`T(const S&)`, a template) and s an
  `operator T()`: the constructor runs, as the standard has it ([over.match.ctor]) and MSVC does; clang and g++ run
  the conversion function from C++17 on (CWG2327 as they read it), the constructor before (spec
  `language/constructor_that_takes_an_object_as_it_is_runs_before_the_object_s_conversion_to_the_class`).
- `x = {s}` of a number x is `x = t` with `T t = {s}` (CWG2768): an explicit conversion function of s is not taken,
  as in g++; clang takes it.
- `Hold h = first ? Hold{Text(1)} : Hold{Text(2)};` of an aggregate with a member `const Text& text`, and
  `Hold h = (count(), Hold{Text(5)});`: the Text that the object h refers to lives as long as h ([class.temporary] 6);
  clang and g++ end it with the statement. So does the one of `Hold h(Text(5));`, which C++ ends there too
  ([class.temporary] 6.10): kpp takes an aggregate's values in parentheses as those in braces.
- Where a variable's initializer throws after a temporary was made that the variable's reference names, kpp destroys
  the temporary; clang and g++ do not.

[d2]: design.md#2-compilation-model
[d3]: design.md#3-simple-templates
[d4]: design.md#4-our-own-standard-library
[d5]: design.md#5-interop-c-only
[d6]: design.md#6-language-changes-from-the-proposal
[d7]: design.md#7-no-preprocessor-what-replaces-macros
[d8]: design.md#8-compile-time-iteration-reflection-enums-typed-unions-tests
[d9]: design.md#9-exceptions-and-rtti
[d11]: design.md#11-evaluation-order-c17s-rules
[d12]: design.md#12-the-build-description-buildkpp
[d13]: design.md#13-integer-types-and-sizes
[d14]: design.md#14-text-output-arguments-in-sequence-text-appendto-and-
[d26]: design.md#26-debugvalue-what-the-debugger-shows
[d27]: design.md#27-flags-a-set-of-named-bits
[d29]: design.md#29-the-implicit-default-constructor-stays-beside-other-constructors
[d30]: design.md#30-a-struct-keeps-its-member-wise-construction-beside-its-constructors
[d31]: design.md#31-a-struct-has-an-implicit-
[d32]: design.md#32-arguments-matched-by-type
[d33]: design.md#33-explicit-types
[dbgv]: debugging.md#debugvalue
[d15]: design.md#15-visibility-who-sees-a-name
[d16]: design.md#16-library-scopes-qualified-by-default-a-library-may-be-unscoped
[d19]: design.md#19-conditional-declarations-when-condition-declaration
[d20]: design.md#20-t-the-librarys-uniqueptrt-written-short
[d21]: design.md#21-placement-new-over-const-objects
[d22]: design.md#22-a-grammar-without-name-lookup
[d23]: design.md#23-named-return-elision-is-guaranteed
[dglobal]: design.md#one-global-scope-so-clashes-are-errors
[dstruct]: design.md#struct-and-class
[dconst]: design.md#compile-time-evaluation-one-interpreter
[dinst]: design.md#instantiations-own-their-typed-bodies
[dv0]: design.md#the-core-language
[dbinds]: design.md#what-a-reference-binds-and-how-long-a-temporary-lives
[dtargets]: design.md#targets-and-hosts
[dlookup]: design.md#two-phase-lookup-of-a-templates-non-dependent-calls
[dtextmode]: design.md#no-text-mode
[dstreams]: stdlib/streams.md
