# Debugging kpp programs

`kpp --debug-info` puts line tables into the objects and links with `/DEBUG`, so a `.pdb` lands next to the
executable (CodeView; Linux, FreeBSD and macOS get DWARF): a debugger maps every instruction to the kpp line it came
from, breakpoints go on kpp lines, and stepping walks the kpp source. A project's debug configuration has it, and so
has its release one, as line tables in a file beside the executable ([build.md](build.md), "Named configurations").

```
kpp --debug-info --exe out.exe program.kpp
```

## What is in it

- Each function and lambda is a `DISubprogram` at its declaration's line, named by its IR name (`square(int32)`,
  `Counter::add(int32)`). A lambda's closure is named by a tag and its number: in a function at file or class level,
  the function's tag and its number in the function (`inspect::__lambda_ec11f6bb_0::operator()(int32)`), elsewhere its
  file's tag and its number in the file. The file's tag is a hash of the file's path under its root (`std/...` for the
  standard library's, the root directory's name and the path under it for the program's), a function's a hash of its
  file's tag, its header's tokens and the names of the classes and namespaces it is in (a fixture test's body, `void
  __kpp_body()` in every fixture's class, by its class), so the name is the same wherever the sources are, whatever
  files come before it and whichever are left out (`--exclude`, a project's `exclude()` and each library's build.kpp),
  and a lambda added to one function renames none of another's. A file's private entities (design.md 15) carry its
  name and the same tag (`inflate.kpp@3f0c9a12::helper(int32)`).
- A test, its fixture and a generator are named as written, the suite their scope (`Machines::WiresMigrate()`, a
  fixture's body `Machines::WiresMigrate::body`, a generator's `Machines::EachSave::generate`), not by the parser's
  names for them (`__kpp_suite_Machines::__kpp_test_WiresMigrate__<hash>_<n>()`, which keep them apart from the
  program's names: readableGeneratedName, tests.cpp). The test runner's own functions (`__kppRunWhole`, the runner's
  main) are in a file the build writes beside the executable, `kpp-generated\NAME\tests.kpp` (the runner's text,
  `<tests>.kpp` inside the compiler), so a stack trace and the debugger show a file that exists.
- The destructor generated for a class that declares none (the function its vtable and a thrown object name, which
  destroys its members and bases) is named as that class's destructor, `game::Crate::~Crate()`, a function of no
  class at the class's line, where all of its code is; a profiler and a stack show it by that name. A compile server
  gives it the class's new line when an edit moves the class (spec
  kpp/server_line_added_above_a_class_moves_its_generated_destructors_debug_line).
- Function names (tests\debuginfo.ps1, debuginfo\names.kpp): an optimized build's functions, which have line tables
  alone, are each named in full, qualified and with their parameters (`game::Crate::add(int32, int32)`,
  `game::twice<double>(double)`), which is what a profiler reads. An unoptimized build's member functions are their
  classes' ("Member functions" below): CodeView names one `game::Crate::add`, without its parameters, the name by which
  the debugger finds the function a watch calls, as in a C++ program's PDB; every other function keeps its parameters.
- Every statement starts a line: its instructions are at the statement's first line. A `for`'s condition and step, a
  `while`'s and `do`'s condition and a range-`for`'s advance are at their own lines, so stepping through a loop comes
  back to its header. A `switch`'s cases are at their own statements' lines.
- A block's closing brace has a line where something happens there, as in clang's tables: the destructors of the
  block's objects, whichever way it is left (the fall through, a `return`, a `break`), and a function's end whatever
  it destroys, so a breakpoint on a function's `}` stops there and stepping into a destructor comes from the brace. A
  statement that leaves a block and has no instruction of its own (`continue;`, `return;`, `return 0;`) keeps the
  first destruction at its own line, for a breakpoint there. A `catch` block's end without objects has no line of its
  own.
- The entry block's allocas and parameter stores are at the declaration's line (the debugger stops there first, then
  on the first statement).
- A trivial callee inlined into its caller ([compile-speed.md](compile-speed.md), "Inlining trivial functions") has no
  lines of its own: its instructions are at the call's line, and stepping into it steps over it. `--no-inline` keeps
  every call, for stepping into getters.
- A template's instances whose code is the same (over types laid out alike, `std::Vector<Meters>::push_back` and
  `std::Vector<Seconds>::push_back`) are compiled once in a debug build of several modules and in a release build
  (design.md 37): the others are aliases of the one kept, whose code they share. That code is named as none of them,
  the template's name with its arguments elided and `[folded]` (`std::Vector<...>::push_back [folded]`), a function of
  no class whose type has no parameters, so a stack stopped in it names no other instance; its parameters and locals
  show the kept instance's types. A breakpoint on one of them stops in all of them, at the same lines. One whose
  address the program takes keeps its own code and its own name. `--no-fold` compiles each. Spec
  kpp/folded_code_named_as_no_instance (Windows: the names the PDB gives a stack's callers).
- Variables and types, in an unoptimized build ("Variables and types" below): every parameter and local, `this` too,
  by its kpp name and visible in its block, with its type; every class with its members, bases and vtable pointer as
  kpp lays it out, named as kpp's IR names it, in the debugger's spelling ("Names" below). An optimized build with
  `--debug-info` (build.kpp's fastdebug) keeps the line tables alone (`emissionKind: LineTablesOnly`), with an entry
  for every function, as a PDB has: DWARF's ask for it (`debugInfoForProfiling`), since LLVM otherwise leaves out a
  function that inlines nothing, which a debugger then names by its symbol (folded code: the kept instance's).
- Not covered: the startup functions of global initializers (no lines); a function's static locals (globals of the
  program, not described yet).

`tests\debuginfo.ps1` (run by run_tests.cmd) builds `tests\debuginfo\lines.kpp`, runs it and checks the lines of each
of its functions in the PDB (llvm-pdbutil) against `lines.expected`, then `tests\debuginfo\values.kpp` as one module
and as 64, and its variables and types in the PDB against `values.expected`, then `tests\debuginfo\tests.kpp` with
`--tests`, its tests' and runner's names and file. With `-Backend tpde` (run_tests' `debug info tpde`) it builds them
with `KPP_BACKEND=tpde`, TPDE's functions with the CodeView kpp writes ([compile-speed.md](compile-speed.md), "The back
end"), values.kpp as 2 modules and 64 (a build of one module is clang's), against `lines.tpde.expected` (TPDE lays out a
loop's blocks in another order and writes no code, so no line, for a `do`'s branch to its body) and
`values.tpde.expected` (a lambda's captures by value, read through a slot holding their address, have a reference to
their type); natvis.ps1 takes `-Backend tpde` too. determinism.ps1 checks that the IR with `--debug-info` does not
depend on the thread count. The spec's language/throw_from_handler_cleans_up_enclosing_scope builds with
`--debug-info`: LLVM's verifier checks a handler's cleanups only in a module with debug information.

## Names

Functions, classes and enumerations are named in the debug information as kpp's IR names them (TypeTable::toString,
qualified: `game::Entity`, `Vector<int32>`, `sum(Vector<int32>&)`), but spelled for a debugger where the IR's name
carries a mark that is there only to keep two IR names apart:
- A specialisation's instance is named by the arguments that made it: `Box<int64*>` for `Box<T*>`'s instance,
  `SharedState<void>` for the specialisation written for `void`, where the IR has `Box<int64>/spec17b61408_0` and
  `SharedState/spec64aaeb75_0` (the specialisation's number in its file). A function's parameter of such a type is
  spelled so too: `named<int64*>(const Box<int64*>&)`.
- An empty pack is nothing: `Chain<int8>` and `makeShared<RegexProgram>()`, where the IR has `Chain<int8, >` and
  `makeShared<RegexProgram, >()`. (A class's pack before another of its arguments keeps its brackets, `Inner<[],
  int32>`, which tell two instances apart.)
- An instance of a function template beside another one of its name, where both may have one of the same arguments and
  the same types of parameters (design.md 3), is named without the hash of its template's declared type that tells the
  two apart: `lists<int64>(int64, int32)`, where the IR has `lists<int64>#8c5e1f03a7d2649b(int64, int32)`.

The IR's names do not change: a debugger's name is made beside them from the same types (DebuggerSpelling,
compiler\src\TypeTable.hpp, while Emitter::debuggerClassName and debuggerFunctionName make one; a class template's
member defined out of the class takes its declaration's, Instantiation::spelled), and a type's identifier in the debug
information is its IR name's hash. A file's private name keeps its file
(`TextPieces.kpp@4d53499e::std::codePointBytes`), and a lambda its function and number
(`main::__lambda_cdeb5aa9_0::operator()()`, `SharedState<void>::get::__lambda_58b8a459_0`). A lambda in a template's
instance keeps the instance's mark (`first#7cf9d77d20fc4a3b::__lambda_71c04466_0#7cf9d77d20fc4a3b`), with no arguments
to name a partial specialisation by: one in a member of `Box<T*>` is `Box/spec9c8c3980_0::get#cb5de2f9d2df1fd0::...`.
The code that folded instances share has a name of its own (design.md 37).

## Variables and types

In a debug build (unoptimized) `--debug-info` describes the program's data too:
- **Variables**: each parameter (`this` artificial, the object pointer) and local by its kpp name, at its
  declaration's line, in the lexical block of the block statement it is declared in (a function's own body is the
  function's scope, as clang has it): the debugger shows a block's variables where its code is. What a statement
  declares in its head (`for (int i = 0; ...)`, a range-`for`'s variable, `if (int c = f())`, `while`, `switch`) is in
  a block of that statement, and a catch parameter in one of its handler, so two loops' `i` are two variables of two
  scopes. A variable's address is its alloca, or the pointer a parameter passed by address is; a reference's type is
  the reference, its slot holding the pointer. A lambda's captures are its operator's variables by their names: one by
  value is its field of the closure, one by reference that field's reference (`int&`), a captured `this` the enclosing
  class's pointer, to const in a const member function as that function's own `this`.
- **Member functions** (CodeView): a function with `this` is its class's, as clang declares one: its scope the class,
  its name without the class's, its type one whose first parameter is the object pointer (DIFlagArtificial |
  DIFlagObjectPointer). The PDB has it as a member function (LF_MFUNC_ID, LF_MFUNCTION), so Visual Studio evaluates
  `this` and `this->member` in it. A static member function and DWARF's functions stay free functions. The class's
  field list names the member functions a watch can call (`shape.area()`): one that has code, by the declaration its
  definition names; a virtual one whatever defines it, a pure one too, which the debugger calls through the object's
  vtable pointer; a static one. Not templates, constructors, destructors, operators and friends. A member function of
  a class template's instance is one of its class like any other (`values.push_back`): its definition names the
  declaration of the function as written, of which the instance is emitted from a copy (tools\vs\vsix\
  debugger-check.ps1 calls `cell.doubled()` of a `Cell<int32>`). One that nobody calls is never emitted and is not
  listed; nor is an instance's whose body is one expression, which is emitted in its callers in a debug build too
  (`Box<int32>::get() const { return this.value; }` has no definition, where a class's that is no template has one). A
  compile server's build defines a class again when an edit gives one of its member functions its first definition or
  takes its last away. An edit that stops calling a member function of an instance takes it away: the server's build
  drops a function made on demand that no text reaches any more ([compile-speed.md](compile-speed.md), "Codegen's kept
  session"; kpp/server_instance_member_function_no_longer_called).
- **Globals**: each global of the program by the name kpp's IR gives it (`game::counter`,
  `PrototypeList<EntityPrototype>::sorted`; a static data member's storage is `Class::member`), where the debugger
  reads it: the module whose text defines it (its home, in a debug build) describes it (S_GDATA32, S_GTHREAD32 for a
  thread_local one).
- **Basic types** as CodeView has them, without names of their own (`int`, `__int64`, `unsigned char`, `double`),
  each of kpp's integers a typedef of its name too: the PDB's S_UDT `int32`, `uint8`, which a natvis rule's `$T1`
  parses.
- **Pointers, references, const, arrays** (their length), function pointers with their signature. noexcept is no part
  of a function type in CodeView, so `int (*)(int)` and `int (*)(int) noexcept` are one record, as clang's; only a
  class named after them differs (`Box<int32(int32) noexcept*>`).
- **Pointers to member functions**: the function's const and volatile are the class `this` points to, its `&` and `&&`
  a bit of that pointer's record, as clang's, and a member function's own type says the same.
- **Enums** with their enumerators and underlying type. CodeView holds an enumerator's value unsigned (LLVM 19's
  writer), so a negative one of a signed enum is its bits at the enum's width (`-1` of an `i32` one: 4294967295), as
  clang-cl's are.
- **Classes** with their data members at their offsets in kpp's own layout (a bit field at its bits), each with its
  access as written (`private:` in a class's public part, and so on), their static data members (LF_STMEMBER), their
  bases at their offsets with their access, a polymorphic class's vtable pointer (CodeView's LF_VFUNCTAB), an
  anonymous struct's or union's members as the enclosing class's (as MSVC's PDBs list them: String's `heapChars`). A
  class or enum is named as kpp's IR names it, the whole spelling in the debugger's ("Names" above; qualified:
  `game::Entity`, `Vector<Vector<int32>>`, every template argument with the defaults), which identifies it too: the
  natvis rules match these names ("Values in Visual Studio" below).

Each class is defined once in the program, in its home module (the hash of its name over the modules, as a first use's
home), and declared in every other module that names it (DIFlagFwdDecl, the same identifier): lld-link merges the
modules' types into the PDB and Visual Studio resolves a declaration by the identifier. A home lists its classes in
its compile unit's retainedTypes (LLVM's CodeView writer emits a type only when something in its module names it). A
class the program only points to, never laid out, has its declaration alone.

A polymorphic object shows its dynamic type (a `Shape&` as `{Square}`, with a `[Square]` member): Visual Studio reads
it from the symbol the object's vtable pointer points at, the name MSVC gives a vtable (`??_7Square@game@@6B@`, "const
game::Square::`vftable'", and `??_7Cube@@6BShape@@@` for a secondary one), so a debug build for Windows names each
table so at its address point, as clang does: the table private in a comdat keyed by that name, an alias (Layout.cpp,
emitVtables). The linker keeps one table per class however many modules have it. A class MSVC would name otherwise has
none: one with template arguments, a local, anonymous or file-private one, one in an anonymous or inline namespace or
in a class template, and std's classes and `type_info`, whose names the C runtime's own tables have.
tests\debuginfo.ps1 checks the symbols of values.kpp's two. Not guarded: a C++ library linked in (built by MSVC or
clang) with a polymorphic class of the same qualified name as a kpp class has a table of the same symbol, in a comdat
too, and the linker keeps one of the two for both classes without a word (kind any or exactmatch alike), a wrong
answer of a debug build. A strong definition in one home module would make it the linker's error (LNK2005).

## The edit's link

For Linux, kpp itself changes a debug executable in place after an edit, its debug information too
([compile-speed.md](compile-speed.md), "The link"). Such an executable's symbols have the whole name of a file's private
functions, with a `$` for the `@` (`inflate.kpp$3f0c9a12::helper(int32)`), since a linker takes what follows an `@` for
the symbol's version and leaves it out.

For Windows, a debug build's edit relinks with link.exe's incremental link (`--incremental-link`: `/INCREMENTAL
/OPT:NOREF`), which updates the executable, its .ilk and the PDB in place. Most of such a link is the PDB's update, a
cost per function of the whole program, whatever the edit changed. An `--incremental-link` build compiles its modules
without `-ffunction-sections -fdata-sections`: its link keeps every function anyway, so a module's functions share one
section instead of one each, and the PDB's section contributions and the .ilk are smaller. tests\sections.ps1 checks
the sections and an edit loop. An unoptimized build for Linux or FreeBSD links without `--gc-sections` (lld's search
for unused sections is serial, a part of every edit's link), and so its modules have no section per function either. A
CodeView function's name keeps its parameter list, so a stack tells overloads apart (but for the code that folded
instances share, design.md 37).

## Visual Studio and WinDbg

Visual Studio: open the solution `kpp --generate-visual-studio-files` writes ([build.md](build.md), "Project files for
an IDE") and press F5, or `devenv /DebugExe out.exe`. A breakpoint in a `.kpp` file binds through the PDB's file
paths, which are absolute. The call stack names kpp's functions (`sum(Vector<int32>&)`, `kpp.main`, then the C
runtime's `main`); step into stops in a callee at its declaration's line (its entry block's), step over at its first
statement, and step out comes back at the call's line. WinDbg: `windbg out.exe`, `.lines` on, `bp program!kpp.main`,
`p` and `t` step by line.

## Values in Visual Studio

A build with `--debug-info` for Windows (MSVC, or windows-gnu, the bundled toolchain's default) also writes
`NAME.natvis` beside `NAME.exe` and links it into the PDB (`/NATVIS`; lld's MinGW driver takes it as
`--Xlink=/natvis:`), where Visual Studio finds it with the program: nothing to install. tests\windowsgnu.ps1 checks a
windows-gnu build's PDB. A program's own rules for its own types go in beside it: build.kpp's
`executable.natvis("FILE")` (kpp's `--natvis FILE`; [build.md](build.md), "A program's own .natvis"). It shows the
library's values as values (compiler\src\natvis.cpp):
- `String` and `StringView` as their text (a String's last byte tells a small string's length from the heap's mark,
  largeMark, taken from the library's literal);
- `Vector<*>` and `Span<*>` as their elements, `UniquePtr<*>`, `SharedPtr<*>` and `Optional<*>` as what they hold (or
  `empty`), `Pair<*>` as `(first, second)`;
- `SharedPtr<*>` and `WeakPtr<*>` with their use count (`[2 strong]`; a SharedPtr's `[weak count]` too, the control
  block's weak count less the one the owners hold), a WeakPtr as `expired` once its object is gone;
- `Deque<*>` as its elements, element i in block (start + i) / blockSize() of its map. The rule computes blockSize()
  from `sizeof(**map)`, so it is checked against Deque::blockShift's text: a changed blockShift leaves the rule out with
  a warning;
- `HashMap<*>` and `HashSet<*>` as their entries: one rule per HashTable instance the program has, which casts the
  slots to its entry type by name;
- `List<T>` and `ForwardList<T>` as their elements, `Map<*>`, `Set<*>`, `MultiMap<*>` and `MultiSet<*>` as their
  entries in order (the RbTree, as a tree); one rule per instance of List, ForwardList and RbTree, which casts its
  links to its node type (ListNode<T>, ForwardNode<T>, RbNode<E>) by name;
- a typed union (`union enum`) as its active alternative, `Integer 12`: one rule per class (and per instance of one in
  a template) by its tag `__tag`, valued in the alternatives' order, and the alternatives' storage `__alt_<Name>`, the
  names the parser gives them and the PDB keeps. A union with a debugValue is shown by it instead, which may read an
  alternative, `this[Entity]` (its `__alt_Entity`), and `this.tag()`, in an `if` or in a switch on the tag (a switch
  on a kpp enum without a default, the body's last statement, is exhaustive: its last case the rule's last; not an
  alternative kept on the heap, inline(N), nor a void one), or `return this[].debugValue();` (design.md 8.5): a case
  per alternative, as that switch gives (the checker types its switch's statement once per alternative in a
  debugValue, and the rule reads each copy). Specs kpp/debugvalue_reads_a_union_enum_alternative,
  kpp/debugvalue_reads_every_alternative.

The type names are kpp's (TypeTable::toString, qualified: `HashTable<Pair<String, int32>, String, HashMapKey<String,
int32>, Hash<String>, EqualTo<String>, true>`), each instance's full argument list in the debugger's spelling
("Names"), made in one place: the debug information names its classes (Emitter::debuggerTypeName and
debuggerClassName, compiler\src\Codegen\DebugInfo.cpp) and hands the classes it defines with those names to the
natvis (CodegenResult::debugClasses, the classes of every module, a compile server's build too), whose per-instance
rules are of those classes by those names. Closing angle
brackets are kept apart, `RbNode<Pair<String, int32> >`, as MSVC's PDBs do: Visual Studio's expression evaluator reads
`>>` as a shift, so neither a cast to `RbNode<Pair<String, int32>>` nor a rule for a `Map<String, int32>`'s tree could
name it.

A UniquePtr with its default deleter is named as the program writes it, `Point^` (design.md 20; debuggerClassName):
the Watch, Locals and Autos windows show `Point^` as its type, and the natvis has the UniquePtr rule once more by each
such name, which `UniquePtr<*>` does not match. Visual Studio's expression evaluator reads `Point^` in an expression
as a C++/CLI handle, so a cast to it (`(Point^*)p`) is "a handle to a non-managed class is not allowed"; `p.held->x`
reads the object. (`p->x` does not evaluate with either name: the evaluator does not call UniquePtr's operator->.) A
rule reads the library's members by their names; each is checked against the library's classes as they are, and one
whose member is gone is left out with `warning: natvis: ...`. A class's rule shows its specializations' values too
(UniquePtr's for a deleter with state), so one that lacks a member the rule reads is such a warning. The per-instance
rules are sorted by name, so the file does not depend on the threads.

`tests\natvis.ps1` (run by run_tests.cmd) builds `tests\natvis\values.kpp` with `--debug-info` and checks that kpp
warned of nothing, that the .natvis is valid by Visual Studio's natvis.xsd, that the PDB holds it (its named stream
`/src/files/PATH`) and that its rules are `values.expected`. tools\vs\vsix\natvis-check.ps1 opens values.kpp in Visual
Studio and reads each local through DTE's GetExpression, which applies the natvis: a `Vector<int32>` shows `{
length=2 }` and expands to `[capacity]` and its elements, a String its text and `[length]`, a HashMap `{ count=2 }`
and its pairs, a SharedPtr `{x=0 y=6 } [2 strong]`, each with its `[Raw View]` too (not part of run_tests, which has
no Visual Studio session).

### debugValue

A type says what the debugger shows with `T debugValue() const` (design.md 26): the watch window shows the value as
what debugValue returns, and kpp writes that into the .natvis as one rule per class instance, so nothing runs in the
debuggee and a crash dump shows it too (compiler\src\natvis.cpp):

```
template<i32 Bits> class Fixed
{
  i32 value = 0;

  static constexpr i32 ValuesPerOne = 1 << Bits;
  f64 debugValue() const { return f64(this.value) * (1.0 / This::ValuesPerOne); } // 1.5
};
struct Item { std::String name; std::String debugValue() const { return this.name; } }; // gear (a text view)
struct Load
{
  bool empty = false;
  Fixed<12> weight;

  f64 debugValue() const
  {
    if (this.empty)
      return 0;
    return this.weight.debugValue() * 2; // Fixed's body, inlined on weight
  }
};
struct Buffer { i32* data; usize size; std::Span<i32> debugValue() const { return std::Span<i32>(this.data, this.size); } }; // {length=3}, [0] [1] [2]
```

- **The body**: `return EXPRESSION;`, after any number of `if (CONDITION) return EXPRESSION;` and `switch (VALUE) {
  case A: return EXPRESSION; ... default: ... }` (each a case of the rule, a DisplayString with that Condition); a
  body may end in a `[[noreturn]]` call instead (a `str()` that aborts after its switch: no case for the values it has
  none for). A switch whose body is `for constexpr (auto e : enumerators(E)) case e.value: STATEMENT` (design.md 8.3)
  is a case per enumerator, its value the constant text the statement returns for that enumerator, so std::snakeName
  and std::kebabName, and a function calling them, show their names (spec kpp/debugvalue_calls_snake_name).
- **Written with the type's own names and conversions:** `this == Force::player.id` compares a class whose `==` is
  defaulted member by member against the folded constant (`index == 1`); `return this.str();` uses the conversion the
  type has, inlined with its cases and choices: `std::toString(a, ".", b, std::StringView(this.branchVersion ? "
  (branch)" : ""))` (std::Text's pieces, a class's `operator bool`, a choice between texts as two DisplayStrings,
  natvis's expressions having no string literals), a switch of signs (`≥`, its `\xE2\x89\xA5` escapes read), a name
  read through a class's `operator const std::String&`. An expression reads the object's data members (`this.x`,
  chains of members, `->` and `*` through pointers); what reads none is folded to a constant under the instance's
  arguments (`This::ValuesPerOne`, an enumerator, `1.0 / 256`), so `Fixed<8>` shows `{(double)value * 0.00390625,g}`
  and `Fixed<12>` its own scale; arithmetic, comparisons, `!`, `~`, `?:` and casts to a number type (`f64(x)`,
  `(i32)x`, `static_cast`) stay as natvis writes them; a call of a const member function without arguments,
  non-virtual, is its body inlined on its object (one `return`, after constexpr locals, no `if`): the type's own
  conversion (`f64 debugValue() const { return this.toDouble(); }`), another type's debugValue on a member
  (`this.weight.debugValue()`). A constexpr local (`constexpr f64 PerStep = 1.0 / 4294967296.0;`) folds to its value.
- **What it returns** says how the type shows: a number, a bool, an enumeration or a pointer as that value (a
  floating one with `,g`, `1.5` and not `1.5000000000000000`); a `std::String` built with `+` as text: its string
  literals as they are, `std::toString(x)` and other values each as `{x}` by its own view (a String without quotes, an
  8-bit integer as its number), so `"{index=" + std::toString(this.index) + "}"` shows `{index=7}` and the program
  calling it gets the same text; an enumeration cast from a member (`Enum(this.value)`) as its enumerator's name; a
  class pointer as itself, expanding to the object; a `std::StringView` of a `char` array, or of a pointer and a
  length, as its characters (`{text,sb}`, `{p,[n]sb}`). A cast may name a number type, an enumeration, or a pointer or
  reference to a class, the object itself too: `static_cast<const Entity&>(this).position` reads the derived class's
  member (`(*(Entity*)this).position`); a data member that is a class as that class's view, and its expansion
  (`ExpandedItem`); a `std::Span` made of a pointer and a length (or two pointers) as `{length=N}` and its elements
  (`ArrayItems`). Any other type returned is an error.
- **Another object's debugValue in a text** (a member's: `this.first.debugValue()`) is that object by its own rule,
  `{first}`, not its text inlined, whose cases would multiply with the others' (a condition of two operands and a
  comparison). tests\natvis.ps1 checks Match, `{left} vs {right}`.
- **The code it calls is followed:** a const member function with arguments, a static or free function and a function
  template are inlined, their parameters bound to the arguments (`Registry<T>::getPointer(this)`: `handle` is the
  viewed object); `if constexpr` takes the instance's branch; an assert is a case of the rule, first: `assert failed:
  handle.index < Registry<T>::all.size()` where the code reaches it (getName calls getPrototype only for an index
  other than 0) and its condition does not hold. A view never calls the program: natvis has no calls, a crash dump has
  no process, and a call at every step for every value shown would be slow and could deadlock a stopped program.
  tests\natvis.ps1 checks Handle<Part>; tools\vs\vsix\debugger-check.ps1 sees `{1, gear}`, `{0}` and the assert's text
  in Visual Studio.
- **Values the code makes, and lambdas:** a construction (`Handle(index)`: the constructor's member initializers, the
  members' default initializers) and a function returning one with one `return` (`T::fromIndex(i)`) are a value whose
  members are their expressions; a lambda passed as an argument is inlined where it is called, a generic lambda's
  instance for the call's arguments (`applyOrAbort(type, [&]<class T>(T) { return this.getRaw<T>().getPrototype();
  })`). A pointer returned as a base class's (`const Prototype*`) is cast to it. A body whose cases end in a
  `[[noreturn]]` call (an `abort()` after a switch) shows `reaches abort()` where none of them is taken, like an
  assert's failure; a function returning characters shows `?` there. tests\natvis.ps1 checks Signal;
  debugger-check.ps1 sees `{part gear}`, `{fluid water}`, `{part }` and `reaches abort()` in Visual Studio.
- **Short rules:** a case of a choice is translated knowing its condition and that no earlier case's holds, so a
  switch on the same value inside takes the one case they pick (`X == 4` known: `case 4` alone, `case 3` left out); a
  condition says each part once and leaves out `!(X == 3)` beside `X == 4`; parentheses only where precedence needs
  them (`(double)value * 0.25`, not `(double)(value) * 0.25`).
- **A container's elements:** a class with const begin() and end() without parameters shows its elements when
  expanded, by natvis's loop made from its own code: the iterator's members that operator++ changes are variables
  (`__kpp_index`, `__kpp_current`), operator== with end() breaks the loop, operator* is the item (a ring buffer's
  through its operator[] and wrap, whose parameter it reassigns: `(CONDITION ? NEW : OLD)`), a pointer iterator steps
  by one, and an assert on the way breaks the loop where it fails. The data members come first, a row each, the bases
  as `[Base]` rows. A class kpp cannot follow (an operator* calling a non-const function, a constructor with
  statements) shows its members; KPP_NATVIS_ELEMENTS=1 lists them and why. tests\natvis.ps1 checks Ring, Shelf and
  Chain (a ring buffer, an array with a count, an intrusive list); debugger-check.ps1 sees their elements in Visual
  Studio.
- **Asserts where config::debug is false** (a release or final build) are nothing, as in the program: the rule has no
  case for them (their expressions are discarded code the checker leaves unresolved).
- **A class's static data member** is read too, a global the program writes, by its name in the debug information:
  `Registry<T>::all[this.index]->name` in Handle<Part> is `{Registry<Part>::all.items[index]->name,sb}` (an element of
  the library's Vector is its `items[i]`, of a pointer or array `[i]`). tests\natvis.ps1 checks Handle<Part>;
  tools\vs\vsix\debugger-check.ps1 sees `gear` and `{0}` in Visual Studio.
- **Any member, private ones of the bases too**, may be named in a debugValue, which no other function may: the
  debugger sees them all, and a view reads the members themselves rather than the functions that guard them, whose
  asserts a view cannot evaluate (a view reads its base's `target`, not `get()`). Specs
  kpp/debugvalue_names_private_members_of_bases, kpp/debugvalue_only_names_private_members_of_bases.
- **Anything else is a compile error** at its place, naming what it was: a call of any other function (a free
  function, a virtual or non-const one, one with arguments), an operator function, a variable, a statement other than
  those `if`s and `return`, a debugValue that is not const or takes parameters ("FILE:LINE:COLUMN: error: debugValue
  of Counted cannot be shown by the debugger: a call ..."), in every build and in the language server's check (codegen
  lists the classes laid out that have a debugValue, CodegenResult::debugValueClasses; the driver translates each), on
  every target.
- **Not built yet** (design.md 26): loops (a linked list's nodes), the standard library's own rules written as
  debugValue methods, and LLDB's and GDB's views.
- tests\natvis.ps1 checks the rules of natvis\values.kpp's Fixed<8>, Item, Load and Buffer and the errors of two
  bodies the debugger cannot compute; in Visual Studio `item` shows `gear`, `item.speed` `1.5`, `load` `1`, `buffer`
  `{length=3}` with `[0] 4`, `[1] 5`, `[2] 6`.
- **A set of flags** (`flags`, design.md 27) has its view without a debugValue: the names of the flags set, `Red |
  Blue`, a bit no flag names as its number at the end (`Red | Blue | 64`), `{}` when none is; and a row per flag's
  name, true or false (a second name of a bit too), with `[bits]`. Natvis has no loop, so the value line is a chain of
  views of the one object, a view a flag (`kpp0`, `kpp1`, ...: its name when set, ` | ` and the next view when a later
  bit is set too, `{*this,view(kpp1)}`); Visual Studio drops a display's leading spaces, so the separator goes after a
  name. A debugValue of its own replaces it. tests\natvis.ps1 checks natvis\values.kpp's Usage;
  tools\vs\vsix\debugger-check.ps1 sees `{}`, `Green`, `Red | Blue | 64` and a set of 20 flags in full in Visual
  Studio.

### debugItems

A class lists its children for the debugger with `debugItems() const`, which takes priority over its begin() and
end(): a tree whose begin() marks the node used and throws on a leaf lists its children where it is a list or a
dictionary:

```kpp
std::Span<const PropertyTree> debugItems() const
{
  if (this.getType() == Type::List || this.getType() == Type::Dictionary)
    return std::Span<const PropertyTree>(this.listValue.data(), this.listValue.size());
  return {};
}
```

Its body is debugValue's (the same translation and errors), each case under its condition (natvis tests each on its
own, so a case's says that no earlier one's holds): a `Span(pointer, length)` is its elements (ArrayItems), a member
that is a class that member's own expansion (ExpandedItem), an empty Span (`return {};`) none. The data members come
first, a row each, an anonymous union's left out (which member is live only the code knows; they stay under [Raw
View]); an assert is an error (a listing has no place to show it). A text's piece that is an enumeration shows its
enumerator's name alone (`,en`: `List`, not `List (1 '\x1')`). tests\natvis.ps1 checks Tree (a property tree's shape)
and the error of a debugItems returning a number; debugger-check.ps1 sees `{ root, List }` and its children `{ a, 4,
Leaf }`, `{ b, 5, Leaf }` in Visual Studio.

### this in the watch window

Visual Studio takes `this.x` as kpp writes it: in the watch window, a hover, the Immediate window and a breakpoint's
condition, `this.x` and `this.f()` work, and `&this` is the pointer. Formats (`this.x,x`) and assigning (`this.x = 3`)
work too. `this->x` and a bare `x` work as well.

It is two debugger engine (Concord) components in kpp-visualstudio.vsix:
- `KppFrameLanguage` gives code compiled from a .kpp file a language of kpp's own (kpp.pkgdef registers it). A stack
  frame takes its language from the symbol information it carries, so a call stack filter replaces that; a
  breakpoint's condition asks the symbol query, which it answers too. The Language column of the call stack says kpp;
  C and C++ frames stay C++.
- `KppExpressionEvaluator` is the evaluator of that language. It writes `this.` as `this->` and `&this` as `this`,
  outside strings, and passes the text to Visual Studio's C++ evaluator in a C++ inspection context. The results carry
  that context, so Locals and expanding a value are the C++ evaluator's. Visual Studio applies the natvis inside a PDB
  only in the context it makes for a C++ frame, so this context is given the files by name: the `NAME.natvis` beside
  the executable and the program's own (`--natvis`, listed in `NAME.natvis-files`). Moved without those files, the
  program's values show raw. A type with an `<Intrinsic>` is not applied from a file given this way, so kpp's rules
  write those expressions out (a program's own natvis should too). The context keeps the symbols connection Visual
  Studio gave the frame's, and the files are compiled for it, so a value's members expand by their rules too.

The debug information stays C++'s, and objects keep naming their compiler `kpp 0.2.5`.

What stays C++'s: in Locals the `this` row is the pointer, and "Add Watch" on a member writes `this->x` (which
evaluates). A bare `this` is the pointer: kpp writes `this` as a pointer in the debug information, as clang does,
which a reference type there would not change.

The rules are the PDB's, so VS Code's C++ debugger on Windows (cppvsdbg, Visual Studio's engine) shows them too. GDB
and LLDB read no natvis (design.md 26). VS Code's debugger loads no kpp extension: there, `this.x` is still an error
or a wrong value (C++'s evaluator reads `this.count` as a static member's), and `this->x` or `x` is what works.

tools\vs\vsix\debugger-check.ps1 checks all of it in the experimental instance (not part of run_tests, which has no
Visual Studio session).

## How kpp emits it

The emitter writes a marker line `  ;@LINE` before each statement (`Emitter::debugLine`, not inside a body inlined
into its caller). When the function is done, `Emitter::debugLines` appends `, !dbg !N` to every instruction after the
marker, then the function's `DISubprogram` and one `DILocation` per distinct line. Each function numbers its metadata
from 0, ten digits wide, so that its text does not depend on where it lands; module assembly (`renumberDebugIds`)
rewrites the ids in place to the module's, after the module's fixed `!0` to `!15` (`debugModuleTail`: the compile
unit, a placeholder file, the empty subroutine type and the CodeView flags). The file of each function is an inline
`!DIFile` with the source's absolute path.

With variables (an unoptimized build): a block statement opens a lexical block (`openDebugBlock`), which the markers
then name (`  ;@LINE:BLOCK`: a location per line and block); each parameter and local is recorded
(`Emitter::debugVariable`) and gets a `#dbg_declare` after the allocas. A function's own ids are then 0 its
DISubprogram, its blocks from 2, its variables, its locations. A variable's type is a placeholder in the function's
text, `!T` and 16 hex digits: the hash of the type's IR spelling (`Emitter::debugType`), whose metadata text is made
once per build into Shared::debugTypeShards, its own ids from 0 as a function's. Two other nodes are shared the same
way (`Emitter::debugSharedNode`): a file's DIFile, which every definition, block, variable and global of the file
names (`debugFileNode`), and a class's object pointer type, which all its member functions' types name
(`debugObjectPointer`). Module assembly (`appendDebugTypes`) collects the placeholders its definitions name and the
types those name, appends each type's text once in key order (so the text does not depend on the threads), renumbers
it after the definitions' ids, and writes each placeholder's id over it in place, padded with blanks. Classes are
defined after the emission (`homeDebugClasses`, from prepareModuleTexts: then every layout the program has is laid
out) for their home's instance piece (a debug build's program pieces are assembled earlier, so they declare every
class): level by level, the classes named and then the ones their definitions name, each level's on every emitter at
once and taken in key order after. The types are in 64 shards by key, each with its own lock, and each shard lists the
classes as the build names them, which the next level takes; an emitter keeps the placeholders it was given (a type's
by its type, an object pointer's by its class, a file node's by its file) for the rest of the build. A compile
server's build makes a type's text again when it first names the type (an edited enum's enumerators), and keeps the
texts its kept definitions name.

A global's definition line ends with `, !dbg` and its placeholder, `!G` and the hash of its IR name
(`Emitter::debugGlobal`, which makes its DIGlobalVariableExpression into Shared::debugGlobals); a module whose text
holds that line appends the global's metadata and lists it in its compile unit's `globals`, and the external
declaration other modules get (`externalDeclarationOf`) has none. A lambda's capture is declared (`#dbg_declare`)
right after the instruction that computes its field's address, before the next instruction, not with the allocas.
