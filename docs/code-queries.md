# Code queries

`kpp query` answers questions about a program by name, from what the compiler resolved: where a function, class or
variable is used and where it is written, a class's members, a function's code and its comment, the tests that run
it. The uses of a common name are its own, not every line that spells it, and a class's members come without
reading its files, so an agent (Claude Code, a script) asks before it greps or reads whole files. `kpp --mcp` gives
an agent the same tools as a Model Context Protocol server. The answers are the language server's
([editors.md](editors.md), "The language server"), asked by a name instead of a place in a file; the primer's
section 9 ([primer.md](primer.md)) shows them in use.

## The command

```
kpp query [--project DIR] [--target T] [--configuration C] [--set NAME=VALUE] [--no-server] TOOL [WORDS] [--PARAMETER VALUE]...
```

It runs in a project's folder or below it (build.kpp found upward; without one, the folder is the program), or with
`--project DIR` for the project at or above DIR ("Which project"), and checks the program in one cell, as the language server does ([editors.md](editors.md), "Cells"): debug and every
target by default, with `--tests` when the program has test code. The words after the tool are its names, texts or
files. `kpp query --help` lists the tools:

| Tool | Answers |
|---|---|
| `find TEXT... [--limit N] [--rev REV]` | the declarations whose names match: exact first, then starting with it, holding it, and (only when none holds it) holding its letters in order, each at a word's start or later in the word of the one before (`boxgr` is `BoxGrows`; `roleOf` is not in `ErrorFileOffset`); after the exact ones, the program's and its libraries' names before imported C's and the built-in ones; each under its file: its line, kind and qualified name (`function`, `field` for a member function and a data member), a single one as `kind name  path:line`. `Box::` lists Box's names, `geometry::sq` looks in geometry; `--rev`: the names a revision's files declare ("Another revision") |
| `declaration NAME... [--line N]` | each declaration of the name (several under their files) as written (a signature, an alias's type, a variable's type and initializer, a template's header), its comment, and its definition's place when that is elsewhere |
| `members NAME... [--what all\|fields\|methods\|types] [--inherited] [--filter TEXT] [--rev REV]` | a class's, struct's or enum's members by group, each with its line, its access (in a class; with its label's audience, `private(package)`, `private(Belt::drop)`), its declaration and its comment's first line; its friend classes last (`friends:`); an enum's built-ins (`count`, `str()` ...) on one line; `--inherited` adds the bases' public and protected members, an overridden one once; a class whose members would take more than 4,000 characters is answered by their number of each kind, unless `--what` (`all` too) or `--filter` says which; a filter no member's name holds says so ("Templates and aliases" for a template's and an alias's); `--rev`: the members its file declares at a revision |
| `references NAME... [--line N] [--limit N] [--access read\|write] [--as field]` | every use the compiler resolved, by file and line, each with the function it is in and the line's text (a virtual function's through what it overrides and its overrides, a constructor's constructions, a function's or class's name in an audience's list, `private(Belt::drop)`; a template's uses that run an explicit specialization are that one's too); a variable's, data member's or parameter's each marked `read` or `write` and the writes counted, or with `--access` one kind alone ("Reads and writes"); then the places where the name appears and nothing was resolved: code the cell does not compile (`if constexpr`, `when`: "not compiled in this cell") and templates no instance uses; with `--access` those are counted, not listed, as none is known to read or write; `--as field`: not a type's uses but what holds it ("What holds a type") |
| `callers NAME... [--line N] [--limit N] [--access read\|write] [--runs]` | the functions with a use, each once, under its file with the line of its first use and the number of uses; of a variable or data member, `writes` on those that write it, or with `--access` only the functions that write it (or read it); an audience's list that names a function calls it not; an explicit specialization's are those whose call it runs, and its template's the others; `--runs`: every function that runs it, named there or not (a destructor, a constructor, a conversion, an override of what is called), as `callees` reads each ("Calls"), over the whole program and its libraries |
| `body NAME... [--line N] [--limit N] [--full] [--match REGEX [--context N]] [--lines FIRST-LAST] [--rev REV] [--diff REV]` | the text and the comment above it, its first line and every tenth numbered: a function's definition (an out-of-line member's, with its in-class comment), a variable's declaration, a test, a class or enum; one of more than 60 lines as an overview ("A class's overview"), `--full` its whole text; `--match` and `--lines`: only some lines of its whole text ("Part of a declaration"); `--rev`: its text at a revision, `--diff`: what changed in it since one ("Another revision") |
| `implementations NAME... [--line N]` | a class's derived classes at every depth, or a virtual function's overrides |
| `tests NAME... [--line N] [--limit N]`, `tests --changed REV [--limit N]` | the tests that reach it and the test runner's arguments that run them ("Which tests run it"); `--changed`: those that reach the functions the files change against a revision ("The tests of a change") |
| `rename NAME --to NEW [--line N]` | renames the declaration in the files themselves, or refuses and says why ("Rename") |
| `replace NAME [--text TEXT] [--from FILE] [--line N]` | writes the declaration's file with a new text in its place, and answers the new lines' range ("Edits by name") |
| `insertAfter NAME [--text TEXT] [--from FILE] [--line N]` | writes the declaration's file with a new text after its last line ("Edits by name") |
| `edit NAME [--old TEXT] [--new TEXT] [--old-from FILE] [--new-from FILE] [--line N]` | writes the declaration's file with the one place its lines hold `--old` changed to `--new` ("Edits by name") |
| `effects NAME... [--line N] [--limit N] [--reads] [--depth N] [--functions] [--sites] [RULES]` | the data members and globals a function and everything it can call write, a line per class with each one's number of writing functions; `--functions`: each with the first function found to write it; `--sites`: every write, with the path of what it writes ("What a function can write") |
| `callees NAME... [--line N] [--limit N] [--depth N] [--sites] [RULES]` | the functions a function calls, each once with its first call's place, by depth; `--sites`: every call, with its object ("Calls") |
| `path FROM TO [RULES]` | one shortest chain of calls from a function to another, or that there is none ("Calls") |
| `reach NAME... [--line N] [--limit N] [--depth N] [--effects] [--reads] [RULES]` | every function that some functions can run, as one walk from all of them, each once with the call that reaches it first ("What can run") |
| `graph [--under PATH] [--limit N] [--lambdas] --format jsonl` | the calls, reads and writes of every function of the program's own files, what the library's code runs for them among the calls (the standard library's with `--under` its folder), or of the files under a path ("Records") |
| `owners NAME... [--line N] [--limit N]` | the data members and globals that hold a class by value or by an owning pointer, then what holds theirs, up to what nothing owns ("What owns a class") |
| `changed --since REV\|FILE [--stamp FILE] [--limit N]` | the functions and classes changed against a revision or a stamp ("What changed") |
| `type FILE:LINE [EXPRESSION]` | the types of the `auto` locals declared on the line and of the calls made there, each call with the overload it resolved to; with an expression, its type ("Types and layouts") |
| `layout NAME...` | a class's or struct's size and alignment and each part's offset, size and padding ("Types and layouts") |
| `outline FILE... [--depth N] [--rev REV]` | a file's declarations nested as they are, each with its line and declaration (its kind too where the text does not show it: none for a function, a variable, an enumerator or an alias); `--depth N` those nested N deep or less, a namespace's contents as deep as itself (0: the file's classes and functions; 1: their members too, not their nested types'), a declaration cut so with the number in it; `--rev`: the file's at a revision |
| `check [--since-last] [--client NAME]` | what was checked (the target when one, the configuration, with tests), the project's folder by its name and its git branch, and its errors and warnings: one of a message `path:line:column: severity: message`, several of one message that message once with their count and their places by file, at most 5 a file, the project's files first; `--since-last`: only what changed since this client's last such check ("What a check changed") |

Every tool that writes no file takes `--max-chars N` and `--cursor CURSOR` ("Long answers"). RULES are what `effects`,
`callees`, `path` and `reach` take as known: `--assume`, `--as`, `--types`, `--types-under`, `--instantiation`,
`--lambdas`, `--without-lambdas-passed-to`, `--cut`, `--cut-file`, `--cut-call` and `--types-at` ("What can run"). These, `references`, `body`, `implementations`,
`outline`, `owners`, `changed` and `graph` answer `--format jsonl` with an object a line ("Records"; `path` does not).
`body --only function` (`class`, `variable`) refuses a name, a place too, that is anything else.

A name is written as code writes it, and the tail of a qualified name is enough (`grow`, `Box::grow`,
`geometry::Shape::grow`); a class's member that only a base declares is found there, as C++ finds it. A file's
private declaration is named as code writes it, without the file's tag the IR gives it (`Doubling.kpp@7435d6d3::`),
since an answer's place names the file; a name with that tag is taken too, of that file's declarations alone. A function's
id, its qualified name with its parameters' types (`Box::grow(i32)`, `Box::volume() const`), picks that overload and
stays as it is when lines move; parentheses that are no overload's parameters are a call's and pick none. Where several
functions share one (each private to its file, overloads that differ by a constraint), the id is the function's place. `--line N`, or
`NAME:LINE` for one name of several, picks one of several declarations so named (overloads): the one whose name is
on that line, as `find` and `declaration` give it (`Box::grow:14`), else the one whose text holds it, so a use's
line from `references` names the function it is in. A place, `FILE.kpp:LINE`, is a name too, in every tool that
takes names: the innermost declaration whose lines (its comment's too) hold the line, so an error's or a search hit's
place names the function it is in (`body src/Box.kpp:18`); for `members` and `layout`, the class it is in. Its file is
a path from the project's folder (or from the current directory, on the command line), else the end of one when only
one file's path ends so (`Box.kpp:18`, `geometry/Circle.kpp:3`). No declaration's name ends in `.kpp`, so a place is
never `NAME:LINE`. An operator function is named as it is written, with or without
spaces: `Box::operator==`, `operator[]`, `operator()`, `Box::operator new`, `Box::operator bool` (a conversion's type
as its declaration writes it); `members` lists them among the methods. Tests, fixtures' tests, generators and suites are named as
written (`test BoxGrows`, `test Stacking::StartsWithBoxes`, `suite Stacking`), never by the functions the parser
writes for them, which no answer shows; a `--tests` build's renamed main is `main`. A friend class's declaration
(`friend class Train;`) names the class declared elsewhere: `members` lists it under `friends`, and it is no
declaration of that name.

Places are `path:line`, the path from the project's folder (the standard library's absolute). The exit code is 0 for
an answer, 1 for none (no such name, file or line: the message names the project's folder and branch and lists the
names most like it, or the declarations to pick from; for `A::f`, the `f` other scopes have, "did you mean
`TransportLinePages::applyChanges`") and 2 for a request the tool does not take. While the program has errors, an answer ends with a note: a
use in code an error leaves unresolved is not in it (`check` lists the errors).

### Which project

The program asked is the one of the project's folder: the current directory's, or `--project DIR`'s (build.kpp found
upward from it; DIR may also be a git worktree's name, of the repository the current directory is in: its entry's name
in the repository, its folder's name as `git worktree add` gives it). A checkout's worktree is another folder with a program of its own, so a session that edits a worktree
asks with that worktree's folder: `check`'s answer names the folder and its git branch (`checked debug with tests in
game-fix (branch fix)`), and so does the answer for a name the program has none of.
`outline` of a file that is not under the folder answers "outside this project (FOLDER)". Each project's queries are
answered by its own compile server.

### Templates and aliases

`members` of a class template gives its primary template's members and, under the class's line, its specializations
with their places; a name with a specialization's arguments as its head writes them (`members Pair<bool>`,
`members std::Atomic<SharedPtr<T>>`) gives that one's, and any other arguments (`Pair<i32>`, an instance) the primary
template's. `members` of an alias starts with what it is an alias of (`Flags is an alias of Pair<bool>
(src/Pair.kpp:28)`) and gives that type's, the specialization its arguments name when there is one. When the name
means several types (the program's `Pair` and `std::Pair`), the program's own is answered and the others are listed
under "also named".

### Several in one call

Every tool but `rename`, `replace`, `insertAfter`, `edit`, `path`, `type` and `check` takes several names (`find` several texts, `outline` several files), each
answered in turn as it would be alone, a blank line between. Each call of an agent's is a model turn that reads the
conversation again, so one call that asks for all it needs (`kpp query body Ledger::add Ledger::total`) costs less
than a call per name. A name that fails says why in its place, and the query fails (exit 1) only when all do.
`--line` is each name's that has no `:LINE` of its own; `find` heads each list with the number of names that match
its text when there are several. On the command line each word is a name, but for the words of one: `test
Stacking::Empty`, `Box::operator ==`, and words while a `<`, `(` or `[` is open.

### Reads and writes

Each use of a variable, a data member or a parameter is a write when it can change the value, and otherwise a read
(lsp.cpp, WriteFinder). A write is the left side of an assignment (`=`, `+=` ...), the operand of `++` or `--`, the
object of a call of a non-const member function or operator that has no const one of its name and parameter count
beside it (`push_back`, `clear`, a String's `<<`; not `operator[]`, `begin` or `find`, which a non-const object calls
to read as well), an argument bound to a non-const lvalue reference (`std::swap`'s; not a const argument of a
template's `T&`), `std::move`'s argument, and the operand of `&` unless it is const, compared (`&stack ==
&this.heldStack`) or bound to a pointer to const (a parameter's, a local's). A write to a member or an element of a
value writes the value too (`a.b.c = 1` writes c, b and a; `p->c = 1` and `p[i] = 1` read p), and so does a write
through the non-const reference a member function returns (`a.back() = 1`). A local non-const reference that is
written through writes what it was bound to, at the line it was bound (`i32& sum = this.boxes; sum = 0;`, a range
for's `auto& e`). A member initializer (`: radius(radius)`) writes its member. Every other use is a read: a
constructor's argument, a forwarding reference's (`T&&`), and a use whose iterator or pointer is written through
later (`std::sort(v.begin(), v.end())`).

`references` marks each line of such a name's uses `read` or `write` (a write when any use on it writes) and counts
the writes in its first line; `--access write` keeps the lines that write, `--access read` those that read, so a
line that does both is in each. `callers` notes `writes` on the functions that write it, and `--access` keeps the
functions with a write, or a read, among their uses. The language server's highlights show the same split.

### What holds a type

`references TYPE --as field` (Queries::holders) answers what holds a class, a struct or an enum instead of where its
name is used: the data members whose types have it, each marked how (`by value`, `pointer`, `reference`, `owning
pointer` for `T^` and `std::UniquePtr<T>`), also as a template's argument at any depth (`std::Vector<T*>`, marked
`elements: pointer`, `std::HashMap<ID, T^>`), through aliases, by file and line with the member's declaration; then the lambdas that
capture it by a capture written out (`[box]`, `[&box]`, `[&this]` in a member function of the class), with the
function each is in. What a default capture (`[&]`, `[=]`) takes is not listed, and the answer says so. The type is
the one named: a member that holds a base or a derived class of it is not listed. A function's parameter and result
types hold nothing (`std::Function<void(Box&)>`). It is one pass over the program's classes and lambdas for each
query, and nothing of it is kept.

### What a function can write

`effects FUNCTION` (CallQueries::effects) gives the data members and globals written by the function and by every
function it can call, at any depth, a line per class (globals first): its members written, each with the number of
functions that write it when more than one (`Depot: boxes (2), last`); `--functions` lists each on a line of its own
with the first function found to write it and that write's place. `--reads` adds those that are only read (after
`reads` on the class's line). A `thread_local` one and a function's static local are marked (`drains [static]`). The
walk is that of "Calls", over the uses in each function's code ("Reads and writes" says which use is a write). A write
through the reference a function returns (`tank.level() = 0`) writes what that function's returns name, an override's
too, also through a local reference and a cast. An argument a constructor of the object's class can take by a reference
that is not const is written, since the object may keep it. The functions
visited are freed with the answer. What the walk cannot see is said, never left out: calls through a function pointer
or a `std::Function` are listed as "calls it cannot follow (N)" with their places, since their target may write
anything; the functions reached that have no body in the program (imported C, built in) are listed by name. The answer
stops at `--limit` (200) data members and globals and counts the rest; `--depth N` follows no more than N calls from
the function (0: its own code) and counts the calls beyond.

`--sites` lists every write (and read) with its line and column and the path of what it writes from the first thing
named: `amount  written in Laboratory::drain  src/Passes.kpp:131:36  through this.target->tank.amount`. A local
reference, or a pointer nothing changes, is what it was given; a range for's variable is `[]` of its range. The path
starts at `this`, a parameter, a local, a global, a `thread_local` or what a function gives: whether two passes can
hold the same object is asked of that start and of `owners`.

### What can run

`effects`, `callees`, `path` and `reach` leave out what these rules exclude:

- `--assume EXPRESSION` (repeatable): the expression is true wherever the code asks it, and what that makes unreachable
  is left out. It is names joined by `->` and `.` (`CausalGroups::running->owner->platformPass`), a call without its
  arguments (`Pass::owns()`: whatever they are), `!`, a comparison with `nullptr`, `true`, `false` or an enumerator, and
  several of those joined by `&&`. A data member's name (`Machine::active`) is that of any object. The compiler's tree is
  followed in the order it runs: an `if` and `if` with a declaration, `!`, `&&`, `||`, `?:`, loops, a `switch` on an
  enumerator, what follows a `return`, `break`, `continue`, `throw`, a failing `release_assert` (an `assert` in a debug
  configuration alone, where it is code) and a call that cannot come back. Only what an assumption says leaves code out,
  never what the code alone seems to say (`bool done = false;`, a function that returns `false` everywhere). A local of
  a number, a pointer or an enumeration that keeps its first value is that value, unless a reference to it can leave (a
  constructor's argument, a `T&&`, a call through a value); a call of a function that is not virtual is what its returns
  give where the assumptions left one of them out and the rest agree, so `if (Pass::defer(...)) return;` ends the function
  where `defer` gives true. `*p` and `&x` are not `p` and `x`; two enumerators of one value (`Last = West`) are one. A
  function that calls itself through others gives nothing. Nothing is left out of a function with a label or inside a
  `for constexpr`. The answer notes an assumption no code reached asks, and code reached that writes what it is of.
- `--as CLASS`: the function runs on an object of that class, exactly. A virtual call on `this` runs that class's
  function, also in the functions called on `this` in turn. In a constructor and a destructor, the object is of the
  constructor's class with no `--as`, in their own code alone: a lambda written there, and what they call, may run on
  the whole object.
- `--types CLASS,CLASS...`: the objects there are, exactly of these classes (`+CLASS`: of it or any derived from it). A
  virtual call and a `delete` run what an object of one of them would; `--types-under BASE,BASE...`: only where the
  object's static class is one of these or derives from one, any other call running every override but those of the
  classes under them that are none of the classes given (no object of such a class is there to receive it). A call none
  can receive is listed.
- `--instantiation T=Inserter`: a template function's instances with that argument alone.
- `--lambdas`: a lambda is a function of its own, `FUNCTION::lambda#N` (the Nth written in it), listed with where it goes
  (`passed to Pass::defer (argument 1)`, `stored in this.onDone`, `called here`, `returned`). A call through a
  `std::Function` or a function pointer then also runs the lambdas and functions the program is known to put into that
  variable, through parameters, assignments and lists; it stays among the calls that cannot be followed, as there may be
  others. A template's variable is each instance's own: a parameter that holds a function pointer in one instance and a
  `std::Function` in another has, in each, what the program puts into that instance's (two calls that make the same
  instance share it).
- `--without-lambdas-passed-to NAME,NAME...`: a lambda written as an argument of these functions is not followed (it runs
  later); the answer counts them.
- `--cut WHAT`, `--cut-file FILE` (one a line; a `#` at a line's start or after a space starts a comment, so a lambda's
  id, `update::lambda#1`, is none): functions that are listed (by `effects` after its
  writes, as `functions cut, not entered`) and not entered, by name,
  by a pattern (`*::getDump`) or by a path (`src/Gui/`). A comma inside parentheses is an id's own (`Ledger::add(i32, i32)`),
  and an operator's `/` and `*` are its name (`Ratio::operator/`).
- `--cut-call "CALLER -> CALLEE"`: the calls of the callee in the caller's code are left out, and no other caller's. Each
  side is a name, a pattern or a path, as `--cut`'s; a lambda is named by its id (`update::lambda#1`, `update::lambda*`).
- `--types-at "CALLER -> BASE::FUNCTION = CLASS,CLASS..."`: the virtual calls of that function in the caller's code run
  what objects of these classes would, and nothing else.
  Both are lines of a `--cut-file` too (a line with ` -> `). The answer says how many calls each rule was about, and names
  a rule that was about none.

`reach NAME...` gives every function that any of the names can run, by depth, each with the call that reached it first;
`--effects` its writes too, and those of the functions named (`--reads`: and reads).

### Another revision

`--rev REV` answers `body`, `members`, `outline` and `find` from the files of a revision (a commit, a branch, a
tag), so another branch is read without a checkout. A file's text comes from `git show REV:PATH` and is parsed, not
resolved; no second program is loaded. `body NAME --rev REV` looks for the name in the file that declares it now,
by its qualified name as the file nests it, and, when it is not there (moved, removed since, another branch's), in
the files of the revision whose text has the name (`git grep`, at most 300 files); none: the answer says where it
looked. `members` at a revision are what the class's file declares there, with no inherited members and no
instantiations, and `find` gives the declarations the revision's files write (none the compiler adds); each says so
in its first line. `outline FILE --rev REV` is the file's outline there. A line (`NAME:LINE`, `--line`) is of a file
as it is now and is refused with `--rev`, as is `--inherited`.

`body NAME --diff REV` gives the declaration's text now against its text at the revision, as a diff's hunks (`@@
-then,count +now,count @@`, three lines around each change), with the lines added and removed counted; "no
difference" when it is the same, "new since" when the revision does not declare it. Of overloads, `--line` picks the
one now, and the one declared alike is taken there.

### Edits by name

`replace NAME` writes the declaration's file with a new text in place of the lines `body NAME` shows (the comment
above it too), and `insertAfter NAME` with a new text after the declaration's last line, so a function is changed
without reading its file. The text is `--text`, or `--from FILE`'s content, its lines as they are to stand in the
file (indented; for `insertAfter` an empty first line where one is to stand between), ended as the file's lines are.
The file is written (Queries::edit, with the writer `rename` uses) only when it is still as the program was checked
and parses with the new text; else nothing is written and the answer is why (the parse error's line and message).
The answer is the new text's line range (`replaced function Depot::note in src/Depot.kpp: lines 14-18 are now
14-19`), and the next query checks the file as written. An empty `--text` removes the declaration, its comment too,
and one of the empty lines around it where two would be left, or one after `{` or before `}` (`removed function
Depot::twice from src/Depot.kpp: lines 20-21`). Of several declarations so named, `--line` picks one; a file outside
the project's folder (the standard library's) is not written.

`edit NAME --old TEXT --new TEXT` changes one place in those lines instead of sending the declaration whole: `--old`
must be in them exactly once, as the file has it, and `--new` takes its place (none: the old text is removed);
`--old-from` and `--new-from` read them from files, for texts of several lines. Of several declarations so named, the
one `--old` is in is changed. Where `--old` is not there as written, it is looked for with its lines' leading
whitespace aside, as a text copied from an answer indented otherwise is: found once so, the new text's lines are moved
as far as the file's first line of it is from `--old`'s, and the answer says so. Else nothing is written, and the
answer says how many times it is there, or, when none, the first of its lines no line there holds and the line most
like it. It writes under `replace`'s checks and answers the lines changed (`edited function Depot::twice in
src/Depot.kpp: line 19 is changed`). The compile server is told of each file a query
writes, so the next query checks it, however soon after it comes. With `rename`, these are the tools of `kpp --mcp`
that are not read-only.

### Which tests run it

`tests` (Lsp/Queries.hpp, Queries::tests) gives the tests whose code uses the declaration, or calls a function that
does, at any depth: from its uses outward through the functions they are in (a use in a member's initializer is the
class's constructors', a constructor's uses are its constructions, an operator's its operators), stopping at a test
(a fixture's test, a generator) and never going through the test runner's code. A virtual function is reached
through its own calls and through those of what it overrides, which run it only for its class's objects: a test
that reaches it only through such a call is counted apart, with the call nearest to the declaration
(`UpdatableEntity::update running Inserter::update`), as every test that runs an update loop reaches every
override that way.

When there are more than `--limit` (50), the tests are given by suite (`Inserter 76 of 100`), after those whose own
code, or a function of their suite's they call, uses the declaration, each with its place: the tests a change to it
is checked by first. Of the tests too many to list, and of those through a virtual call, the ones whose code (or a
function of their suite's they call) names the class, the declaration's or one derived from it, are listed as the
likeliest to run it: code that runs for objects runs where a test made one. Through a virtual call, the class is the
override's when the call runs it for the same object (the declaration's class or one derived from it), or the
declaration is in no class. A use in a global's initializer, which runs before the tests, is a note.

Then the test runner's arguments that run them (compiler/src/tests.cpp, the runner's command line): a `--filter` of
each test's name, `Suite.Name`, `"> name"` outside a suite (the runner's `FILE > name`), `Suite.Generator.` for a
generator's tests, or `Suite.` when every test of the suite is there and the filter takes no other suite's test (a
filter matches a part of a name: `Area.` would take `BoxArea.Volume`); a run for the untagged suites and one for each
tag (`--tag slow`), each in as many command lines as it takes, up to 4 of 7,900 characters (cmd.exe takes 8,191);
past that the suites whole, and past that "run them all". The tests a filter takes besides are named. What the
compiler cannot tell is which objects a test makes: a coverage run with `--coverage-tests` ([design.md](design.md)
28) records which tests ran each place.

### The tests of a change

`tests --changed REV` takes no names: it gives the functions whose code the files as they are now change against
the revision (git's diff of the `.kpp` files, the untracked ones whole, not those a build wrote), then the tests that
reach any of them and the runner's arguments that run those, as `tests` of those functions would in one answer. A
line changed outside any function (a data member, a global's initializer) is named, and what reaches it is not
looked for; a changed file the program checked does not compile (another configuration's, a removed one) is named
too.

### Calls

`callees FUNCTION` (CallQueries::called over CallGraph::read) gives the functions it calls, each once with the
place of its first call: those its code names, those it runs without naming them, and what a virtual call can run: the
function, and its overrides in the classes derived from the object's static class (marked `an override of`): through a
base written by an alias too, and through a base that is a template's parameter where an instance of the template
derives from the class. A call
written with its class (`super::update()`, `Base::update()`) and one of a function that is not virtual run that function
alone. A lambda's code is part of the function's it is written in, unless `--lambdas`. A template's code is that of its
instances: of the one a call's arguments and object say, else of all of them. An explicit specialization
(`template<> Filter Signal::value<Filter>() const`, a class template's member's too) is a function of its own, which a call of
its arguments runs in the template's place; where the arguments are not known, both are listed. The body of a `for constexpr` and the
pattern of a pack's expansion or of a fold are read for each element. A class written in a function has functions of its
own, which a virtual call can run too; written in a template, it is one in each instance.

What runs unnamed is read from the types (CallGraph::Reader): operators and conversions (a condition's, an argument's, a
comparison's operand's), the constructor of each object made (a variable, an argument given by value, a temporary, a
returned value), the default arguments of a call, a range for's `begin`, `end` and its iterators' operators, and the
destructors of locals and temporaries at their scope's end. Where a class writes no constructor, assignment, comparison
or destructor, those of its bases and data members are listed in its place, as they are for one written `= default`. A
constructor runs its members' and bases' constructors, and, when it throws, their destructors; a destructor those of the
members and bases after its body. An owning pointer's destructor (`T^`, `std::UniquePtr<T>`) and a `delete` run the
object's, and for a class with virtual functions those of its derived classes (marked `a delete of`).

What the compiler cannot tell is listed apart with its places, never left out:

- `calls it cannot follow (N)`: through a function pointer or a `std::Function`. The functions and lambdas the program
  puts into that variable, data member or table are listed as callees (`a value called at`); there may be others
- `places whose types are not known (N), where a call may be missing`: a part of a template no instance's types say
- `virtual calls that no object of the types given receives (N), left out`: with `--types`

Not listed: what a failed `assert`, a failed allocation, a bad cast and a destructor that throws run, the destructor of an
exception (what catches it destroys it), and what makes the globals before `main`.

`--depth N` follows N calls from it (default 1, its own code's), each function under the depth it is first reached at with
the function and place of that call; the calls beyond the depth are counted. `--limit` (200) cuts each list. `--sites`
lists every call instead, with its line and column and its object's path (`on this.machines[]`).

`callers FUNCTION --runs` (CallQueries::callers) turns it round: every function of the program and its libraries whose
code runs it, with how when it does not name it (`(destruction)`, `(stored)` for a call through a value it is put into).
The first such query after a change reads the whole program's calls (some seconds on a large one); the compile server keeps
them for the next.

`path FROM TO` gives one shortest chain of calls from the first function to the second, by the same walk: each function
under its file with its line and the line it makes the next call at (`calls at 907`; with the file when that is
another), in order, a file heading each run of them; a virtual call reaches every override. A chain goes through one instance of each template, whose arguments follow
its name (`std::makeUnique [T = Simulation]`). When there is none, the answer says so and how many functions
the walk reached; a chain through a call it cannot follow is not looked for.

### What owns a class

`owners CLASS` gives the data members and globals that hold it by value or by an owning pointer (`T^`,
`std::UniquePtr`, `std::SharedPtr`; a library container's elements too, and what a template's instance holds in its data
members, `Slot<Gem>`'s `T item`), then those that hold their classes, by depth, up
to the classes no data member or global owns, which it names. An owning pointer to a base owns an object of any class
derived from it (`Laboratory as Machine`). `references CLASS --as field` lists what merely points to it. One pass over the
program finds every class's holders, so several names in one call cost as one.

### What changed

`changed --since REV` gives the functions whose code, and the classes whose own lines, the files as they are now change
against a revision, and the lines changed outside both. A revision's files are not resolved, so it cannot tell a function
whose text is the same and whose calls now run another overload or override.

`changed --stamp FILE` writes a mark of each function's tokens, of what it calls, reads and writes, and of each class's
data members and bases. `changed --since FILE` with such a file gives the functions whose code changed, those whose
calls, reads or writes resolve otherwise with their code as it was, the classes changed, and what is new and gone;
comments and moved lines change nothing. With `--stamp` too, it writes the next one; where that is the file
asked against, the stamp it replaces is kept beside it (`FILE.before`) for the rest of a cut answer. A file that holds something else
than a stamp is not written over, and a stamp that is cut short is refused.

### Records

`--format jsonl` answers with one JSON object a line, every item and no `--limit`, for a script: a changed sentence in
an answer breaks nothing. `record` says what an object is, `of` which name it answers when the query has several, `id` is
a declaration's stable id, `file`, `line` and `column` a place:

- `function` (`effects`, `callees`, `reach`, `graph`): `id`, `name`, `kind` (`lambda` with `in` too), `file`, `line`,
  `endLine`, `depth`, `from` (the caller that reached it first), `cut`, `body` false for one without a body here,
  `builtin` for one no file declares, `instances` (a walk's): the instances of a template it was read as, each by its
  arguments (`F = Order::lambda, It = Item*`), absent where it is no template's or was read as all of them. A template's
  instances are one function: a chain of `from` may join two of them; the `call` records keep them apart
- `call` (`callees`, `graph`): `from`, `to`, its place, `how` (`call`, `operator`, `construction`, `conversion`,
  `destruction`, `lambda`, `stored`, `named` for a function named without a call), `overrides`, `deletes`,
  `through` (a graph's: the library's function that makes the call),
  `receiverClass` (the object's static class), `object` (its path) and `root` (`this`, `parameter`, `local`, `global`,
  `thread_local`, `result`, `other`), `goes` (a lambda's); in a walk's, `fromInstance` (the instance of `from` whose code
  has the call) and `instance` (the one of `to` it runs), each absent for every instance
- `write`, `read` (`effects`, `reach --effects`, `graph`): `in`, `variable`, `storage` (`member`, `static`, `global`,
  `thread_local`), its place, `path` and `root`
- `unfollowed`: `in`, its place, `why`: `function value` (a call through one), `untyped` (a place whose types are not
  known), `no type` (a virtual call no object of the types given receives)
- `declaration` (`body` with `text`, `outline`), `use`, `unresolved`, `field`, `capture` (`references`), `derived`,
  `override` (`implementations`), `owner`, `unowned` (`owners`), `changed`
- `note`, `error` (of one name of several), `end` with the counts after a walk, and `next` with the `cursor` of a cut
  answer's rest

`graph` over the program's files has no records of the library's functions, so what their code runs of the program's (a
container's elements' constructors, destructors and operators, a lambda given to an algorithm, with `--lambdas`) is a `call`
of the program's function whose code calls the library, at that place, `through` the library's function that makes it, by the
instances the place says. What a `std::Function` holds is not followed from the library's code: its call is `stored` where the
program makes it.

### Types and layouts

`type FILE:LINE` gives the types on a line as the compiler resolved them: of each `auto` local declared there, and of
each call made there (a written operator's, an index's and a call operator's too) with the function its overload
resolution chose. `type FILE:LINE EXPRESSION` gives the type of the expression written so on the line, spaces aside,
and the function it calls. A type is written as kpp writes it (`i64`, `const Amount&`, a specialization's class with
its arguments, `Pair<bool>`); a template's own code has no types to give, its instances do.

`layout NAME` gives a class's or struct's size and alignment in the configuration checked, then its parts in their
order in memory: its vtable pointer, its bases and its data members, each with its offset, its size and the bytes of
padding after it. It is the front end's layout, the one the code generator's is checked against. A template's
instance is named with its arguments (`layout Pair<i32>`, through an alias too), and it must be one a data member, a
global or an alias of the program has: the answer for any other lists those.

### What a check changed

`check` lists one error of a message as `path:line:column: severity: message`. Several places of one message (one
mistake that breaks many) are the message once with their count, then their places under their files, at most 5 of a
file (the rest counted); the message's last `(in FUNCTION)`, which names each place's function, goes with each place,
and a note under the error it follows. The project's own files come before the standard library's, and the messages
with a place in the project first. At most 200 places are listed.

`check --since-last` answers what changed since the same client's last `--since-last` check: the errors and
warnings that are new (grouped as `check` groups them), the lines of those that are gone by file, and how many are as before (one that only moved to
another line is as before). The client's first such check answers as `check` does. Each `kpp --mcp` server is a
client of its own; `kpp query`'s runs share one unless `--client NAME` names another. The compile server keeps the
lists of the last 16 clients.

### Long answers

`--max-chars N` (kpp --mcp's `maxChars`) cuts an answer at the end of the line where it would pass N characters, and
it then ends with `next: CURSOR (M more lines; the same query with cursor CURSOR gives them)`; `--cursor CURSOR`
(`cursor`) gives the same query's answer from there. A cursor is `LINE@MARK`: a line of the answer and a mark of that
line's text and the two before it (their leading line numbers left out), so nothing is kept between the two queries.
Where an edit in between moved those lines, the cursor resumes where they are now (the nearest, when the same lines
repeat); where they are gone, it is refused. A cursor of a line alone (`LINE`) resumes at that line. `kpp --mcp` cuts at 20,000
characters unless a call gives `maxChars`.

### Rename

`rename` (Queries::rename) renames as the language server's rename does ([editors.md](editors.md), "Rename";
lsp.cpp, renameEdits, which both use) and refuses where it refuses, naming the place from the project's folder.
Its edits are written to the files, each file only when it is still as the program was checked, else none
("changed since the program was checked: ask again"); the next query checks the renamed files. A class or enum
whose file is named after it ([code-style.md](code-style.md)) keeps the file's name, and a note says to rename the
file too. Another note names the lines the rename made longer than 130 characters, the style's limit, numbered as
the files are written now (a line that was longer already is not one of them). `kpp --mcp`'s rename, replace and
insertAfter are the tools that are not read-only, and their annotations say so.

### A class's overview

`body` of a class or enum of more than 60 lines (Queries::body and foldMembers) gives its text with its
comments, data members and one-line functions as written, and each function written over several lines as
one line: `N-M`, its signature's last line as written, `{ ... }` (`: ... { ... }` for a constructor's initializers)
and its number of lines. A nested class or enum is shown so too, or as one line `N-M class Archive { ... }` when
that still leaves more than 30 lines; a data member of more than 3 lines (a table's initializer) is its first line
and `...`. A note ends it: `body CLASS::NAME` gives a member folded so, with the comment above it, and `--full` the
whole text. `body` stops at 400 lines unless `--limit` asks for more, and says how many are left. `members` stays
the index without the code: each member on a line, by kind.

`body` numbers a declaration's first line, every tenth line (`830 `), each fold (`N-M `) and the line after one:
enough to count to any line, at a tenth of the tokens a number on every line takes. An edit goes by text, not by
line.

### Part of a declaration

`body --match REGEX` (an ECMAScript regular expression, Queries::cutLines) gives only the lines of the declaration's
whole text, its comment's included and none folded, that the expression matches a part of, with `--context N` lines
before and after each (2 unless given), each line with its number and `...` for each gap between them. `--lines
FIRST-LAST` (or one line) gives the file's lines in that range that the declaration is written on, all of them, or
with `--match` those it matches. A declaration with none says so in its place: `none of its 12 lines matches`, `none
of its lines is in 1-5: it is on lines 77-84`. Neither goes with `--diff`; with `--rev` they cut the text there.

## Answered by the compile server

A query is a request of kind 3 to the compile server of the project's folder and the cell's options (server.cpp,
queryThroughServer; lsp.cpp, answerQuery; [compile-speed.md](compile-speed.md), "The compile server: protocol"),
started first when none runs. The server checks the program as the language server does (buildInThisProcess, kept
between queries): when no input changed since the last query, the check replays and the kept program and its indexes
are used as they are; else the program is checked again, incrementally. So every answer is of the files as they are
now, with no editor and no saving to wait for, and the next answer costs the query alone. The client's environment is
an input, each variable of it, as for a build: a query from another environment (`kpp query` in a shell beside `kpp
--mcp`) is checked again, and when that check finds no file changed, the program and its indexes are kept too.

The first query of a program checks all of it (a program of a million lines: up to a minute); each next one checks
only what changed since. The server exits after an idle hour, as a build's does (`kpp --stop-server` in the project's
folder ends it at once, with the project's other servers; `kpp --stop-all-servers` every project's). With `--no-server`, or when no server can be reached (the client says why), the query checks the program in
its own process.

## For an agent: kpp --mcp

`kpp --mcp [--project DIR] [--target T] [--configuration C] [--set NAME=VALUE] [--no-server]` (lsp.cpp, runMcpServer)
serves the tools of one cell as a Model Context Protocol server, which an agent starts in a project's folder (or with
`--project DIR` for the project at or above DIR, as a worktree's `.mcp.json` names the worktree) and asks on stdin
and stdout, one JSON-RPC 2.0 message a line (the protocol's versions 2024-11-05 to 2025-11-25 alike: tools alone,
answering text). `initialize` tells the agent when to ask the tools (before a text search and before reading a file),
the order of a change (outline, body, edit, check with sinceLast, tests with changed) and what each tool stands in
for (its instructions, at most 2000 characters, naming every tool). `reach`, `owners`, `changed` and `graph`, whose
answers a script reads, are `kpp query`'s on the command line alone. A walk's rules are described at `callees` and named
at `effects` and `path`. `tools/list` gives each tool, its description
starting with a sentence of when to ask it, then only what a call needs (every session holds the whole list, and the
agent sees each answer's form in the answer; the rules behind the answers are this page's), with its parameters as a
JSON Schema, each in a phrase with its default, with kpp query's option names:
`texts`, `names` and `paths`, lists of strings, of which one string is taken as one, and one string that is a JSON list
of strings (`"[\"Box\"]"`) as that list; rename's `name` and `to`;
replace's and insertAfter's `name`, `text` and `from`; `line`, `limit`, `what`, `inherited`, `filter`, `full`,
`access`, `as`, `rev`, `diff`, `only`, `format`, `reads`, `functions`, `sites`, `depth` and `changed`; the rules `assume`, `types`,
`typesUnder`, `instantiation`, `lambdas` and `withoutLambdasPassedTo`; reach's `effects`, `cut` and `cutFile`; graph's `under`; `since` and `stamp`; edit's `name`, `old`, `new`, `oldFrom` and `newFrom`;
type's `place`; check's `sinceLast` and `client`; `maxChars` and `cursor` on every tool that writes no file. A parameter
is also taken by the names agents guess before they read the schema: `name` for `names`, `path`, `file` and `files` for
outline's `paths`, `query`, `text`, `name` and `names` for find's `texts` (kpp query's `--file` too). On every tool,
`project` is left out for the server's own project, the folder it was started in, which `check`'s answer names (a worktree
session's server is its worktree's); it is given only for another project: its folder (absolute, or from the server's)
or a git worktree's name, whose program that call asks: its own compile server answers,
started when it has none, and this server's project stays as it is (with `--no-server`, or when no server answers,
the one program this process keeps becomes that project's, and the next call's project is checked whole again).
Each `tools/call` is a query of the cell,
answered as `kpp query` answers it: through the compile server, which keeps the program for the next call and for
the next session's, or with `--no-server` in this process, which keeps it between calls. The answer is the text
`kpp query` prints, with `isError` where it exits with 1 or 2 (no such name; an argument the tool does not take, of
another type or not among its values, said so that the agent can correct it). An unknown tool is error -32602, a
method other than `initialize`, `ping`, `tools/list` and `tools/call` -32601, a line that is no JSON -32700, one
that is no request object (a batch) -32600; notifications are not answered.

Claude Code starts it from a project's `.mcp.json`, which `claude mcp add --scope project kpp -- kpp --mcp` writes;
`command` is the kpp to ask, one on the PATH or its full path:

```json
{"mcpServers": {"kpp": {"command": "kpp", "args": ["--mcp"]}}}
```

## Tests

compiler/tests/query: `queries.txt` is a session of `kpp query` command lines on `project/` (every tool, names of
each kind, a test, a fixture's test, overloads, code the debug configuration does not compile, a template no
instance uses, an edit that adds an error and one that fixes it, another directory, another client's environment
and an edit made then, the release configuration, several names in one query, a class's overview, part of a declaration (match, lines), a friend class, another project by
`--project` and from its folder, a file outside the project, an outline to a depth, a class of 92 members counted, a
filter that matches none, letters at words' starts, a template with two specializations and aliases of it, a member
another class has, a variable's writes beside a place that resolved nothing, operator functions of each kind,
what a function writes through its calls, what holds a type, a revision's text and a diff against it (`commit TAG`
makes the copy a git repository), edits by name, the tests of a change, callees and paths, what can run in a pass
(Passes.kpp: each rule), records, owners, types and layouts, a
cut answer and its cursor,
the requests the command line refuses), each answer as `queries.expected` has it. `run_query.py` runs it through the
compile servers and again with `--no-server` (each query in a copy of its own), and both must answer alike
(run_tests' `query`; Linux CI's "code queries" step). `mcp.jsonl` is a session of messages to `kpp --mcp`
(initialize, tools/list, calls of the tools, of several names too, of another project and of a folder that is none, a cancelled request's notification, an edit and checks since the last, the new tools, a cut answer, arguments the
tools refuse, an unknown tool and method, a newer protocol version, a line that is no JSON, a message with no method,
an answer to no request, a batch), sent one at a time, each followed by a ping whose answer ends what the server
wrote back to it; `mcp.expected` has each line and those messages, and the session runs through the compile servers
and with `--no-server` alike. `--update` writes `queries.expected` and `mcp.expected` from a run.
