# kpp in editors

IntelliSense comes from one place: the compiler's language server, `kpp --lsp`. It speaks the Language Server
Protocol over stdin and stdout, so any editor with an LSP client can use it. This page has what the server does and
the setup for each editor. For building and debugging from an IDE, see [build.md](build.md), "Project files for an
IDE", and [debugging.md](debugging.md). The same answers by name, for an agent or a script, are `kpp query` and `kpp
--mcp` ([code-queries.md](code-queries.md)).

## The language server

- **Launch.** `kpp --lsp` (in a checkout: `compiler\build\kpp.exe --lsp`), with no other arguments. `--stdio`, which
  vscode-languageclient adds, is taken; `--pipe`, `--socket` and `--node-ipc` are refused. The log goes to stderr;
  `--lsp-log FILE` writes it to a file too, and with `KPP_LSP_TRACE` set it names every message the editor sends. A
  check that fails with no diagnostic (an option the build does not take) is shown as a `window/showMessage` error,
  once per failure. The standard library is found next to the compiler, as for builds.
- **Project.** The client's root (rootUri, or the first workspace folder) is the starting point. The server walks up
  from it to build.kpp, as `kpp` does, and checks the sources build.kpp describes, in one cell (below). With no
  build.kpp, every `.kpp` file under the root is the program, as for `kpp DIR`. `kpp --lsp OPTIONS SOURCES` checks
  exactly those. A check always adds `--quiet --diagnostic-columns --check` and the standard library; `--exe`,
  `--emit-llvm` and `--server` given are left out (logged).
- **Positions** are UTF-16 columns, the protocol's default.

### initializationOptions

Every key is optional:

```json
{ "configuration": "debug",
  "target": null,
  "settings": { "SDL3": "C:/libraries/SDL3" },
  "buildFile": "C:/project/build.kpp",
  "keptCells": 4 }
```

- `configuration` and `target`: the cell (below). `target` is one of build.kpp's executables; `null` checks every
  executable's sources and exclusions together, with the first one's options. `executable` is read as `target` too.
- `settings`: build.kpp's settings, the `kpp --set` values.
- `buildFile`: a build.kpp to use instead of the walk up.
- `keptCells`: how many cells keep their program (4 by default; a program of a million lines takes about 6 GB a
  cell).
- `inactiveRegions` and `semanticColors`: for a client that cannot name a capability ("Inactive code", "Colors").

`workspace/didChangeConfiguration` with `{ "kpp": { the same keys } }` makes the server describe the project again.
So does saving build.kpp.

### Cells

The code is checked in the context of one cell, a target and a configuration of build.kpp's (`projectCells`,
compiler/src/Project/Project.cpp): the one selected in the editor.

- `kpp/cells` (request, no parameters) answers
  `{ "cells": [{ "target", "configuration", "visualStudio", "libraries": [{ "name", "unscoped" }] }], "active": { "target", "configuration" } }`:
  every target in every configuration, in build.kpp's order; `visualStudio` is the configuration's name in the
  generated Visual Studio files (`Debug`); `libraries` the kpp libraries the cell uses, each scoped (its names are
  `NAME::x`) or unscoped ([design.md](design.md) 16). Without a build.kpp the list is empty and `active` null.
- `kpp/selectCell` (request) `{ "target", "configuration" }` makes that cell the checked one and answers with it, or
  with an error (-32803) naming what build.kpp has; the cell then stays as it was. `configuration` may be a Visual
  Studio solution configuration: `Debug|x64` is matched by the part before `|` against `visualStudio`, any case.
- `kpp/activeCell` (notification from the server) `{ "target", "configuration" }` after each switch, the first
  check's cell too: for a status bar.
- What the clients send: VS Code the settings `kpp.target` and `kpp.configuration` (didChangeConfiguration), which
  its status-bar picker on `kpp/cells` sets; Visual Studio's extension its active solution configuration and
  startup project, with `kpp/selectCell` when either changes; other editors the same settings, or `kpp/selectCell`.
- A file opened (`textDocument/didOpen`) that the checked cell does not compile, while another target's cell in the
  same configuration does, makes that cell the checked one (`kpp/activeCell` tells the client): a test file opened
  while the program is the startup project is checked in the tests' target. Only on opening a file, never on a
  request, so that files of two cells side by side do not switch it back and forth; a file every cell compiles keeps
  the cell, and the client's next `kpp/selectCell` chooses again.

Switching does not restart anything: the checked cell's kept build is parked (`takeKeptState`, main.cpp) and the new
cell's put back (`putKeptState`), so a switch back to a cell checked before is incremental. At most `keptCells` are
kept, the least recently used dropped. A cell's kept build is used only for the arguments it was made with: a change
of `settings` or of what build.kpp describes checks it from scratch. The open documents' unsaved texts stand in every
cell.

Hover on a `config::` name says which cell's value the code sees and who set it (a config constant has no definition
in the sources: the configuration writes it). On a library's option ([build.md](build.md), "Library options") it
gives the value, who set it, the default (or "required"), the type, the allowed values and the description, from
build.kpp's description of the cell (`ProjectCell::options`); with every target checked, the options of all of them.

### How it checks

After every change, once no other message is waiting, the program is checked with `--check`: every error a build
reports, codegen's included, and nothing written. Codegen is part of it because the checker's type errors
(`i32 n = "s";`, a member that does not exist) are codegen's. Each check is a build of the kind a compile server runs
([compile-speed.md](compile-speed.md), "The compile server"), in the language server's own process (server.cpp,
buildInThisProcess), its output captured instead of printed: kept for the next check, which follows the edit
incrementally where the compile server can, an edit with errors or a body that does not parse included. An edit
inside function bodies parses and walks its file again and emits the edited functions again in codegen's kept
session; a check writes no module's text (`CodegenOptions::assemble`) and checks only the class instances made since
and those whose checks read what the edit changed (`forgetInstanceChecks`). A check stops at the front end's errors
when there are any, and codegen's show once they are fixed (Driver/FrontEnd.cpp, reportResolve;
tests/checkerrors.ps1): codegen's kept session is left as it was, and the next check that generates code emits what
every edit since changed, so typing through an error never generates the whole program. A name declared and never used
(a local being typed) is the exception: codegen fails at nothing of it, so it runs beside such errors and its own show
with them.

The language server keeps a program of its own rather than asking the build's compile server, which is keyed by
arguments that include `--exe` and serves one client at a time: a check would wait behind a build's clang and link.
Queries read the kept program under the lock a build takes (`withKeptProgram`, main.cpp).

- **Unsaved buffers.** An open document's text stands for its file (`setFileOverlay`, source.cpp: `readFile` gives
  it instead of the disk's); closing it brings back the file on disk.
- **Test code is checked.** When the program's own files (not the standard library's or a library's) have a test or
  a suite, the cell is checked with `--tests` (a library's cell has it already), so a test body's names have their
  errors, colors, hover and navigation (`g.check(3)` in a test is a method). The first check of such a cell runs again
  with it (`testsChanged`, lsp.cpp; ParsedFile::hasTestCode); once no test is left, it is checked without. A test
  declaration alone (`test void helper()`) does not count. The editor sees the code as a `--tests` build does:
  `config::tests` is true, `when (config::tests)` code is active, and an error in main still names main, which such a
  build renames for the test runner's. A name the parser made in the test machinery (a suite's registration) sits at
  the place of the token it was made from and is no occurrence.
- **Diagnostics** are published per file (`textDocument/publishDiagnostics`, source `kpp`) when they changed, and
  cleared when gone, also for files the editor has not opened. Such a file goes by a URI in the editor's style, taken
  from the first file URI it sends: VS Code's `file:///c%3A/dir`, Visual Studio's `file:///C:/dir` (.NET Framework
  reads the first as the path `/c:/dir`, another document than `C:\dir`). A file's diagnostics are cleared under the
  URI they were published under, also when it goes by another one since (tests/lsp/reopened). `--diagnostic-columns`
  adds the column where the error's maker knows the token: parse errors and the resolver's checker errors
  (`path:line:column`), whose range is the token. Codegen's errors carry the line only: their range is the line's
  text.

### Errors as you type

A check runs on the message thread, so what the editor sends meanwhile waits, and an editor sends requests after
each key (Visual Studio codeAction and documentHighlight as the caret moves, its extension semanticTokens after each
check). The server checks only the last state of the text (lsp.cpp, the main loop):

- A request that reads the program, when a document changed since the last check, first takes every didChange queued
  behind it (`takeQueuedChanges`, up to the first didOpen, didClose, didSave, configuration change, kpp/selectCell or
  shutdown), so that one check covers them. The requests in between stay queued and are answered from that check's
  program.
- A caret request (documentHighlight, semanticTokens, foldingRange, documentSymbol: `answeredFromLastCheck`) is
  answered from the last checked program while newer text waits, and is never the reason for a check; the next caret
  move, or the request after the next check, brings the newer answer.
- A request whose `$/cancelRequest` is queued behind it is answered as cancelled (-32800) without a check.
- A request that does not read the program (a code action, the cells, what the server does not support) never waits
  for a check.

The check's log line says how many changes it covered and how many requests were answered from the last check or
cancelled since. tests/lsp/queue runs with `--read-input-first` (every message queued before the first is handled),
which makes this deterministic in a transcript.

### What it answers

The requests read the kept program: every name's `resolved` declaration and every declaration's own name, found by
token (`occurrencesIn`, one walk of the file, cached until the next check), also the names in a declaration's
`when (...)` condition. `kpp --lsp` logs each request's count and time.

| Request | Answer |
|---|---|
| `textDocument/hover` | the declaration as written (to its body or initializer; a type alias's type; a later declarator's own text, `i32 height` in `i32 width = 1, height = 2;`), its kind and qualified name, an expression's type, and the declaration's comments: the `//` lines and `/* */` or `/** */` blocks right above it (above its template header, attributes, `extern "C"`; no empty line between, none on the line of the code before them), and the comment after it on the line where it ends when it is written on that one line or the comment is marked as its (`/**<`, `///<`, `//!<`), without their marks; a definition with none has its declaration's (tests/lsp/comments). On `sizeof(T)` or `alignof(T)`'s keyword, its value (`sizeof(Big) == 144`), from the layouts the check's code generation gave the classes (none while errors stop code generation, or in a template where T has no value); on `static_assert`, whether it holds or fails, with a comparison's operand values (`fails: sizeof(Big) <= 256 (320 <= 256)`) (tests/lsp/constants). On `config::` names and library options, see "Cells". Markdown to a client that names it, plain text to the others |
| `textDocument/definition` | a class's definition, a member function's or a static data member's out-of-line definition, else the declaration; on `This` (alone or as `This::`), the class or enum it names; on a class's name in a construction (`RidingState(direction)`, `T{a}`, `new T(a)`), the constructor overload resolution gives it, when the class declares one. In a file with parse errors (a line being typed), a name the check resolved nowhere is looked up by its spelling as completion looks it up (`A::B::name` among the scopes so named), each overload of a function so named (tests/lsp/scopes, tests/lsp/incomplete). On a name in an audience's list (`private(Belt::drop, Crane)`, design.md 15), the functions or the class it names; hover, references and rename take it as any name of theirs (tests/lsp/lists) |
| `textDocument/declaration` | a definition's in-class declaration |
| `textDocument/implementation` | on a class, its derived classes through every level; on a member function, its overrides in them (a function of its name and number of parameters, at its definition); on anything else, its definition |
| `textDocument/typeDefinition` | the class or enum of a name's type, pointers, references and a `T^`'s UniquePtr taken off |
| `textDocument/references` | every name in the program resolved to the declaration or its other declarations; an index of all files made on the first request after a check, on all threads. A virtual function's are also those of what it overrides and of what overrides it (a call through the base is listed on an override), not a sibling's or an overload's. A constructor's are also the constructions overload resolution gives it (`chooseConstructor`, the rule codegen uses), written with the class's name or none: `T x(a)`, `T x{a}`, `T x = a`, `T(a)`, `T{a}`, `new T(a)`, member and base initializers, an argument's, a return's and an assignment's conversion; a construction in an instance's body (a library's `new T(forward<Ts>(values)...)`) is shown at the name the program's own code called to ask for the instance (`emplace`, `makeUnique`, `emplace_back`: InstanceRecord::rootFile). An operator function's are the operators that call it (`a + b`), a conversion operator's the conversions it makes (`i32 n = object`, `if (object)`); a destructor's, its name's (no implicit destruction). A copy or move counts only for the copy or move constructor itself. A class or enum a union enum class's alternative holds (`{Move, Pos}`) is also used where that alternative's creator is called (`Action::Move(1, 2)`), not where a function of that name the union declares itself is (tests/lsp/constructors, tests/lsp/references, tests/lsp/unions) |
| `textDocument/documentHighlight` | the name's declarations and uses in its file: the declarations and the uses that can change a variable's, data member's or parameter's value as writes (kind 3), the other uses as reads (kind 2), by the rule of [code-queries.md](code-queries.md), "Reads and writes" |
| `textDocument/documentSymbol` | the file's outline: namespaces, classes and their members, enums, functions, variables |
| `workspace/symbol` | every declaration outside function bodies, exact names first, then prefixes, substrings and the query's letters in order; 200 at most |
| `textDocument/foldingRange` | braces over more than one line, runs of two or more `//` comment lines |
| `textDocument/completion` (`.`, `>`, `:`) | after `.` and `->`: the members of the class the expression before is (names, calls, indexing and `this` chained; its bases' members after its own), each with its declaration as the detail; right after `this`, only what an object names (data members and member functions, not statics, nested types or aliases). After `X::` (or `A::X::`, matched as written): the names declared in X, a function declared only by its definition outside the namespace among them, and when X is a kpp enum (a typed union's Tag, or an alias of one) its enumerators and static built-ins (count, values, fromStr, UnderlyingType); after a value of an enum's `.`: its instance built-ins (str, enumeratorName, isValid) alone; the compiler's own names (`__tag`) never; a built-in's detail is its declaration as written (`static std::Optional<E> fromStr(const char* text)`). After `This::`, the enclosing class's or enum's statics, nested types and enumerators (an unscoped nested enum's too), its bases' after its own. Else the function's parameters and locals declared before, its class's members, and the top-level names starting with what was typed (300 at most, `isIncomplete` past that). A token that starts at the caret is after it: `RidingState::\|)`, the `)` an editor closed the call with, is completed as `RidingState::` (tests/lsp/members, tests/lsp/enums) |
| `textDocument/signatureHelp` (`(`, `,`) | the overloads of the function called (a member after `.` and `->`, a scope's after `X::`), each parameter's range in the label, the argument the cursor is at |
| `textDocument/prepareRename`, `textDocument/rename` | "Rename" below |
| `textDocument/codeAction` | "Quick fixes" below |
| `textDocument/semanticTokens/full` | "Colors" below |

Not done: an operator has no name token, so it is not found by position; completion and signature help look a name up
from its nearest resolved spelling before the cursor, the enclosing class and the top-level names, not with the
resolver's own lookup (a using-directive's names are missed).

### Names in a template's own body

The resolver leaves unresolved in a template's own tree the names that wait for its arguments, also ones that do not
depend on them in the end (`SerialiserHelper<Serialiser>::save(this, value)` in the member template
`Serialiser::operator<<`, `SerialiserHelper` too); each instance's copy (InstanceCopier) resolves them. A file's names
(go to declaration and definition, hover, references, highlights, semantic tokens) take such a name's meaning from the
copies of the file's nodes (GlobalScope::forEachInstanceCopy) where the original tree has none and every copy agrees
(two instances' copies of one declaration, a local or a class template's member, are one). Where the instances call
different overloads of one function, go to declaration and definition list each of them, hover shows the first and
says how many there are, and references count the call as the first's. A name meaning one thing in one instance and
another in another (`v.describe()` for an Apple and a Pear) means none, and a template with no instance shows nothing
(tests/lsp/templates).

### Rename

Rename never misses a use silently. Every identifier spelled like the old name in the program's own files must be
accounted for: a name the compiler resolved to the declaration (or to one of its other declarations; a class's
constructors and destructor count as the class), a qualifier naming it (`Shape` in `Shape::area`, `Shape::count = 2`
too, `this.Shape::area()`, `Shape::Alias::value` through an alias), a constructor's member initializer naming it (or
naming a base of a base), the same names in template instances' copies; or a name resolved to something else, which
is left alone. A union enum class's alternative is one name with the creator the parser writes for it: renaming its
tag (`Action::Tag::Move`, at the alternative or a use) or a call of its creator (`Action::Move(...)`) renames both,
every creator call included, and the tag's references list the creator's calls; a function of that name the union
declares itself keeps its name (tests/lsp/unions). `This` is a keyword, not the class's name: renaming a class leaves
each `This` as written, and a rename started on it is refused ("rename Shape at its name"); through `This::count` the
member renames as through `Shape::count`.

A name the compiler did not resolve (a template's dependent name with no instance), a token that means the declaration
in one instance and something else in another, or a use in the standard library makes the rename an error that names
the place. It is refused too for an imported C or a standard library declaration, a constructor, destructor or
operator, a virtual function (its overrides would keep the old name), C linkage, a new name that is no identifier or is
a keyword, one of several functions that an audience's list names in one name (`private(Belt::drop)`, which would keep
the old name for the others), and a new name that would change what another name means: a member the class or a base
already has, a name used anywhere in a local's function, and, for everything else, any declaration outside function
bodies so named (one global scope). The edits are returned, not applied: the editor applies them, and the next check is
the build that confirms them. The rename covers the checked cell's program only: a target the cell does not build (a
program's tests beside it) keeps the old name, so rename in a cell that builds every user.

**Onto an existing member, a rename merges.** When the new name is the one member so named in the class and its
bases, a function of the same type (parameters and return), constness, volatility, reference qualifier and
staticness, neither function a template, virtual or under a `when`, and no derived class declares the name, every use
of the renamed function names that member and its declarations are removed (a whole line when nothing else is on it,
its line break too; `mergeInto` and `declarationSpan` in lsp.cpp, tests/lsp/merge). Another member so named is
refused, saying why (overloaded, not a function, another signature, a derived class's).

### Quick fixes

Quick fixes come from the diagnostic's message, so the compiler states each fix once, for the command line and the
editor alike. A mechanical error ends, before any parenthesized note such as `(design.md 8)`, with one of two
clauses, OLD copied from the source where the error points: ``write `NEW`, not `OLD` `` replaces OLD with NEW
(``write `this.width`, not `width` ``); ``remove `OLD` `` removes it (``remove `explicit` ``, ``remove `break;` ``)
with the spaces after it, before it at the end of a line, or its whole line when nothing else is on it. The server
offers the fix only when OLD starts at the diagnostic's position or occurs once on its line, as a whole word; a message
without either clause has none. `kpp fix` makes the same fixes in a project's files from the command line
([build.md](build.md), "kpp fix"). The fixes are `quickfix` code actions with the edit in them (`isPreferred`).

### Inactive code

The code the checked cell does not build is sent as clangd's notification `textDocument/inactiveRegions`
(`{textDocument: {uri}, regions: Range[]}`), for each open document after each check, whenever its regions change,
to a client that names `textDocument.inactiveRegionsCapabilities.inactiveRegions` or passes `inactiveRegions: true` in
initializationOptions. The regions are:

- an `if constexpr` branch the walk discarded in a function body, the braces included, from its first token to its
  `}` or `;` (the `if constexpr (...)` and `else` stay); an implicit else ([design.md](design.md) 7.4) from the first
  statement after the if to the block's `}` or the next case label;
- a declaration-scope `if constexpr` branch the parser skipped and a false `when` at namespace or class scope, the
  `when (...)` included: the parser keeps their tokens (ParsedFile::droppedTokens);
- a local's false `when`.

In a `for constexpr` body, a branch or a local `when` is inactive only when no element takes it, the loops around it
and each element's own copy of the body included. A template's own body is decided per instance, so none of it is
inactive. Discarded code is not name-checked, so it has no diagnostics, and hover in it answers nothing. A switch of
cell checks again and sends the new regions. Checked by the transcript tests/lsp/inactive, and in both editors:
`inactive.js` and `test.ps1 -InactiveFile`.

### Colors

The server's semantic tokens (`textDocument/semanticTokens/full`) name each name's kind: namespace, type, class, enum,
struct, typeParameter, parameter, variable, property, enumMember, function, method; modifiers declaration,
defaultLibrary (the standard library's), static (a class's static member) and globalScope (a variable of a namespace
or the file, clangd's). kpp's own words are `kppKeyword` where the parser takes them (`check(`, `require(`, `fail(`,
`requireThrows<`, `checkThrows<`, `assert(`, `fallthrough;`, `nameof(`, `implicit`, `This`, `super`, `when`, `test`,
`suite`, `depends`, `tags`, `generate`, `caller`, `import`, a config declaration's `config`...; in test code skipped
without `--tests`, by their neighbours), drawn bold in a keyword's color (Visual Studio's *kpp Keyword*, VS Code's
`kppKeyword`), while a method `obj.check(x)` stays a method. `super` (built in, [design.md](design.md) 23f) is a kpp
word too; its hover and go to definition are its first base's, the class (tests/lsp/colors, tests/lsp/navigation).

A client is told to ask again after each check: `workspace/semanticTokens/refresh` to one with
`workspace.semanticTokens.refreshSupport` (VS Code), `kpp/semanticTokensChanged` to Visual Studio's extension
(initializationOptions' `semanticColors`, which also leaves the capability out: see "Visual Studio 2022"). Checked by
the transcripts refresh and colors.

### Tests

`tests/lsp.ps1` (in run_tests): each tests/lsp/NAME.jsonl is a scripted editor session, one JSON-RPC message per
line, sent to `kpp --lsp --check-each-change` on a copy of its program; every message the server sends back must be
the line of NAME.expected in the same place. `--check-each-change` makes the check run after every change, so a
transcript does not depend on timing. `session` covers the requests and diagnostics on tests/lsp/program (the first
check, hover, definition, references, the outline, a workspace symbol, renames and refusals, signature help, semantic
tokens, completion, the diagnostics of a misspelt member, a misspelt name, a type error and a parse error, each
cleared when fixed); the other transcripts are named after what they check (cells, inactive, colors, queue, merge,
templates, unions...). `tools/vscode/test/lsp-smoke.js` (`node lsp-smoke.js kpp --lsp`) is what the editors' clients
rely on: it initializes, expects these capabilities, expects an error for an undeclared name and expects it gone
after the fix, then asks a hover. It needs only Node.js, and run_tests runs it when Node.js is found.

`tests/lsp_edit_work.py` (CI's Linux and macOS jobs, run_tests) checks what an edit costs, in work rather than seconds,
so that it says the same on any machine: on a generated program in the shape of a game's tests (functions passing their
lambda to a member function template of a polymorphic class, with 5 and with 100 of them in the edited file), it types
into one function key by key, half-typed names included, through `kpp --lsp --check-each-change`, and reads the
server's log of each check. A check fails it when the front end was not incremental or walked more than one file again,
when codegen ran in full or declined to follow the edit, when it emitted more than 10 functions again or more with 100
neighbours than with 5, and when a hover after an edit that leaves the program right does not answer of the new text.
A step with a known fault is marked with it and prints `pending`; once it follows its edit alone it fails the run as
`FIXED` until the mark is taken out.

## VS Code

The extension is in `tools/vscode`; its README covers the details.

- **Install:** the kpp installer offers to install it into VS Code. By hand, run `code --install-extension
  kpp-vscode.vsix`, with `kpp-vscode.vsix` from the release or from `npm run package` in tools/vscode. It needs VS
  Code 1.88 or later.
- **What it adds:** colouring, from the same TextMate grammar Visual Studio uses, and a language client that starts
  `kpp --lsp` for the open folder.
- **Settings:** `kpp.path`, `kpp.configuration`, `kpp.target` (`kpp.executable` is read too), `kpp.settings`,
  `kpp.inactiveCodeOpacity`, `kpp.coverageCommand`, `kpp.coverageFile` and `kpp.trace.server`.
- **Colors:** the server's semantic tokens, colored by the theme. The extension turns
  `editor.semanticHighlighting.enabled` on for .kpp files; a theme colors what it maps the token types to (VS Code's
  default theme Dark 2026 colors only keywords, strings and comments, with or without them).
- **Inactive code** is drawn faded (`kpp.inactiveCodeOpacity`, 0.55; 1 draws it as the rest).
- **The cell:** the status bar shows the target and configuration the code is checked in; a click (or *kpp: Select
  the Target and Configuration*) picks another from `kpp/cells` and writes the workspace's `kpp.target` and
  `kpp.configuration`.
- **Build, run and debug:** use `kpp --generate-vs-code-files` ([build.md](build.md)).
- **Checked in VS Code** by `tools/vscode/test/vscode/run.ps1`. It installs kpp-vscode.vsix into a profile of its own
  (`--user-data-dir`, `--extensions-dir`), opens a copy of a project in VS Code, and drives the extension through VS
  Code's commands, writing `NAME.log` and a screenshot of the window, `NAME.png`, into compiler/build/vscode:
  `cells.js` on tests/lsp/cells (a typed error and its undo, completion, go to definition, hover on a `config::`
  value, the status-bar picker over the cells), `inactive.js` on tests/lsp/inactive (the regions in debug, then after
  a switch to release), `libraries.js` on a project that uses kpp libraries (go to definition into a library's file,
  hover and semantic tokens there, completion after `json::`), and `game.js` on a large program, timed.

### Coverage

A coverage file `kpp --coverage` wrote ([design.md](design.md) 28) shows in VS Code's own test coverage: green and red
in the gutter, the statements and conditions inside a line (`bar()` in `foo() && bar()` when it never ran, an `if`
that was never false), each function, and the percentages in the Explorer and the Test Coverage view. Turning it off
and on is VS Code's: *Test: Toggle Inline Coverage*, and *Test: Clear Coverage* closes it (bind either to a key).

- *Run Tests with Coverage* in the Testing view runs `kpp.coverageCommand` in the workspace folder (default `kpp
  --coverage --test . -- --coverage kpp-coverage.json`) and shows `kpp.coverageFile`.
- *kpp: Show a Coverage File* shows one written elsewhere: a program's tests, a CI run, `kpp --coverage-merge`'s.
- A source whose text changed since the run (the file's hash is not the coverage file's) is left out, and a message
  names it: its lines would be another version's. The paths are the coverage file's, relative ones from its folder,
  else from the workspace folder. tools/vscode/coverage.js.

## Visual Studio 2022

**kpp-visualstudio.vsix** (`tools\vs\vsix`, its README has the details) is the extension: colouring, from the
TextMate grammar it bundles, and IntelliSense from `kpp --lsp`, for Visual Studio 2022 17.14 or later. The kpp
installer offers it when it finds such a Visual Studio; or double-click kpp-visualstudio.vsix from the release (or as
`tools\vs\vsix\build.cmd` makes it; it needs the .NET 8 SDK), then restart Visual Studio. `tools\vs\install.cmd`, the
grammar alone, is not needed with it.

- **What it gives:** errors as squiggles and in the Error List, go to definition (F12, Edit.GoToDefinition), go to
  declaration (Ctrl+F12, Edit.GoToDeclaration), hover, completion, references and rename (Ctrl+R, Ctrl+R:
  Refactor.Rename, every use in the checked cell's program), in the program's files and its libraries'.
- **A refused rename** (a name that would clash, an operator, a virtual function, the standard library's) shows the
  server's reason in a message box, "kpp: rename" (`RequestLayer.cs`, a middle layer of the language client):
  Visual Studio's client shows nothing when a rename request fails. VS Code shows the reason itself.
- **Search** (Ctrl+T, Edit.GoToAll) finds the program's classes, functions, members and enumerators as their names are
  typed, with the code around the selected one beside the list; `t:` before the name leaves types only, `m:` members.
  The names are the server's (`workspace/symbol`), so they come once a .kpp file has been opened and the first check is
  done. Visual Studio's own search over its language clients is cancelled by its search window before it asks the
  server, so the extension has a search of its own (`SymbolSearch.cs`), and answers the client's with nothing.
- **Go to declaration:** Visual Studio's language client sends `textDocument/definition` for Edit.GoToDefinition but
  leaves Edit.GoToDeclaration unavailable. The extension handles that command in .kpp editors: it sends
  `textDocument/declaration` itself and opens the answer.
- **Why in-process:** that handler needs to send the server a request of its own. The in-process client
  (`ILanguageClient`, Microsoft.VisualStudio.LanguageServer.Client) allows it through `ILanguageClientCustomMessage2`;
  VisualStudio.Extensibility's out-of-process `LanguageServerProvider` does not.
- **Inactive code** is drawn faded: a classification of its own, *kpp Inactive Code* (Tools > Options > Fonts and
  Colors), at 55% opacity. Visual Studio's client cannot add clangd's capability, so the extension asks for the
  regions in initializationOptions.
- **Colors** are VS Code's: Light Modern in Visual Studio's Light and Blue themes, Dark Modern in Dark. They are
  classifications of kpp's own (`Colors.cs`), each in Tools > Options > Fonts and Colors (*kpp Local Variable*, *kpp
  Type*, *kpp Function*, ...), where a change wins over the default. Their defaults per theme are the table in
  `make-colors.ps1`, which writes `kpp.colors.pkgdef` as Visual Studio's own C++ and C# colors are given; High
  Contrast keeps the system's text color.

  | what | Light | Dark |
  |---|---|---|
  | locals, parameters, members, static members, globals, `config::` values | `#001080` | `#9CDCFE` |
  | types, namespaces | `#267F99` | `#4EC9B0` |
  | functions, member functions, a name before `(` until the server has said what it is | `#795E26` | `#DCDCAA` |
  | enumerators | `#0070C1` | `#4FC1FF` |
  | control keywords (`if`, `return`, `for`, ...) | `#AF00DB` | `#C586C0` |
  | numbers | `#098658` | `#B5CEA8` |
  | number types (`i32`, `u8`, `f64`, ...), as `int` and the other keywords | `#0000FF` | `#569CD6` |
  | strings | `#A31515` | `#CE9178` |
  | escapes in strings | `#EE0000` | `#D7BA7D` |
  | comments | `#008000` | `#6A9955` |
  | `?->` and `?:` | `#000000` | `#D4D4D4` |

  Names come from the server: `SemanticColors.cs` asks for a file's semantic tokens when it opens and after each check
  (`kpp/semanticTokensChanged`). The rest comes from the grammar, whose scopes `kpp.tmLanguage.tmTheme` names these
  classifications for (Visual Studio takes that file, beside the grammar, over its own TextMate theme, which draws
  control keywords as Keyword and calls as Type). Other keywords stay Visual Studio's Keyword and kpp's words *kpp
  Keyword*. Plain text and punctuation stay the user's Plain Text. Visual Studio's own client takes semantic tokens
  too, but draws types and functions in one color, so the server offers the capability to the extension alone.
- **The .kpp file icon:** a page with a blue badge and a white "k", where the .cs icon has its "C#", in Solution
  Explorer. `kpp.pkgdef` gives .kpp its `DefaultIconMoniker` (`ShellFileAssociations`, as Visual Studio does for
  .cpp), an image of `kpp.imagemanifest`, whose pictures `make-icons.ps1` draws at 16, 32 and 48 pixels into the dll.
  Visual Studio's image service inverts their grays in the dark themes, as its own icons'.
- **Hover is plain text in Visual Studio.** Its client names hover's `contentFormat` as plain text alone, and given
  markdown it shows only the code block, so the server sends markdown only to a client that names it.
- **The cell** (see "Cells") is the solution's. In a solution kpp generated (one project per target, named after it),
  the startup project is the target and the active configuration is the configuration. The server starts in that cell
  (initializationOptions). Picking another configuration or startup project sends `kpp/selectCell`, and the status bar
  shows the server's answer. Opening a file only another target compiles checks that target's cell. In a folder, or
  in a solution kpp did not write, the server checks every target in debug at once.
- **Checked in Visual Studio** by `tools\vs\vsix\test.ps1`. It installs the extension into the experimental
  instance, opens a copy of a project (as a folder, or with `-Solution` the solution kpp generates) and drives Visual
  Studio through DTE: go to definition and declaration (where the caret lands), Quick Info (`-HoverAt`), completion
  (`-CompleteAt`), implementation and references, the search window (`-SearchFor`), a typed error in the Error List, the cells (`-CellError`), a rename
  and a refused one (`-RenameAt`), the inactive regions in Debug and Release (`-InactiveFile`) and coverage
  (`-CoverageAt`), with a screenshot of the window. Quick Info's popup and the completion list are read through UI
  Automation. `colors-check.ps1` opens `colors-test` in Light and Dark and compares the color of every line drawn
  with the table above.

### Coverage in Visual Studio

To run tests with coverage, pick the **Coverage** configuration (every build.kpp project has it, [build.md](build.md))
and run the test target (Ctrl+F5): the run writes the project's kpp-coverage.json, and the extension shows it as soon
as it is written. *Tools > kpp > Show Coverage* (a check; Tools.kppShowCoverage, bindable to a key) shows a coverage
file `kpp --coverage` wrote ([design.md](design.md) 28): the file shown before, else the nearest kpp-coverage.json
above the active document or in the solution's folder, else one picked. Each statement that ran has a green
background, one that did not a red one; a condition only ever true or only ever false is amber, one never evaluated
(`bar()` in `foo() && bar()`) red, a switch whose missing default was never taken amber at its `switch`. Quick Info
over them says which ("kpp coverage: this condition was never false"), and which tests ran it when the run counted
them (the runner's `--coverage-tests`, 10 by default): "run by 37 tests, the first 10: ...", a condition's "true in
..." and "false in ...". The same command hides it; *Load Coverage File...* (Tools.kppLoadCoverageFile) shows another.
The file is watched: a later run's shows when it is written. A document whose text is not the run's (its hash) shows
none. The colours are Fonts and Colors' "kpp Covered", "kpp Not Covered" and "kpp Partly Covered". tools/vs/vsix/
Coverage.cs, KppPackage.cs; `test.ps1 -CoverageAt` checks it (compiler/tests/lsp/coverage).

## Other editors

The commands below assume `kpp` is on the PATH (the installer puts it there). In a checkout, use the full path of
`compiler\build\kpp.exe` instead.

**Neovim** (0.11 or later), in init.lua:

```lua
vim.filetype.add({ extension = { kpp = 'kpp' } })
vim.lsp.config('kpp', {
  cmd = { 'kpp', '--lsp' },
  filetypes = { 'kpp' },
  root_markers = { 'build.kpp', '.git' },
  init_options = { configuration = 'debug' },
})
vim.lsp.enable('kpp')
```

There is no tree-sitter grammar for kpp yet. `vim.treesitter.language.register('cpp', 'kpp')` gives C++ colouring,
which fits most kpp code.

**Helix**, in languages.toml (Helix sends `config` as the initializationOptions):

```toml
[language-server.kpp]
command = "kpp"
args = ["--lsp"]
config = { configuration = "debug" }

[[language]]
name = "kpp"
scope = "source.kpp"
file-types = ["kpp"]
roots = ["build.kpp"]
comment-token = "//"
indent = { tab-width = 2, unit = "  " }
language-servers = ["kpp"]
grammar = "cpp"
```

**Sublime Text**, with the LSP package, in Preferences > Package Settings > LSP > Settings:

```json
{
  "clients": {
    "kpp": {
      "enabled": true,
      "command": ["kpp", "--lsp"],
      "selector": "source.c++",
      "initializationOptions": { "configuration": "debug" }
    }
  }
}
```

- Open a `.kpp` file and choose *View > Syntax > Open all with current extension as... > C++*.
- Until kpp has a `.sublime-syntax` of its own, the client also attaches to C++ files. Enable it per project (in the
  project's settings), not globally.

**Emacs** (eglot, built in since Emacs 29):

```elisp
(define-derived-mode kpp-mode c++-mode "kpp")
(add-to-list 'auto-mode-alist '("\\.kpp\\'" . kpp-mode))
(with-eval-after-load 'eglot
  (add-to-list 'eglot-server-programs
               '(kpp-mode . ("kpp" "--lsp" :initializationOptions (:configuration "debug")))))
```

**CLion, Rider and other JetBrains IDEs**, with the LSP4IJ plugin (Red Hat; it works in the Community editions
too):

1. *Settings > Languages & Frameworks > Language Servers*, then *+*.
   - Command: `kpp --lsp`.
   - Mappings: file name pattern `*.kpp`.
   - Configuration: initialization options `{ "configuration": "debug" }`.
2. For colouring: *Settings > Editor > TextMate Bundles*, then *+*. Pick tools/vscode after `npm run grammar`, or the
   `extension` directory of kpp-vscode.vsix unzipped. JetBrains reads a VS Code extension's grammar from it.
