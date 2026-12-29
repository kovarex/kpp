# Compile speed

What makes kpp's builds fast, what a compile server builds again after an edit, and how to measure both. The
numbers, Factorio and OpenTTD against their own C++ builds, are in the readme's
[Compile times](../readme.md#compile-times).

## Measure it yourself

- **`kpp measure`** in a project times the builds its build.kpp names: each edit made, built through the
  compile server, put back and built again, then a clean build and each executable's whole build, as a user
  runs them ([build.md](build.md), "kpp measure"). The readme's OpenTTD rows on your own machine:
  [getting-started.md](getting-started.md#measuring-the-readmes-compile-times-yourself).
- **kpp's report**, which every build prints (a project's build with `--verbose`): the time of each phase
  (read, lex, parse, index, resolve, codegen, the back end, the link), the program's size and how many
  modules were compiled or kept unchanged.
- **The compile server's log**, `KEY.log` in the servers' directory (`%TEMP%\kpp-server\` on Windows,
  `kpp-server-UID` in the temporary directory elsewhere): for each build, the files changed, the files and
  functions walked again, the modules assembled and the functions emitted again, and, where a build did more than
  its edit needs, why (`not incremental: ...`, `codegen in full: ...`).
- **`--verify-incremental`**: after each incremental build, the server builds again from scratch and compares
  the two (the output with its timings masked, the exit code, what was written: the IR file, or each module's
  text). A difference is an error that names the first one.
- **`KPP_DEPENDENCY_STATS=1`** reports the size of the dependency record (below).

## A clean build

What the language saves before any of the steps below:
- **No headers.** Each file is read, lexed and parsed once, where a C++ build parses a header again for every
  file that includes it.
- **One index.** Every top-level name is visible in every file, in any order, so the parser's declarations make
  one index of the program, and every file is resolved against it at once.
- **One instance.** A template's instance is made, checked and emitted once for the whole program, not once per
  file that uses it.
- **One process.** The front end and codegen are one process on every core, not hundreds of compiler processes
  that each read the same headers and emit the same instances.

A project's C and C++ libraries are compiled by clang in one pool on all cores while kpp builds the program; an
object whose source and headers (its dependency file) are as before is kept. A build in its own process ends
without freeing what it built. A project build's own process (`--no-server`) tells the project build it is done just
before it ends, and the link starts then: on POSIX the operating system's taking back of the memory runs beside the
link instead of before it.

### The build description

A build from scratch first describes the build ([build.md](build.md), "How build.kpp runs"): build.kpp in the
interpreter, then the build.kpp of each library it uses. The interpreter runs on one thread per evaluation, so the
description is made in parts on up to 8 threads, each running build() and its share of the cells, and the used
libraries' descriptions, each a kpp process of its own, are made at once, a level at a time. The first level runs
beside build.kpp's own description: the libraries named in quotes in its text, which are nearly always the ones it
uses. The processes of a level share out the machine's threads, two at least for each, since a small build.kpp gains
nothing from more, and on POSIX kpp goes on once a process says it is done, beside the operating system's taking back
of its memory. projectlib writes the description's lines with String's append rather than `<<`, whose pieces cost the
interpreter more calls. A thread of the interpreter keeps its last answers of what a run asks at every step: a class's
layout, the body a call runs, the types of its parameters and of its result. With each answer goes how deep its
computation nested, so that a run meets the bounds on nesting as if nothing were kept. (A compile server's runs, which
record what they read, ask for the bodies and the types each time.) The description and the libraries' are kept in
build\kpp, so an edit build makes none of this again. It looks at all of them at once whether each still holds, and
resolves what a target uses in a configuration once for all that use the same.

### The front end in parallel

The files are read, lexed and parsed on every thread (`-j N`, the hardware threads by default). Then one pool
takes the files' walks and the template instances' checks as tasks (GlobalScope::resolveAll), so that no file
drags the instances it asks for onto its own thread. A class instance's member functions are checked where
something uses them, as C++ instantiates a member function's definition; its virtual functions and destructor
with the class, since its vtable names them. A walk that needs an instance's result (its deduced return type, or
the body the compile-time evaluator runs) checks it on the spot, at its own depth, whoever queued it. A queued check
belongs to no thread until one takes it over, so one that another thread has taken is waited for, also by the walk
that queued it; only a check that the asking thread itself is running is a recursion.

Between the parse and that pool, two steps go over the whole program. The C headers that it imports become one more
file: which they are is known once its own files are parsed, so a large program's (8 MB of sources) are imported
beside the lexing and the parsing, on a thread of its own (EarlyImport, Driver/CImport.hpp). It reads the import that
the program's last build took, which a note in the import cache names, and lexes and parses it, and the build takes
that one if it is the one that it asks for. Then the index is put together, on every thread: each file's declarations,
the C headers' in pieces; then the names, each with its declarations in the program's order and what they are to one
another. The threads take the scopes' names in pieces too, and what they find is joined in the order of the pieces, or
sorted by declaration.

The output does not depend on the thread count or on timing: the report, the errors and the IR are the same,
byte for byte, at 1, 8 and 32 threads, and under load (tests/determinism.ps1, tests/concurrency.ps1).

### Name lookups

A name's search past a function's locals, through the scopes around it (the classes with their bases, the
namespaces and those their using-directives nominate, the file's private names), gives the same answer each time it
is made from the same scope in the same file, and it is made again and again: in each instance's check of a
template's body, for each type codegen asks for. Its answer is kept, by the name, the scope and the file, computed
as if asked at the top level, and what the search read (the compile server's dependency record, below) is read
again by each asker it answers, as the evaluator's cached answers are. An answer that a guard against a cycle cut
short, or that ran past a bound of nesting, is not kept; a search that a block's using-directive, or the function
around a local class, takes part in is made each time. A change of the index (a compile server's edit) forgets every
kept answer.

A class template's member seen through an instance has its declared type under the instance's arguments (a member
function's signature, a member alias, a data member's type), and that is asked for again and again too: by each walk
and instance check for the members it uses, by overload resolution for each candidate's signature, by codegen for
each function it names. It is kept the same way, by the declaration and the arguments (its names are looked up for the
declaration's own file, whoever asks), and what computing it read is read again by each asker it answers. A type not
known yet, one with `auto` or an unknown part, or one whose computation a cycle or a lookup's guard cut short is not
kept, nor is the type of a declaration in a function (a local's, a local class's member's), and while a
static_assert's condition is evaluated (where the code generator's exact layout decides a class's size) none is kept
or used. A change of the index forgets every kept type, and so does a compile server's edit before it walks again.

What the arguments that a partial specialization writes convert to is kept in the same way, by the specialization: each
match of a name of its template asks for them. An answer that was computed while the values of an enumeration that it
names are still being found, before its size is known, is not kept.

Whether a concept holds for its arguments is kept too, once for all the functions that it constrains, and so is what
else a call asks of a function and its arguments (Question, Resolver/OverloadResolution.hpp).

### Answers under way

A computation that meets itself again, a declaration's type asked for while that type is computed, has no answer there,
and what is computed with that is the answer for the way its asker came alone: asked from the top, it can be another. A
cycle cuts such an answer from outside, and no cache keeps it. But the computations around it ask it again and again:
two templates `operator<<(Archive&, T&)` that each ask whether some other `<<` takes a T are candidates of each other's
question, and each step of an overload resolution asks for a candidate's signature anew. So a thread keeps such an
answer for itself for as long as the computation that cut it goes on (Resolver/AnswersUnderWay.hpp): whoever asks again
within it comes by the same way, reads what computing the answer read, and is cut where that was cut. An answer that is
not known is kept in the same way until the thread's outermost computation ends. This holds for declared types and for
the values of variable templates.

### Inlining trivial functions

A debug build compiles at -O0, where LLVM inlines nothing across modules, so calls of small accessors (`move`,
`forward`, an owner's `operator->`, a Vector's `size`) would stay calls. kpp emits a call of a trivial function
as the callee's body, in debug and release builds alike:
- `move` and `forward` always: identity casts, a reference in and the same reference out;
- a direct call (no virtual dispatch, no function pointer) of a function that is not `[[noinline]]`, not a C
  import, not variadic and not already being inlined there (three deep at most), whose parameters and result are
  scalars, pointers or references, and whose body is one statement, `return E;` or `E;`, over its parameters,
  `this` and the fields reached from them, with built-in operators, subscripts, casts (`static_cast<u32>(x)`, `(u32)x`,
  `u32(x)`) and calls that are trivial themselves, no temporary to destroy and nothing that can throw;
- a constructor with an empty body whose member initializers copy parameters or constants into scalar members,
  of a class with no base or member that needs constructing.

Whether a function is trivial depends on its body alone, so the IR stays deterministic. The arguments are
evaluated once, in order, a reference parameter bound to its argument's address. A trivial callee has no lines
of its own in a debugger ([debugging.md](debugging.md)); `--no-inline` keeps every call.

### Codegen

Codegen writes LLVM IR as text on every thread (`--codegen-threads N`, `-j`'s by default), level by level:
level 0 is the functions the program writes and its globals' initializers, and each level after it the
instances the one before asked for, until none is asked for. A level is collected on its threads too: the names
asked for split into ranges by a sample of them, each range given its first requesters and sorted on a thread of
its own. Its threads are kept from one step to the next
while a build's code is generated. Names come from contents and every list is sorted, so the IR does not depend
on which thread emitted what. A thread writes a function's lines into buffers it keeps from one function to the next,
the parts of a line copied to their places at once (Codegen/AppendText.hpp), with no string made for a part. A global
is defined once, by the first thread that uses it, which claims it (level 0 starts with the globals built at startup):
another thread that needs it meanwhile waits for that definition alone and takes its name, or its failure, as any later
use does, and one whose wait would never end (two globals whose initializers name each other, defined at once by two
threads) takes the name the definition gives before it builds the value. The definitions run side by side, each taking
the lock the threads share only to look a name up or add one; a global's initializer is evaluated first, and so are those
of the globals built at startup whose addresses its constant holds, which its definition defines when no thread has yet.
Where a global's startup function runs comes from the global alone. A helper the modules
share (a class's destructor or copy helper) is claimed under the shared lock and written without it (a thread laying out a
class writes it with its own copy of that layout, whichever thread publishes one first); a lambda's closure is laid out
without it and published under it; and a module's vtables and descriptors are added under a lock of the module's.

A function that no walk asked for, as no call names it (a destructor, a conversion, what a defaulted operator calls),
is typed where its code is written. The instances that its body asks for, and those that they ask for, are queued as
the resolver's are, and the threads that have no code of the level left to write type them
(GlobalScope::typeQueuedInstances), so that a level ends with every instance typed that the next one writes. A thread
that needs one before (a call written as its callee's body) types it itself, or waits for the thread that is typing
it.

After the last level, the parts that prepare the modules' texts run side by side: the three shared texts are sorted at
once, the scans of the shared declarations and of the constants homed in one module run on threads of their own beside
the classes' debug definitions, and the debugger's names of the classes and the classes that have a `debugValue` are
worked out on every thread, each from its class alone.

The program is split into modules that the back end compiles in parallel: four per thread in a debug build, two
in a release build (`--modules N`). Each definition has one home, decided by the definition alone:
- a function the program writes goes to its file's module, and its lambdas' call operators with it. A module takes files
  that follow one another by path: those of a directory name one another's functions and types most;
- a template's instance, a generic lambda's call operator and a lambda's function-pointer thunk go to the module that
  a hash gives: of their name in a release build; in a debug build of what they have in common with the functions they
  call and are called by (Shared::homeKey), so that fewer of those names are ones the linker looks up: the function
  that writes the lambda they are made for (`std::sort`'s with a comparator), else the class instance they are a member
  of, else their name;
- in a debug build, a constant the modules share is defined in the one module its name hashes to and declared in
  the others that name it.

So an edit compiles again the modules its definitions are in, and a module's text is the same whichever thread
or caller reached its definitions first. A module defines the string literals and constant tables its texts name
and no other: a call emitted as its callee's body leaves out an argument the body does not read (`take("dropped")`).
It declares the functions its texts name and no other: a table of functions shared with other modules has them declared
where it is defined, not where it is only named, since each name of an object is one the linker looks up.

Before the modules are assembled, the instances whose code is the same are folded (design.md 37), on codegen's
threads too: each step of the fold runs on all of them, and a table it keeps is in shards, each shard filled on one
thread in the order one thread would fill it, so what the fold finds does not depend on the number of threads.

A module is assembled as pieces (src/ModulePieces.hpp): its head (the target, the types and declarations it names, the
shared definitions), its debug metadata, its definitions and its aliases. A definition is the text codegen keeps of
it, made once on the thread that emitted it and never changed after; the pieces hold it as it is, so that codegen
replacing or freeing its own (a compile server's next build) leaves it to the back end. With `--debug-info` a
definition numbers its metadata from 0, and with variables it names debug types and globals by placeholder: in its
module its numbers start at its base (the definitions' bases one after another), and the placeholders' nodes are
the module's tables. The module's text writes the pieces in that order, each definition's metadata before its body
(LLVM's parser reads a node before what names it), its numbers and placeholders written in; kir's reader reads the
pieces where they are, by the same rules (below). Where TPDE compiles a module from kir (below), codegen hands it over
as its pieces and writes no text of it, unless a back end's fallback asks for it (LLVM's module of the whole text) or a
failure's report writes it; every other build, `KPP_KIR=off`, `--emit-llvm` and `--emit-asm` get its text. The heads
are assembled from tables made once a build, before any module is: each name a head can need has a number, with
what is known of it (the module that defines it, its declaration, whether it is a homed global), the shared
declarations are a list of units (a declaration, a homed global or its comdat, the lines every module copies), and a
debug type's text is scanned for its placeholders and numbers when it is made, so that a module's head asks each fact
once and walks no text whole.

A debug build writes each module as two pieces: its program piece, what the program's own functions hold (their
definitions, their lambdas' call operators, catch filters and static locals), and its instance piece, the rest.
The program pieces are whole once level 0 ends (its barrier), where they are assembled on every codegen thread,
from sources read beside the gathering of the program's functions. Where kpp's own back end compiles the objects
(below), codegen hands them over there, and they are compiled while codegen emits the instances: on half of the
build's threads until codegen ends, on all of them after (BackEndPool). The end assembles each program piece
again and links the object compiled at the barrier only when the two texts are the same (of a piece handed over as
its pieces, the two identities: below). A build that fails (an error
codegen or an instance's check finds) leaves the objects as it found them: an object compiled at the barrier goes to
`EXE.versions` (below), where the next build of its text takes it, and the object and hash file it replaced come back,
as a compile server's build that keeps its session across the errors compiles nothing.
`KPP_CHECK_BARRIER=1` assembles every program piece at the barrier too and compares it with the end's (on in
run_tests and in the specification's runs).

### The back end

A debug build for Windows (windows or windows-gnu, `--debug-info` too) or Linux compiles its modules with LLVM's back
end inside kpp: each module from its text in memory to its object on kpp's threads, with the -O0 pipeline and target
options clang's cc1 uses, so that its objects are clang's (on Windows all but what names the compiler in CodeView). No
IR file is written and no clang started. Every module is checked before code is made of it, by LLVM's verifier, or by
kir's check where TPDE compiles it from kir (below), and a module the check rejects fails the build with the check's
message and the module's name. kpp has LLVM in it when it is built with `KPP_LLVM_DIR`: on Windows
the official clang+llvm release that compiler/llvm.ps1 unpacks, as kpp's Windows release is; on Linux the
distribution's LLVM 19 (Ubuntu's `llvm-19-dev`, /usr/lib/llvm-19), as kpp's Linux x86-64 release is (the arm64 one has
none). Every other build (another target, a release build, `--clang-flags`, a kpp built without LLVM) runs clang on
each module's `.N.ll` file; `KPP_BACKEND=clang` asks for that path, to compare. Another value of `KPP_BACKEND` than
`clang`, `llvm` and `tpde` is an error.

In an x86-64 kpp built with LLVM, on Linux or Windows, TPDE (compiler/third_party/tpde) compiles a debug build's
functions for Linux x86-64, in one pass over each module, and LLVM only the functions TPDE does not take (vector types,
LLVM's x86 intrinsics, inline assembly but an empty one, `nop`, `pause` and `int3`, and a call of a function that returns twice,
as setjmp, whose second return reads values TPDE may have given another value's stack slot), a module's functions and
global variables in one section, as its link keeps every section (docs/debugging.md, "The edit's link"). TPDE
compiles from kir (src/Kir): kpp's own reading of the module's text into a module shaped as LLVM's, its types, values
and instructions as LLVM 19 has them and its constants folded as LLVM folds them, which tpde-kir (tpde-llvm over kir,
compiler/third_party/tpde/README.md) compiles to the object tpde-llvm makes of LLVM's module, byte for byte. kir's
check (src/Kir/KirVerify.cpp) first checks what LLVM's verifier checks of the functions' blocks and values and kir's
reader does not: each value's definition dominates its uses, a phi takes one value for each branch to its block, only
invokes' unwind edges reach a landing pad, an invoke unwinds to a pad, a pad is its block's first instruction after the
phis, a switch names each value once. LLVM reads the text only for the functions
it compiles, and then only the part of it they need (src/Kir/KirSlice.cpp: those functions, and the declarations,
types and debug nodes they name). kpp merges the two objects of a module (src/elfmerge.cpp: each DWARF section of
LLVM's object joins TPDE's of its name, as a link joins them, so that the object has one of each, as a DWARF reader of
an object wants) and writes the DWARF of TPDE's functions itself (src/Kir/KirDwarf.cpp: lines, lexical blocks,
parameters and locals, types, global variables), which gdb reads as it reads LLVM's and `llvm-dwarfdump --verify`
finds no error in. A variable whose declaration names an address that is not a slot of the frame (a parameter passed
by its address, a returned local built in the caller's storage, a lambda's capture, an over-aligned alloca) has that
address kept in a slot of its own, written once its value is defined (the prologue's before the body), which the debug
information reads the variable through: `--debug-info` adds those writes to TPDE's code, which is otherwise the same.
`KPP_TEST_UNPLACED_VARIABLES=1` warns of each variable of TPDE's functions its DWARF or CodeView gives no place, which a
debugger shows as optimized out (spec kpp/tpde_debug_info_places_declared_addresses). The build's report counts the
functions each compiled (`TPDE N functions, LLVM M`). kir's reader reads a module's pieces where they are (above,
"Codegen"): each definition's metadata numbers from its base, its placeholders through the module's tables, and the
attributes the driver gives each definition after its parameters (` uwtable`) beside the text; LLVM's slice is cut from
the pieces too. A module kir's reader does not read (it reads what kpp writes) is compiled from LLVM's module of its
text, which a warning says.
`KPP_KIR=off` has TPDE compile every module from LLVM's module of its whole text (the DWARF then src/tpdedwarf.cpp's),
and `KPP_KIR=check` each module both ways, failing it where the two objects differ (written beside the module as
`.kir.o` and `.llvm.o`) or kir's reader does not read the text; codegen then hands each module over as both its text
and its pieces, and the module fails where TPDE's object of its pieces is not its object of the text (`.pieces.o` and
`.kir.o`) or the reader does not read them. `KPP_BACKEND=llvm` leaves every
function to LLVM, to compare; `KPP_BACKEND=tpde` asks for TPDE, an error in a kpp without it. CI's linux_build builds
such a kpp, and linux_spec and linux_backends run the specification with it ([build.md](build.md), "Continuous
integration").

For Windows x86-64 (`--target windows` and `windows-gnu`) TPDE compiles a debug build's functions where
`KPP_BACKEND=tpde` asks for it, from kir alone (`KPP_KIR=off` and `check` leave the build to LLVM, which a note says);
without it LLVM compiles them, as it does every function of a Windows build in a kpp without TPDE. TPDE writes a
function's catches and cleanups for Windows (a try's catchswitch and catchpads, the catchswitch of a function that may
throw out of a noexcept one, and its cleanup funclets: a cleanuppad, a local's destructor run while an exception
passes, is code after the function's own, with unwind information of its own, which reads the function's frame):
`__C_specific_handler` in its unwind information, with a scope table of its invokes' calls, which kpp checks against
the function's IR as it writes it (a wrong one is an internal error). It writes no thread-local access for Windows, so
LLVM compiles each function that reaches a thread-local variable, each that is dllexport and each weak definition
outside a comdat (a C header's inline function), and of the functions with exception handling each with a dynamic or
over-aligned alloca and each whose cleanup loops (an array's elements destroyed one by one).
kpp merges the two COFF objects of a module (src/coffmerge.cpp, below); an alwaysinline function of LLVM's half is kept
in its object, which TPDE's functions may call. kpp writes the CodeView of TPDE's functions itself
(src/Kir/KirCodeView.cpp: LLVM's CodeViewDebug over kir's debug nodes, so that a module's type records are the ones LLVM
writes for the same functions): their lines, frames, lexical blocks (an `S_BLOCK32` for each contiguous piece of a
block's code), parameters and locals (an address kept in a slot, as above, read through a reference type; a lambda's
capture by reference is the reference TPDE keeps in a slot of its own, of its declared type), the types they name and
the types the unit keeps, and the module's global variables (TPDE's object defines them, so LLVM's half describes none),
thread locals and static members' constants. Code kpp's inliner placed is at its own lines, with no inline site. CI's
spec job `tpde` runs the specification so with `--debug-info` (Windows' debug build, MSVC's target), and run_tests'
`debug info tpde` and `natvis tpde` check its PDB as tests\debuginfo.ps1 and tests\natvis.ps1 check LLVM's
(docs/debugging.md); spec kpp/tpde_windows_locals_read_by_dbghelp reads a function's variables through dbghelp, from
the loops, a block and its cleanup funclet.
`KPP_TEST_FUNCLET_LAYOUT=1` beside `KPP_BACKEND=tpde` checks, in each module of a Windows build before TPDE compiles it,
how TPDE lays out each function with Windows' funclets (its cleanups: the parent's blocks first, then each funclet's
together, every loop but the whole function among the parent's; tpde-kir's `check_funclet_layout`): a note per module
counts them and names each function whose exception handling TPDE leaves to LLVM and why, and a broken rule fails the
module (spec kpp/tpde_windows_funclet_layout).

src/coffmerge.cpp merges two COFF objects of a module as src/elfmerge.cpp merges two ELF ones: one symbol for each
external name, an undefined name of the module's local ones taken for the other object's static symbol, a COMDAT
section both have kept once with the sections associative to it, MinGW's `.pdata$` and `.xdata$` sections (which have
no symbol) kept, the directives of both in one `.drectve`, and the big object form (`/bigobj`'s) where the sections pass
65,279. CodeView in both objects is made one object's (src/coffmergecv.cpp, in a kpp with LLVM): the first's type
stream with the second's records after it, each type index of the second's records raised past the first's records
(LLVM's TypeIndexDiscovery), the second's file checksums and their names after the first's, its line tables and inline
sites naming them where they are now, and the first's `S_OBJNAME`, `S_COMPILE3` and `S_BUILDINFO` alone; a `.debug$S`
left with its signature alone (the second's own one, often) is left out, as link.exe links an object with an empty one
without any debug information (LNK4209); a record kind it does not know, and what else it does not handle, is an
error. TPDE's object and LLVM's of a module are merged so, and `KPP_TEST_SPLIT_COFF=1` (without TPDE) has LLVM compile
every other function of each module of a Windows debug build into a second object and merges the two, CodeView too with
`--debug-info` (specs kpp/coff_halves_merged and kpp/coff_halves_merged_codeview), and
`KPP_TEST_SPLIT_COFF=whole` compiles each module so prepared as one object, which the merged one is compared with.

A module whose text is the last build's (its hash file) keeps its object, and the report counts it unchanged. A
module handed over as its pieces is hashed by its identity (ModulePieces::identity), not by reading its text: each
definition's hash, taken once when codegen makes it, with its size and base, the hashes of the head, the metadata and
the aliases, the tables and the attributes the driver gives its definitions; whatever changes its text changes one
of them. `KPP_CHECK_BARRIER=1` checks that a program piece's identities at the barrier and at the end differ where its
texts do and only there, and `--verify-incremental` writes each module's text hash beside its identity, so that a
compile server's build is compared with a build from scratch by their texts, and fails where a module's identity is
the last build's and its text is not. `KPP_OBJECT_CACHE=DIR` shares objects between builds and checkouts, keyed by the text, the compiler and the
flags.

### kpp's reader of its IR

In kpp's back end a module's text is read by kpp's own reader (`readIR`, src/irreader.cpp), not LLVM's parser,
whose token strings, name maps and checks were the largest part of the back end after code generation itself.
The reader makes the module LLVM 19.1.7's parser makes, with the same calls of LLVM's API in the same order:
forward references are the same placeholders, replaced at the same points, so every value's list of uses is the
parser's, and the objects are the same. Its own are the lexing (no token stream, no string per name) and its
tables. It reads what kpp writes; anything else is an error that names it. `KPP_IR_READER=llvm` reads with LLVM's
parser, and `KPP_IR_READER=check` makes each module both ways and fails it where the two differ (CI's
specification run with debug information does, on Windows). An LLVM upgrade checks the reader against the new
parser before it lands.

### The link

Builds link with lld, but an unoptimized build for Windows with Visual Studio's toolchain links with link.exe,
whose PDB Visual Studio's debugger and the crash reports read (and `--toolchain xcode` links with Apple's
linker). That link is incremental (`--incremental-link`, which a project's build passes): it redoes only the
objects that changed, as long as the executable and its `.ilk` stay, and keeps every function. A debug link
folds no identical functions, so every function has an address of its own and a crash report or a debugger
never names a folded twin.

An unoptimized build for Linux on Linux runs `ld.lld` itself. clang's driver, which finds GCC's installation and
the startup objects, is asked for the linker's arguments (`clang -###`) beside the build's work, in every build:
its answer is not kept, so a changed installation cannot leave a stale one. It is asked with the libraries as linker
options, as the driver refuses a file that is not there, and a project's C libraries may not be built yet. Where the
answer is not one `ld.lld` command, the link goes through clang. A project's build starts the `ld.lld` that its last
link ran beside kpp's build, so that the linker has loaded itself when the objects are written, and gives it this
link's arguments through a pipe (host::EarlyProgram); a build that links nothing ends it.

lld reads the names of all objects on one thread, so what an object needs no name for has none that lld looks up. A string
literal, of which each module has its own copy, is a local symbol in the objects of a debug build for Linux. A symbol's
address that another object may define is read from the GOT with a relocation that lets lld compute the address in place
of the read, where the executable defines the symbol, and leave its GOT entry out.

**A link in place.** lld has no incremental link, so with `--incremental-link` (which a project's debug build passes) kpp
itself links an edit's build for x86-64 Linux on such a machine: it changes the last link's executable instead of
writing a new one. It lays out its objects for that. Each has one section of each kind (code, constants, data, unwind
records, debug information), and in them each function and each global keeps the place it had in the object's last version,
with room for more behind them. A full link takes these objects as any others. The next one writes the sections of the
objects that changed over their last versions in the executable and relocates them with the addresses that the
executable's symbol table has. A function that outgrew its place takes a new one and leaves a jump in the old one, which
stays its address: the objects that did not change call it there. Beside the program's objects a full link gets a few
empty ones, which are the room for the files that will be edited, since a file's first edit gives it an object of its own.

The link is a full one where that does not do: another input than kpp's objects changed, an object has no room for what an
edit added, the program uses a library's function that the executable has no entry for, the executable runs, or it has
another name (a hard link; both stay as they are then). The compile server's log says why. `EXE.link.state` holds what the
next link needs to know of the last one. An executable changed in place does what a full link's does, but it is not the
same file: where its functions are depends on the edits since the last full link, and it still has what only the code
before an edit used (a template's instance, a library's function in its imports). `KPP_CHECK_LINK=1` makes a full link
beside each one in place, and fails the build where the two differ in more than that. (elfplaces.hpp, elfinplace.hpp;
tests/link_in_place.py)

## The compile server

A project's builds and `kpp --run` go through a compile server (`--no-server` builds in a process of its own), and
so do `kpp query`'s questions; `kpp --server ARGS` builds any command line through one. The server keeps
everything a build made (the files' text, tokens and syntax trees, the resolved program, the dependency record,
codegen's session) and builds the next request from it, so an edit costs what it changes, not what the program is.
Its output is what a build from scratch gives, byte for byte (an executable that a link in place changed, but for where
things are in it: "The link" above): every way it follows an edit is checked that way
(`--verify-incremental`, tests/incremental.ps1 and the specification's `kpp/server_*` snippets, each built step by
step through one server). What it cannot follow it builds from scratch, in the server.

An editor's language server (`kpp --lsp`, [editors.md](editors.md)) keeps a program in its own process and checks each
change the same way.

### The compile server: protocol

- **Key:** FNV-1a of kpp's version and commit, the kpp binary's path, size and write time, the working
  directory and the arguments (all but `--msvc-diagnostics` and `--verify-incremental`). One server per key:
  another kpp, directory or argument list is another server, so no server builds with another's state.
- **Where:** on Windows the named pipe `\\.\pipe\kpp-server-KEY`, the server running from a copy of kpp,
  `%TEMP%\kpp-server\kpp-server-KEY.exe` (Windows locks a running executable, and kpp must stay rebuildable);
  elsewhere the Unix socket `KEY.sock` in `kpp-server-UID` of the temporary directory. The same directory holds
  each server's log, `KEY.log`.
- **Starting:** a client that reaches no server starts one (`--serve KEY ORIGIN STAMP`, detached, in the
  client's directory) and waits for it, saying so on stderr after 10 s. A second server of the same key exits,
  so clients that race share one.
- **Request:** `KPS1`, a u32 kind (1 build, 2 stop, 3 query); for a build, the kpp path the client ran (the
  standard library is found beside it), the working directory, the arguments (a u32 count, then each) and the
  environment, which the server takes as its own for the build; for a query, a build's request with the cell's
  arguments, then the tool's name and its arguments (JSON). A string is a u32 byte count and the bytes.
- **Answer:** frames of a u8 type (1 stdout, 2 stderr, 3 exit code, 4 the server's process id, sent first), a
  u32 byte count and the bytes, ending with the exit code's frame. The build's stdout and stderr, clang's
  included, are forwarded as frames.
- **One build at a time,** on a thread of its own with the compiler's stack. The server answers once the build
  is done and frees what the build made afterwards.
- **Lifetime:** a server exits after an hour without a request (or the time `--server-idle MINUTES` or
  build.kpp.user's `serverIdleMinutes` says: build.md, "How long a compile server stays"), once the kpp it was started from changes (a
  rebuild, an install), on `kpp --stop-server ARGS` or `kpp --stop-all-servers`, and, a project's, once its
  configuration is one more than build.kpp.user's `maxConfigurationsInMemory` keeps (2 by default) and the one
  used least recently ([build.md](build.md), "build.kpp.user"). A build whose server cannot be reached, or ends
  before the build does, is built in a process of its own, and says so.

### What an edit builds again

Each build reads only the files whose stamp (write time and size) is not the last build's. A write time is a tick
of the file system's clock, so a file written again in the tick of its last write keeps its stamp when its size
stays: a file written less than 3 seconds before a build listed it is read again by the next build, and its text
compared. On Windows the server keeps each source directory's listing up to date from its change notifications;
elsewhere it lists every root each build. Then, by what changed:

- **Nothing:** a request whose inputs are all the last build's (every file's text, the environment, the C
  headers the import read, the outputs as the build left them) is answered with that build's output.
- **Function bodies:** each changed file is parsed again and its tokens compared with the kept file's, a diff
  of the two token streams mapping each kept token to its new place. Where only function bodies differ, the
  kept file takes the new text, its nodes are pointed at the new tokens (every node, a variable's alignas, a
  requires clause, a deduction guide and the mark of an `explicit` too: a literal reads its value from its token)
  and each changed function takes its new body (a constructor its member initializers too), so the declarations the
  rest of the program points at stay. So does each function whose definition alone changed, of whatever kind, and each
  variable whose initializer alone did (below), in a file whose declarations changed too. A cast in new code that only
  the resolver tells from a subtraction (`(Small) -x`, where `Small` is a type) is told where it stands, once every
  file has its new text. The errors and warnings found in the file move with its tokens, so those of a unit not done
  again (an instance kept with its warning) say their lines now; one in a replaced body is found again by its unit,
  done again, or the build is one from scratch. The changed functions are walked again, nothing else: each alone, from
  where its file's walk started it (the scope, the class and the template parameters around it, which the server notes
  as it walks each function), so an edit of one function of a file of a hundred walks one. A file is walked whole
  instead when an initializer in it changed, a declaration in it was edited, a walk in it read a change, a changed
  function's walk gives its signature (a deduced `auto` return), or the build prints the resolve's statistics (without
  `--quiet`: a file's are its whole walk's). A lambda in a changed body is a new one, of another closure type: what
  was made for the old one (a generic lambda's call operators, the one codegen made for a pointer to function, a
  template's instance it was an argument of) is taken out once the changed functions are walked again, as when a
  declaration holding the lambda is taken out.
- **Whole declarations:** a function of a namespace, the top level or a plain class (not virtual, special or a
  friend), a function template of one (defined where it is declared), a data or a static member of a plain class (a
  static one not `inline`, `thread_local` or defined outside its class; one to its declaration), a variable of a
  namespace or the top level (not a `thread_local` or an `extern` one; one to its declaration), a class of a
  namespace, the top level or a plain class, whole with all it declares (its data and static members, functions,
  member templates, friends, aliases, and nested classes and enumerations; a test with a fixture is one), and an `enum
  class` or an explicit type (`using Id = explicit u32;`, `class Id : explicit u32 { ... };`) of a namespace, the top
  level or a plain class are taken out of the index and put in (a file's private name: its file's private scope) where
  an edit adds or removes one, gives it another type, signature or template header, or makes it private to its file or
  global. What read their names is walked again (the dependency record): a call that an added template takes, what the
  evaluator ran a function for, and what asked for an instance of a template taken out, whose instances go with it. A
  function whose body gives its result (`auto`, `decltype(auto)`) is taken out and put in by each edit of its body, as
  is a variable or a static member whose initializer holds a lambda, or gives its type, by each edit of that: what was
  made of the lambda (its code, the instances with its type) goes with it. A variable or a static member put in that a
  build from scratch builds at the program's start is built there, in its place among the others, whether or not code
  names it. An enumeration or an explicit type with another underlying type is the old one taken out and the new one
  put in: it is another type, and what named it is walked again; so is one that a class declares whose enumerators
  changed. One private to its file, deprecated or under a `when`, a template's, and one with a friend are built from
  scratch.
- **Virtual functions:** an override in a plain class (not pure, final or a destructor, of virtual functions none of
  which is pure or a template's), defined in its class or outside it in the class's file, comes, goes and changes in
  the same way, and changes its class's tables as a layout edit does: the class and every class holding it are laid
  out again and their tables made anew, and what the compile-time evaluator ran of the functions it overrides, or of
  it, is walked again, with the code that inlined them or holds a constant they made. So is a virtual function a plain
  class introduces (`virtual` without `override`, not pure, final or a destructor) in a class that a base or a virtual
  function the edit leaves makes polymorphic: its slot moves the slots after it, in the class's table and in its
  derived classes', which are made anew with their layouts, and the calls through them are emitted again. A class's
  first virtual function or its last changes what the class is (a table pointer in its objects, a virtual destructor,
  its traits) and is built from scratch. An override and the virtual function it overrides may come or go in one edit,
  in any of the files.
- **What no name finds:** a constructor, a destructor, an operator or a conversion of a plain class, defined in the
  class (not virtual, static or a friend), may be added, taken out or given another signature as a data member may: no
  name finds it, but what chooses one reads the class's member list, so what read that is walked again and what used
  the class's layout is emitted again, a function that a build from scratch calls or inlines otherwise now with what
  held it (a constructor made trivial, a copy the compiler made that is written now). An operator outside a class is
  built from scratch.
- **Aliases, asserts and access labels:** an alias (`using X = ...`), a `static_assert` and a `;` alone may come and
  go at a namespace's or a plain class's level, and an access label in a plain class: what named the alias is walked
  again, as is what named a member that another label is above now, and a `static_assert` is checked where it stands.
  Under a `when`, in a template or a union, an alias that is private to its file or deprecated, and a `static_assert`
  holding a lambda are built from scratch.
- **Classes:** a class in a class is kept when its head and its `}` are at one new class's places, as one of a
  namespace is; any other comes or goes whole. A class that is a template or a union, or has one nested in it, one
  that is private to its file, and one with an anonymous class, a `using enum`, a `thread_local` or a deprecated
  member, or a member defined outside it are built from scratch when they come or go whole. A name that found a class
  taken out finds nothing then, as from scratch, also where it is typed before its walk is done again (a kept file's
  function that returns the class). An anonymous class (`struct { ... } inner;`) is named by its number in its file,
  which an edit elsewhere in the file does not change; an edit that gives a kept one another number is a build from
  scratch.
- **An alias that names something else:** what the index settled by it is settled anew, in a build from scratch, where
  the edit makes it another: a definition placed by the alias outside its class, enumeration or namespace
  (`i32 X::size() const { ... }`), one matched with its declaration by the types that the alias gives (so with two
  declarations of a C function and default arguments split over two declarations), a template's constant parameter
  (`template<X N>`) and a cast (`(X) - 1`) told by its name. A full specialization that is for other arguments then
  (`template<> struct Row<X>`) names its functions by them, and codegen is done in full.
- **Namespaces:** a namespace's block is kept where its head and its `}` are at one new block's places. Any other is
  taken out with what it declares, and a new one that none is kept as is put in with what it declares, so a namespace
  may be put in around declarations, renamed, divided into two blocks or moved to another file; what looked for a name
  in it is walked again. A namespace goes when no file has a block of it left. A test suite is such a block, and what
  a build asks of all suites together (two of one name, a `depends` on none) is asked again. An unnamed or an inline
  namespace, one under a `when`, one at the top level of a scoped library's file, and one that comes or goes whole
  while a file, a class or another namespace reads all its names (`using namespace X;`, a base class in it) are built
  from scratch.
- **A source file added, taken out or renamed:** what the server keeps is numbered by the files' places in the
  program's sorted list. An added file gets its place with nothing in it, as if it had stood there empty from the
  first build on, and its text is an edit of that empty file: its declarations are put in as above. One taken out
  loses its declarations the same way, then its place. A renamed file is one taken out and one added. The files' edits
  are looked at together, so that a class, an enumeration, an alias or a function may move from one file to another in
  one edit; a name declared twice after it is an error or a build from scratch. An added file's functions go to the
  output module of the file before it in the list; once the files taken out since the last division outnumber an
  eighth of the program's (and 16), the files are divided among the modules anew, with codegen in full. A file that
  declares what cannot be put in, or imports a C header, is a build from scratch, and so is a file that comes or goes
  with `--coverage`.
- **Enumerators:** an `enum class` of a namespace (not a template's, an explicit type, or under a `when`) whose
  enumerators an edit adds, takes out or gives other values, its head and its `}` where they were, is kept, with what
  the compiler generates for it (count, values, str(), isValid() ...): its enumerators up to the first that changed
  stay, the ones after it are taken out and the new ones put in. What named those is walked again, and so is what read
  the list itself: a switch that names every value, count and isValid() evaluated, enumerators(E), a function's `using
  enum`, the values (`E[count]`) and a function's declared type made of the count; where the count changes, what names
  it (a function's `i32(E::count)`, which codegen folds to the number) is emitted again. A layout made of the count (a
  data member's array of count elements, a class template instance's `std::Array<i32, E::count>` too) is built from
  scratch, and so is an enumeration whose value names an enumerator after it (`A = C, B, C = 5`). Codegen makes again
  what it generated for the enumeration, as a build from scratch makes it: the functions that switch on its values
  (str(), isValid(), enumeratorName(), the name a value prints as), each written once for the program, in its home
  module or in the shared definitions every module carries (a release build's); its own methods, emitted again; its
  values and its count where code took their addresses, constant data in every module; its debug type in the modules
  whose pieces hold it. A string of an enumerator's name that those functions name first goes into the shared
  declarations, homed in one module as a build from scratch homes it; one that no shared text names any more leaves
  them, and each module whose own code names it defines it itself.
- **A template's body:** its instances are copied from the new body and checked again, each with its own
  arguments. An instance that their old checks asked for and nothing asks for now (the edit took out the call that
  made it) is taken out, with what only it asked for, once the edited files are walked again.
- **A body the compile-time evaluator ran** (any function's: kpp's evaluator runs any function): what ran it is walked
  again, and the cached answers that ran it are dropped. One that an enumeration's values ran (`Second = compute()`)
  is followed to the enumerators that have another value now (below). One that a class's layout ran beside its
  members' types (an alignment, a bit-field's width) is built from scratch: the server keeps the layouts as they were
  made.
- **A constant's initializer:** a variable's initializer at a namespace's or a class's level (a namespace's
  `constexpr`, a const global, a class's static member, in the class or where it is defined outside it) takes the new
  one as a body does, the copies of the old one that the evaluator read are dropped, and what read the constant is
  walked and emitted again: what named it, what the evaluator read it for (through a pointer or a reference to it,
  another constant made of it), and the code that holds its value folded. One whose type the initializer gives
  (`auto`, `decltype`, an array of no bound) and one whose initializer declares something (a lambda) are taken out and
  put in, as whole declarations are. A template's, a `thread_local` and one of several declared together are built
  from scratch, and so is an edit of a constant that a class's layout read (an alignment, a bit-field's width): the
  server keeps those as they were made.
- **What an enumeration's values read** besides: the server keeps them, and the type that holds them, as they were
  computed. An edit of a class that they measure or that one they measure holds (`Bytes = sizeof(Header)`, an
  offset), of a member that they name (`requires(Entry e) { e.name; }`), of another enumeration's enumerators whose
  count they take, or of a declared type that they ask for is built from scratch.
- **What a declared type reads:** the type of a function, a parameter, an alias or a local variable that read a change
  (an alias that names another type now, a constant in an array's bound, a class that a `sizeof` measures) is made
  anew, and what read it follows in turn. So is the type of a data member of a plain class, which is laid out again,
  and of a variable of a namespace, the top level or a class (a static one), whose definition is made anew with what
  builds and destroys it. A function whose parameter has another type now has another name in the program: its code
  goes under the old name and is emitted under the new one, and what holds its address (a table of functions) is made
  anew. The name of a virtual function is in its class's tables: codegen runs in full. A data member's or a variable's
  of a template, a union or a lambda is built from scratch. A type that a declaration's walk gives (`auto limit =
  count();`, a `decltype`, a deduced result type) is known once that walk is done again: where it is another, what
  read it follows in a further round of walks (the dependency record, below).
- **What an enumeration's values read:** an enumeration one of whose values reads a change (`Least = LIMIT`, `Size =
  sizeof(Item)`) is walked again, which finds its values anew. An enumerator that has another one now, written so or
  counting on from one written so, is followed in a further round as one that an edit gives another value (above); the
  rest of the enumeration stays. A template's, a function's, one without a name, a plain `enum` without a written
  underlying type and one whose underlying type a walk gives (a `decltype`) are built from scratch.

Anything else is built from scratch in the server, and the log says why: another kind of declaration changed (a class
template's or one's member's, a concept's, a specialization's, a friend's, a free operator's, a virtual function's
other than those above), a C header or a `config::` value changed, a unit that read the change cannot be checked again
on its own, a class or an enumeration that a function's body declares is made of something else once its walk is done
again (the dependency record, below), or a `for constexpr` whose body declares a class or a static (a copy of the body
for each element) loops over a list the edit made longer or shorter. Another option is another server's build.

### The dependency record

A compile server's builds record what each unit of the front end's work read. A unit is a walk (a function's body, a
global's initializer), a declaration's declared type, an instance's check, a class instance's check or a scope's bases
and usings. Each records the names it looked up, found or not (a lookup in a class's scope with its class, any other
by its symbol alone), and the declarations, scopes and instances it used. What computing a cached answer read is kept
once, with the answer, and whoever asks for the answer records its name (Resolver/AnswerReads.hpp), as an answer does
that asked for others on the way. What an asker does something with at once, or is asked for as a unit, it records
itself: the bodies that were run, the instances asked for, the errors; and all of it where that is a few reads. An
edit's changed names and declarations are followed through the record to the units that read them, which are walked or
checked again (a file walked again decides anew what its last walk decided: a local's type that auto deduced, the
branch each `if constexpr` takes), and to the cached answers that read them, which are dropped; an instance only
codegen made is dropped and made anew, and one that the edit's code asks for too is taken over as codegen had it
checked. What a constant's evaluation ran is noted by the instance, not by the copy of it that was checked then, so an
error the check finds in the next copy is the constant's. The instances are checked again before the files are walked
again, so that a walk that runs a function at compile time runs the copy of it that reads the program as it is now
(the evaluator runs a plain function's copy too, which an instance's check typed). They are checked in any order: a
check that needs what another one gives, the body of a function that it runs or the result of an `auto` one, has that
one checked first. A declaration's declared type and the compile-time evaluator take what a walk found for a name (the
function a call in an array bound calls, the one a body run at compile time calls) without a lookup of their own, so
the record holds no name of theirs for it: the walks and checks done again are compared with what they found before.
What one of them decides otherwise now is a change as an edit's own is: the type it gives a declaration (`auto`,
`decltype`), the declaration it finds for a name where a declared type or the evaluator took the old answer, the value
of an enumerator, the result type that an instance deduces, and what it tells of a lambda, which whoever asks records:
the slots of its closure, which a template that is given it may measure, and the types of the locals that a generic
one names, for which its call operator's instances are typed. Its readers are found through the record, and a further
round walks and checks them again, until a round decides nothing anew: `auto second = first;` takes the round after
that of `auto first = count();`. (The server's log names the reason of each; a build that needs more than sixteen
rounds is one from scratch.) A class or an enumeration that a function's body declares stays the same declaration as
the walk is done again: what the walk makes it of (its members' types, sizes and alignments, its enumerators' values)
is compared, and another makes the build one from scratch. (An instance of a template, or of a generic lambda, has
copies of its own of them, made anew with the instance.) The copy of a constant's initializer that the evaluator types
for itself, and that of a generic lambda it runs, is a unit of its own, as an instance is: its walk records what it
reads whatever evaluation asked for it. A walk also rewrites some of the nodes it types (it packs a Text's pieces into
one argument, arranges a call's arguments by type for its defaults, makes a cast's or an Optional's value explicit): a
unit's record keeps each field of a file's node it rewrote as it was written, and puts it back before the unit is
walked or checked again, which so decides anew from the code as written. Only a server's builds record, so a build in
its own process pays nothing for it.

An instance that a walk done again no longer asks for, with what it asked for, goes when nothing else asks for it: when no
walk and no declared type asks for it, itself or through instances that ask for one another, as a build from scratch never
makes it. Each candidate's askers are followed back, each as it asks now, through an index of who asks for each instance
that the server makes at its first edit that needs it and keeps from then on as each unit's record is merged; so an edit of
one function looks at the askers of what that function no longer asks for, not at every walk's requests. An instance made
for a closure that an edited body took out goes whatever asks for it, found by the closures each instance's arguments name,
and so do the member functions' instances of a class instance that goes. One that only code generation asks for any
more (a class's destructor and copies, the `begin` and `end` of a range-based for loop once the code's own call of
them is out) stays as long as codegen's code names it, as it was typed, and is followed as before: an edit of what it
reads drops it, and codegen makes it anew.

An edit of a few names does not open every unit's list, of which a large program has hundreds of thousands. Each list
has 32 bits beside it, one for each name or declaration in it, hashed, and the search for the readers of a change
opens only the lists whose bits meet the change's, on all of the server's threads. The reads of a cached answer are
gone through once for each question, by the first list that names them, and are freed between two builds when no
answer and no list names them any more. The instances are listed by the file that their bodies are copied from as
well: which of them hold an edited body, take their tokens' new places or are checked again is asked of a changed
file's alone. Most of these loops are shorter than the start of a thread, so a build after an edit keeps their threads
from one loop to the next (LoopThreads, Parallel.hpp).

### Codegen's kept session

Codegen's session is kept with the program: each definition it emitted, with the names its text uses, the bodies it
holds besides its own (the trivial callees inlined into it, the bodies the evaluator ran for its constants, and for a
type or a constraint in it that codegen asks the front end for again, `Num<count()>::size()`), the copies of
instances' functions, initializers and default arguments that it uses (whose errors count by them, below), the
constants whose values it folded or that such a type read, the source positions its code holds and the class layouts
it used. An incremental build hands it what changed (`rebuildLLVM`), and it emits again only what that reaches: the
functions whose bodies changed or whose record holds a changed body or constant, the functions added and the walks
that read a changed name, the constructors of the globals whose initializers read a change or were edited (each from
its initializer as it is now, a class template's static member's under its instance's arguments), what holds a
position an edit moved, the layouts that changed and what used them. A layout holding a changed one is laid out again,
and so is one whose members' types measured one without holding it (`Bytes<sizeof(T)> storage;` of a `Storage<Big>`,
`u8 raw[sizeof(T)]`, an `alignas(alignof(T))`): each layout keeps the types it measured, and one that codegen has not
laid out counts as changed when the front end's layout of it is or holds a changed class. What the members' types of a
class template's instance read through its arguments (`decltype(T::make()) n;`, an alias or a trait of T, a
requires-expression that asks for a function of T) is recorded with its layout too, and a change of any of it has the
instance laid out again. A lambda's closure that holds a changed class by value is laid out again as a class is, with
what holds the closure, and the code that makes, copies or calls one is emitted again. A polymorphic class laid out
again makes its tables anew, and the thunk of a pointer to one of its virtual member functions, made once for the
program to call through a slot of its table, is made anew with them; a class made again under its name (a function
template's local class, its instance checked again) takes the old class's tables out of the modules, where its own go
in. The functions that destroy, copy, move and assign an object part by part, written once for the program (of a class
of more than eight parts copied by calls, of a typed union of more than two alternatives), go with the layout too, and
their next use makes them anew. A variable that an edit took out, or whose initializer it changed, goes with the
functions that build and destroy it, and its first use, or the program's start, makes it anew, constant data or built
there, as a build from scratch does. One that only code that names it defines (a constant, its address taken) goes
with its last use. A constant defined as data whose value changed as a function it ran did has its definition made
again in the shared declarations, and the module that is its home is assembled again with it; one that names something
else now (another string, another function) or that is built at the program's start now is taken out and made anew.
Such a constant keeps the types whose layouts its evaluation measured (a size, an alignment, a member's offset), and
is evaluated again when one of those layouts changed, as when a body it ran was edited. Once everything is emitted,
every static_assert on a class's size or alignment, which the checker leaves to codegen's layouts, is checked again,
as a build from scratch checks them: a layout may have changed, and a walk done again may have met a new one. The
class instances' own (an assert in a class template's body on its argument's size) are met again first, by the
instances there are now, none made of a class, an enumeration or a closure that an edit took out (a class made again
under its name, an edited body's old closure, whose name the new one has). Two instances that print alike
(`Box<one::Local>`, one in each of two instances of a function template `one`) are told apart by their arguments. What
the checks of the instances read is recorded, by the class and up to 32 of its instances: an edit has those checked
again whose checks read something it changes, or asked for an instance that it took out, beside the instances made
since; the server's log says how many a build checked ("checks: N class instance(s) checked"). An error that the check
of an instance finds is the instance's, and is looked for again after each edit until there is none. No walk records
which instances it looks into by a name alone (`typename Box<i32>::Type`), so whether an edit took the last use of one
away is known only of those that a walk asks for, itself or through other instances: when any other fails its check
(nothing made it, or only the check of another did), the program is made from scratch, which decides it. A concept and
a using-declaration have no code: one whose walk read a changed name or an edited function's name changes nothing in
codegen. A declaration without a body whose walk read a
changed name (a member function's reads its bases' members) has its definition emitted again, and none when it is
never defined. Its default arguments are held by the callers that leave them out: a literal, or an enumerator whose
enumeration's values up to it are literals, is compared once the walks are done, and when its walk decided what it
decided before, of a parameter of an arithmetic, pointer or enumeration type, it is the constant it was. A call that
leaves out an argument of a function defined with its declaration notes the default it holds, any but a literal, and
its code is emitted again when the walk of that function read a change. A function made on demand (an instance, a
defaulted function) that no text reaches any more, its last call edited out, is dropped with what only it named, since
a build from scratch would not make it; so is a helper written once for the program (Windows' `kpp_destroy_unwinding`,
which destroys an object whose destructor may throw while an exception unwinds) that no text names any more, and so is
a global made on demand (a static member of a class template's instance, a variable template's object), with the
functions that build and destroy it. One made for an edited function's lambda (`FunctionOnHeap<closure>::operations`)
goes with the old closure, and the first use of the new closure's, which has the same name, makes it anew. So does an
instance whose template argument is a function that the edit gave another signature (`applied<&twice>`), whose name
spells the argument alike. What is made for a lambda that others can use too, one that a constant, a parameter's
default or a function's result holds (a generic one's call operator, the function of its conversion to a pointer),
goes with the function whose emission asked for it first; where a text that stays names it then, codegen runs in full.
Overloads that differ in a constraint or in their result alone have one name for the same arguments (`textOf<Item>`):
each use of a name notes which function it takes, and where that is another one than the definition's (`toText()` put
in Item, and the call takes the overload that requires it) the definition is made again as that function's. What the
emission adds to the shared declarations, which every module takes its share of (the first use of such a global, of a
string that one names, of a C function or of a type, the type of a closure that captures other variables now), goes
into their text where a build from scratch has it, and the modules that define it or hold what changed are assembled
again: those whose texts name a type whose line is another now, or one that such a type's line names, and those whose
texts name a function or a constant that is declared otherwise now. (In a build whose modules all carry the shared
declarations, a release build, all of them are.) Then it assembles again only the modules whose definitions changed,
and the back end compiles only those whose text is new. A field's address is its offset in bytes (`getelementptr
inbounds i8, ptr %p, i64 16`), not its number in its class's struct type, so code names a class's type to reach its
fields no more (`StructInfo::fieldOffsets`): after a data member is added, the code that reaches only fields that kept
their offsets is the text it was, and so is a module that holds no other (the game's Inserter given a data member in
the middle of its others: 16 of its 33 debug modules compiled again).

To find what an edit reaches, codegen asks every definition of the program, on all its threads. Each keeps the answers
that do not change while it stays: whose instance it is, its text's hash, the names whose addresses the text takes,
and 64 bits for each list of its record (a bit for each body it holds, a bit for each layout it used), so that a list
is read only where its bits meet those of what changed. These answers are the first 64 bytes of a definition, and the
names that its text uses are one block that begins with their hashes, so that the question who names one of a few
functions reads little of the others. Folding (design.md 37) reads the texts made since the last build and keeps count
of the texts that take each name's address. What the assembly of a module asks of a name (its home, its declare line)
is asked for every name beforehand where most modules are assembled, and name by name where few are. What a build asks
of every declaration or layout of the program, for its entry points and for the classes with a `debugValue` and
whether each is right, stands from one build to the next while only bodies change, and none that a `debugValue` ran.

Within a changed module, a debug build in pieces assembles again only the pieces whose inputs changed: each piece has
a hash of what it is assembled from (its definitions, by name alone the instances folding left out of it, its owned
entries, the declarations but their type lines and the shared texts it takes; `pieceInputsOf`), and a trace of what it
took by name or key from texts that change apart from those: the type lines it holds, the debug types and globals'
debug texts, the declare lines of the functions it declares, each with its text's hash (`Shared::PieceTrace`). A piece
whose inputs are those of its last assembly and whose trace's texts are the ones there now, the server's build in full
included, keeps its text, its object and its hash file: after a class's layout changed, the pieces that hold neither
its type line nor its debug type, nor a function emitted again, are not assembled. The object a module's new text
replaces is kept beside the executable under its text's hash (`EXE.versions`: each module's last four, together no
more bytes than the build's own objects), so an edit taken back, or made again, takes its earlier object instead of
compiling it. `KPP_CHECK_PIECES=1` in a server's environment assembles the kept pieces too and says so where a text
differs, or the identity of a module handed over as its pieces (on in the specification's runs).

In a debug build a file edited in a server gets a program piece of its own (an edit piece: up to 64, in the order
the files are first edited), so each later edit of the file compiles that small piece alone. In an unoptimized
build for Windows a module whose code changed only in the source lines an edit above it moved (an assert's line,
a check's) is not compiled again: those lines are constants of a section of their own, patched in the kept
object with its line tables.

### Edits with errors stay incremental

An editor checks the program after every change, and a program being typed has errors most of the time. A checker
error belongs to the unit that reported it: a unit walked or checked again takes its errors back and reports what it
still finds. A body that does not parse is grafted with what the parser recovered, when every parse error is inside a
body the parser closed at its brace. A parse error outside the bodies (a brace never closed) is a build from scratch
that stops at the error, and the program of the build before it stays the kept one: the next build, the text whole
again, is an edit of that program. (An editor's check keeps the program it checked, which its queries read.) Codegen
keeps its session across the errors of a function's own emission and emits that function again in every later build,
so its error is given again at its current line, or goes. An error in the making of a global (its constant data, the
constructor that the program's start runs, the object of a variable template) is the global's own, whichever function
or thread defines it first: the global goes with the build that has the error, and the next one makes it again, at its
first use, by the list of what the program's start builds, or at once where a text that stays names it. An instance's
error notes say the lines the statements that asked for it are at now: codegen keeps those as offsets of their files,
and each file keeps its edits' runs of kept tokens, which carry an offset to where its token is now; a statement in a
body an edit replaced may ask for something else now, so a note at one runs codegen in full. An instance whose
emission failed is emitted again only where a text that stays names it; the name of any other is released, and what
the build emits asks for it as for any function, or nothing does (`helper(wrong)`, whose error is in the template's
body, made `helper(right)`). One that fails and that no program function asks for now may be one the edit left unused
(an overload added that the call takes now, the caller failing before the call): it is asked about with the functions
made on demand, and one that no text names, nor a function that failed asked for, is no error of the program and goes
in the build's next round, with the code that leads to it alone. What a function had asked for until its emission
failed is asked about, once it is emitted again, as what a dropped text named. The tables of a class instance name its
virtual functions: where no walk asks for that instance, they count as a use only where code that is reached uses its
layout, or the layout of a class that holds it. A build with errors, and a check, ask the same about an instance whose
error the checker alone finds (control can reach the end of a function that returns a value), whose code is there all
the same. What the checker found wrong in an instance's copy counts by the definitions and constants that use the
copy: after each edit the uses of the wrong ones are looked for among what the program is made of now, and where one
counts no more, codegen runs in full. In a build with errors, what the functions use that no text reaches counts for
nothing: one with such a use goes as an instance with an error does, the code of the others stays until the first
build without one, and what they use counts again in a build whose text reaches them. Until then that code follows the
edits as all other code does, also that of a class instance which nothing asks for while a function has an error
(`Frame<Item>`, its name mistyped where it is used): asked for again, it is whole. A copy that a constant ran and an
edit has checked again counts by that constant still, though the edit changed only what a branch that the constant did
not take reads. A check (`--check`, an editor's) with the checker's errors generates no code, its kept session left as
it was: codegen keeps no session across an error that follows from a checker's, so that check and the clean one after
it would each generate the whole program. Errors of names declared and never used alone are no such errors: codegen
runs and follows the edit. A build that generates no code leaves what changed to the next one, and one that stops at
the checker's errors after codegen assembled its modules compiles none of them: the next build assembles them again
and compiles them, the program piece of its own that the stopped build gave an edited file too. So a server's first
build may be one with errors: its modules were never assembled, and none counts as missing. A class instance that a
build generating no code took out (a parse error took its only use out) and that a build since made again (the error
fixed) is the one codegen kept: it stays as it was, its layout and debug definition with it.

### When codegen runs in full

Codegen runs again in full on the kept program when it cannot follow a change by itself, and the log says why: a
lambda or a local type was renumbered (one added or removed above another in its file: its name is its number in the
file), a C variable, or an enumeration's list of values or its count as an object, is used first, a global built at
startup whose initializer, which read an edited function, is a constant now (its readers fold it), a declaration whose
walk read a changed name has a default argument that is no literal or enumerator deciding what it decided before (its
callers hold its value), a virtual function's declared type read a change and its name in the program is another now
(a class added nearer than the typedef its parameter's type names: the tables of its class name it), a module's object
is missing or was written by another build, the last build generated no code and changed what codegen does not follow,
a static_assert on a class's size or alignment fails (an error of no function's), or the rebuild declines a change it
cannot follow alone (a member function made for an edited function's lambda that can be a virtual function's slot (not
static, a constructor or a member function template's instance) of a polymorphic class whose layout stays, as its
vtable names it, a class an edit took out and made again under its name whose exception type information was made
(thrown or caught, or a pointer to it: the handlers read its public bases there), an error's note at a statement an
edit replaced, an object of a variable template that takes another specialization now, an edited enumeration that the
debug information describes and a value of which cannot be computed now, an error or a warning in an instance's copy
that nothing uses now, a function whose definition an edit took out while its declaration stays and that a text still
calls, a `--coverage` build).

Either way it lays out what a build from scratch lays out. Codegen lays out each type whose size, alignment or member
offset a constant it evaluates takes (a class template instance's layout asks for its vtable's functions, and
`--debug-info` defines the classes laid out), and a constant that the evaluator answers from its cache, kept from an
earlier build or computed first by a walk, gives it the types its computation measured, which it lays out the same.
A class that a global holds (its type, or its array's elements: `constexpr Entry entries[]`, constant data laid out by
the function that first named it) stays laid out when that function is emitted again, which names the global that is
there, and so does a class whose layout a constant global's evaluation measured (`constexpr usize size = sizeof(Outer)`:
`Outer`, and the classes it holds); a class used as `const Entry` is the class `Entry` used. An answer the evaluator
computed with codegen's layouts is forgotten when a class's data members change, and a constant global that read an
edited function or constant is evaluated again once the changed layouts are dropped. Each value of a variable template
that code holds (folded, or in its object: `isSmall<Holder>`, whose walk takes only its type) is looked up again where
the evaluator keeps it before codegen asks for anything: one it forgot, or that is another now, has the code holding it
emitted again and its object made again. Each value of a built-in trait that code holds
(`isNothrowDefaultConstructible<After>` folded, an `if constexpr` on one, a constant global made of one) is looked up
again the same way: one forgotten or changed has the code holding it emitted again, and a constant global made of it made
again. So is each name qualifiednameof wrote of a type that holds a template's instance, written again with the aliases
as they are now: an edit that makes an alias name another instance (a constant its argument reads: `using Label =
Limited<LABEL_SIZE>;`) has the table of aliases made again, and the code holding a name written otherwise now is emitted
again (the old instance's `Limited<7>`, the new one's `Label`); the messages name the instances by the new table. A
class that only what an edit took out laid out goes, and its bases' and members' classes stay only while a layout that
stays holds them: `Pair<i8, u16>`, which no function constructs any more, takes its base `PairBase<i8, u16>` and that
one's elements with it. A function of a class instance that the resolver took out, which a changed layout or an edited body
would emit again, goes instead: once an edit of A makes `&A::w` a member of the new A, `Reader<&A::w>` is a new instance
of the same name, and its `read` is made by its first use.

## Release builds

A release build (`--release`, -O2) compiles its modules to ThinLTO bitcode, and lld optimizes across them in the
link on every thread, keeping each module's result in a cache beside the executable (`EXE.ltocache`). The cache
keeps a module's result while the module and every module it imports from are unchanged, so each short function
(under 300 lines of IR) goes where its callers are, as ThinLTO would import it (Emitter::placeShortDefinitions):
called from one module, into that module; from several, into one of the first quarter of the modules, which are kept
for them, beside the functions that the same modules call. What such a function calls is then mostly in its own module:
ThinLTO imports half as much into the modules kept for them as it does where a hash of the name says which one, and
optimizes what it imports in every module it imports it into. Long functions keep their module, and a module takes the
files that follow one another by path, which call the same functions most. An edit of a long function, or of a short one
called from one module, optimizes that module again; an edit of a short function called from many modules optimizes those
that import from its module again.
The instances whose code is the same are folded before they are placed (design.md 37), so ThinLTO optimizes each
set's code once. clang verifies each module as it compiles it ([build.md](build.md)), so the link verifies none again.
`--lto full` (a final build) optimizes the program as one module.
