# A kpp IDE (proposal, 2026-10-30; decision 1 taken 2026-10-31)

**Decided (kovarex, 2026-10-31):** "Integrate with the Language Server Protocol
(https://microsoft.github.io/language-server-protocol/) which will allow intellisense to work in
most editors." That is decision 1 below (the query layer and the LSP adapter), built as `kpp --lsp`:
see "The language server as built" at the end. Decisions 2 to 8 (an own editor, its language, the
debugger, hot reload, ownership beyond the language server) stay open.

kovarex asked whether kpp should have its own IDE: compatible with the compiler features still to
come, made for kpp, without bloat. This is the design proposal; no code. It ends with the decisions
it needs (last section).

The short answer: the part that makes a kpp IDE better than anything else is not the editor, it is
the **query layer in the compile server**: the server already holds the whole resolved program
between builds, so navigation, references, hover types and errors for the whole of Factorio are
lookups, not analyses. That layer is worth building now whatever editor sits on it, and an LSP
adapter on it gives VS Code and Visual Studio the same navigation for one more week of work. The
own editor pays off later, and only through what VS cannot do with our output: edit-to-running-game
in one keystroke, a debugger that shows kpp values from the compiler's own types, and hot reload of
changed function bodies into the running game. Until those exist it is a nicer editor with the same
queries as VS + LSP.

## What exists to build on (measured, master 7f3e55cb)

- **The compile server** (`kpp --server`, [compile-speed.md](compile-speed.md), "The persistent
  compiler" and the steps after it): a process per (kpp binary, directory, arguments) on a named
  pipe, keeping `Build` (main.cpp: files, tokens, trees, symbol table, the resolved program, codegen's
  session) between builds. A body edit to the full game: resolve 0.07 to 0.13 s, codegen 0.10 to
  0.26 s, one module through clang 0.55 to 0.8 s; the incremental link alone 0.44 to 0.63 s
  ("The link in the edit loop"). A whole-function interface edit resolves in 0.9 to 1.0 s, anything
  the server cannot take incrementally is a build from scratch in the server (resolve 2 s).
- **What the kept tree already carries** (Ast/): every node has its first token
  (`Node::token`), every declaration its file, parent and end token, every name
  (`NameExpr`, `MemberExpr`, `NamedType`) the declaration it resolved to (`resolved`), every
  expression its type (`Expr::ty`), and `forEachNode` (Ast/AstWalk.cpp) walks a file's tree. That is
  definition, references and hover already computed; nothing has to be analysed again for the IDE.
- **The dependency records** of step 2 (each body's and instance's names looked up and declarations
  used): "what depends on this" and rename's blast radius, for free.

### What queries cost on the kept program (measured for this proposal)

A temporary probe (not committed: it ran after the resolve in `main.cpp`, behind an environment
variable, and was reverted) on a frozen copy of the converted game (factorio-in-kpp d9080751, the
run.cmd inputs: CommonUtil, Agui, cxxopts, StackWalker, Lua, src, the stdlib and the C import; 4,139
files, 1.01 M lines). Three rounds in one process; the machine was 96% busy with other threads'
builds, so these are ranges and an idle machine is faster.

| query | what it does | time |
|---|---|---:|
| walk every node, one thread | 4,550,596 nodes (711,130 of them the imported C headers) | 0.48 to 0.95 s |
| the same on 32 threads | bounded by the one 711 k-node import file | 0.18 to 0.55 s |
| build a reference index | 1,575,709 resolved names to 282,379 declarations, sorted by declaration | 0.10 to 0.14 s, 24 MB |
| references of a declaration, from the index | binary search, 100,000 lookups | 0.16 to 0.25 us each |
| references without an index | parallel walk for the most referenced declaration (17,796 uses) | 0.21 to 0.59 s |
| node at a position, by walking its file | the largest non-imported file (src\Input\InputAction.kpp, 87,134 nodes) | 7.7 to 11.5 ms |
| go to symbol | subsequence match over all 206,654 interned identifiers | 12 to 26 ms (one 65 ms outlier) |
| the resolve the queries read from | from scratch, same runs | 2.0 to 2.8 s |

And the transport: a named-pipe round trip on this machine (a C++ ping-pong, 20,000 requests,
scratchpad pipe.cpp) is **14 to 18 us median, 30 to 32 us p99**, for a 64-byte or a 4 KB answer.

So: a reference index is a tenth of a second and 24 MB, kept and updated per changed file; any
lookup in it is under a microsecond; the pipe adds 20 us; a frame is 16,000 us. Every navigation
query on the whole game can answer within one frame. What does not fit in a frame is anything that
re-resolves: the 2 s resolve from scratch, which is why the "errors as you type" design below never
falls back to it on a keystroke.

## What the IDE must do better than VS + a language server

1. **Edit to running game.** The C++ loop is 16 s for an ordinary one-line edit, 55 s for one in a
   header the PCH includes, then the game's start. The kpp server's
   pieces add up to about **1.2 to 1.8 s** for a body edit to a linked game (resolve 0.1, codegen
   0.1 to 0.26, one module 0.55 to 0.8, incremental link 0.45 to 0.6). That sum is a projection:
   the server and the incremental link have been measured separately, not yet together in one
   loop. The IDE's job is to not add to it: it knows which file changed (no stat of 4,134 files),
   sends the buffer, not a save, and starts the game itself. With hot reload (phase 4) the game
   is not restarted at all, and the loop is the build's 1 to 2 s with the game state kept.
2. **Whole-program navigation and rename, instantly.** Symbols are order-independent and global
   (design.md 2, "One global scope"), and the server holds them all, so go to definition, find all
   references, go to symbol and the package tree are lookups in what the resolve made (table above).
   No per-file guesswork and no background re-indexing: the answer is the compiler's, so it is
   right whenever the build is. Rename is the references plus the clash rule the compiler already
   checks, verified by building.
3. **Errors as you type, from the kept resolve.** A body edit re-checks one body in 0.07 to 0.13 s
   today. The IDE asks for a check, not a build: resolve only, against the unsaved buffer, results
   per file. See "Errors as you type" below for what the server must change for this to hold while
   the code is half typed.
4. **Debugging with kpp's types.** The compiler knows every class's layout (codegen computes it), so
   the debugger can show `String`, `Vector<T>`, `HashMap`, typed unions and enums as values without
   hand-written visualisers, and can evaluate constant expressions with the compiler's own
   interpreter (design.md, "Compile-time evaluation: one interpreter").
5. **Without bloat.** One process for the editor, one for the server that the command-line builds
   share anyway; start in well under a second with the server warm.

## Architecture

```
  editor (one process)                          compile server (kpp --serve KEY, one per configuration)
  - text buffers, rendering, input              - Build: files, trees, symbols, resolved program,
  - project = the build description (thread E)    codegen session, reference index (new)
  - debugger front end (DbgEng)        pipe     - query layer (new): at, definition, references,
  - LSP adapter is a separate process <------->   symbols, diagnostics, check(overlay), rename
                                                - build / run / test (exists: request kind 1)
  VS Code / Visual Studio --LSP--> kpp --lsp --+
```

### Talking to the compile server: a protocol, not in-process

The editor talks to the same server process the command-line build uses, over its named pipe, with
new request kinds next to build (1) and stop (2). In-process (linking the compiler into the editor)
was considered and rejected:

- **One kept program, not two.** The front end peaks at 1.6 GB of working set, with codegen's
  session 2 GB (compile-speed.md). An in-process compiler would be a second copy beside the server
  that `run.cmd` and thread E's VS build use; through the pipe the IDE and the build share one, and
  an edit's incremental build serves both.
- **Crashes stay apart.** A compiler crash (the server logs its stack and the next client restarts
  it) must not take the unsaved text with it.
- **The editor can be written in kpp** (below) while kpp stays C++: the pipe is the boundary.
- **Cost:** 15 to 30 us a round trip, against a 16 ms frame. Large answers (a type's 17,796
  references) are streamed in pages.

What the server needs for this, beyond the build request it serves today:

- **Concurrent queries.** Today the server has one pipe instance and serves one client at a time,
  a build included (server.cpp: `FILE_FLAG_FIRST_PIPE_INSTANCE`, one instance), so a query would wait
  for a build's clang and link. It needs more pipe instances and a reader/writer lock on the kept
  `Build`: an incremental front end (0.1 to 1 s, it grafts in place) takes the writer side; codegen,
  clang and the link run with the front end frozen, so queries proceed during them.
- **Buffers that are not saved.** A request that carries a file's text and version (an overlay):
  checks and queries see the buffer, the next build from the command line sees the disk.
- **The same key.** A server is per (binary, directory, arguments), so the IDE must start or reach it
  with exactly the build's arguments. It takes them from the build description thread E is defining
  (docs/build.md, not on master yet), the same file the VS integration reads, never its own copy.
  Debug and release (thread H) are two servers, two kept programs: the IDE queries the configuration
  being edited and builds the one asked for.

### What the server must expose (the query layer)

A new file of the server's (`compiler/src/query.cpp`), reading the kept `Build` under the reader
lock. Positions in requests are (file, byte offset), answers carry (file, line, column, length) for
display, computed from tokens on the server.

| request | answer | built on |
|---|---|---|
| `overlay(file, version, text)` / `drop(file)` | none | a text kept beside the file's, used by `check` |
| `check(files)` | diagnostics of those files: structured (file, range, severity, message, related locations), not today's printed strings | the kept resolve, speculative (below) |
| `at(file, offset)` | the innermost node, the declaration it names, its type as written, its package | `Node::token`, `resolved`, `Expr::ty`; a per-file token-to-node table (the walk is 8 to 12 ms for the largest file; a table built once per file version makes it a binary search) |
| `definition(decl)`, `declarations(decl)` | where it is defined; every redeclaration and out-of-line definition | the index |
| `references(decl)` | every use, paged; in instances mapped back to the template's tokens | the reference index (new: 0.1 s and 24 MB on the game, updated per changed file) |
| `symbols(file)`, `search(text)` | a file's outline; go to symbol with package paths (design.md, "Tools and the IDE") | the global index, the symbol table |
| `packages()` | the package tree | the files' directories and their README.md's first paragraphs (design.md, "Code packages", decided 2026-11-04) |
| `dependents(decl)` | the bodies and instances that read it | step 2's records |
| `overrides`, `callers`, `hierarchy` | virtual overrides, the call graph, bases and derived classes | the resolver's scopes; codegen's per-function request lists |
| `rename(decl, name)` | the edits, or the clash it would make | `references` and the one-global-scope check |
| `semanticTokens(file)` | each identifier's kind (type, function, member, local, constant, inactive) | `resolved` and the parser's `if constexpr` at declaration scope |
| `evaluate(file, offset, expr)` | a constant expression's value | the interpreter |
| `layout(type)` | fields, offsets, sizes, vtable, union tags | codegen's layouts (for the debugger) |
| `build`, `run`, `test` | as today, plus the list of functions whose code changed | request kind 1; `rebuildLLVM`'s changed set (for hot reload) |

Two gaps found while reading the resolver:

- **Template bodies.** References inside a template are resolved per instance in the instance's
  copy (InstanceCopier); the template's own tree has only what is not dependent. The index must
  walk the instance copies too (`forEachInstanceCopy` exists) and map each copy's token back to the
  template's, and say when a name in a template body has no instance yet (no answer is not the
  same as no references).
- **Structured diagnostics.** The checker's errors reach the driver as strings
  (`checkerErrors()`), files' parse errors as `Diagnostic`. The IDE needs all of them as data with a
  range; the printed form becomes one rendering of it, byte-identical to today's (determinism rule).

### Errors as you type

The server's incremental paths take only code that parses: step 3b requires "no parse errors and no
checker errors in the kept build", and anything it cannot take is a build from scratch that replaces
the kept build. On a keystroke that is the wrong answer twice: a half-typed line has parse errors,
and a 2 s resolve per keystroke is not as-you-type. So `check` is speculative:

- It parses the buffer and, when only bodies changed, checks those bodies against the kept program
  in a scratch copy (the graft's machinery, without committing it), returns the diagnostics and
  throws the copy away. The kept build changes only on a real build (or after the buffer has been
  quiet and clean for a moment, as an optimisation).
- A body with parse errors is checked with the error-tolerant parse's recovery (the parser already
  produces `ErrorStmt`/`ErrorExpr`); its errors are reported, and the rest of the file keeps the
  kept build's diagnostics.
- An interface edit in the buffer (a signature typed half way) is checked only as far as the step 4
  path takes it; beyond that the IDE shows the parse errors at once and the semantic ones after the
  next build, and says so in the status line. No silent stale answers: every diagnostic set carries
  the buffer version it was computed for.

Target: diagnostics for a body edit within 100 ms of the keystroke on the full game (the body check
is 0.07 to 0.13 s today, which includes per-build overhead a check does not have).

### Also speaking LSP

Yes, as an adapter: `kpp --lsp` speaks JSON-RPC on stdio to VS Code or Visual Studio and translates
to the server's requests (definition, references, hover, document and workspace symbols,
diagnostics, rename, semantic tokens all have LSP forms). It keeps VS and VS Code working for anyone
who does not use the kpp IDE, it is how thread E's VS integration gets navigation (VS 2022 hosts
language servers through an extension), and it costs about a week once the query layer exists.

The kpp IDE itself does not go through LSP: LSP is file-and-position oriented and has no form for
the package tree, build-and-run, hot reload, `layout` for the debugger or `dependents`; the IDE uses
the server's own requests. One query layer, two front doors.

### The editor: what it is built with

| option | for | against |
|---|---|---|
| **Written in kpp, Win32 and GDI text through the C import** (recommended) | dogfooding: the second real kpp program after the game, every gap it hits becomes a spec snippet; the C import already takes `windows.h` and imgui's C interface (convert.cmd's smoke tests); no runtime but ours | a compiler gap can block editor work for a day; GDI text (ClearType through `ExtTextOutW`) is enough for monospaced code, but DirectWrite and Direct2D, if ever needed, have C++-only headers: a thin C shim or their vtables declared in kpp |
| The same in C++ | no compiler risk | no dogfooding; another C++ codebase beside kpp |
| Scintilla as the text core | a mature editing control, driven by window messages (`SCI_*`), so usable from kpp through the C import | a 1 MB third-party component whose model (styled bytes, its own undo) we would work around for semantic colouring and overlays |
| An existing IDE framework (Theia, a VS Code fork, Lapce, Zed) | features at once | the bloat kovarex wants to avoid; a second language runtime; their extension model, not ours |

The core is small: a piece table per buffer (undo is its history), line starts, GDI text drawn into
a back buffer (Direct3D 11, whose headers have C declarations, only if GDI is measured too slow), a
fixed-width layout (no bidirectional text: code), file tree,
panels for references, diagnostics, output and the debugger. Windows only, as the compiler.

### The debugger

`--debug-info` (thread B, landing: CodeView in the objects, a PDB from the link) makes the game
debuggable by any Windows debugger, Visual Studio's included; thread E gets that for free.

For the kpp IDE: **DbgEng first** (dbgeng.dll, the engine WinDbg runs on, part of Windows): process
start and attach, breakpoints, stepping, threads, call stacks and source lines from the PDB through
dbghelp, all through a COM interface whose header declares a C form (the C import must take its
`DECLARE_INTERFACE` vtables: a spec snippet first). What the kpp IDE adds is **values from
the compiler**: the server's `layout` gives every class's fields, a typed union's active member from
its tag, a `Vector`'s elements from its buffer and size, without natvis files; `evaluate` runs
constant expressions in the interpreter. A debugger of our own (the Win32 debug API plus our own
PDB reading) is not proposed: months of work for what DbgEng does, until DbgEng is measured to be
the bottleneck (stepping speed, conditional breakpoints in a hot loop).

A side product for Visual Studio: kpp writes a `.natvis` from the library's layouts into every
`--debug-info` build's PDB, so the VS debugger shows kpp values too (docs/debugging.md, "Values in
Visual Studio"; it needs the PDB's types, thread B's).

**Hot reload** (phase 4, research): rebuilding a changed body is already exactly the server's fast
path, and `rebuildLLVM` knows exactly which functions' code changed (inlined callers included,
through `noteInlined`). Those functions go into a small DLL, the debugger loads it into the
paused game and patches each old function's entry with a jump to the new one (functions emitted with
a patchable entry; LLVM has `patchable-function-entry`). The hard parts: the new code must reach
the running process's globals and functions (resolved from the PDB, or the executable's own
export table), and only body edits qualify (a layout change cannot be patched into live objects).
For Factorio this is the payoff that no other tool gives us for free: edit a body, see it in the
running map without restarting and reloading the save.

## Compared with thread E's Visual Studio integration

Thread E (build model, docs/build.md, tools/vs/; nothing pushed yet at the time of writing) gives VS
a kpp project: build through kpp (through the server), errors in the error list, and with
`--debug-info` the VS debugger. What it does not give is any understanding of `.kpp` in the
editor: VS's C++ IntelliSense parses headers and translation units, and kpp has neither, so it would
report every cross-file name as undefined.

| | VS + E's integration | + LSP adapter (phase 1) | kpp IDE |
|---|---|---|---|
| build, errors after a build | yes | yes | yes |
| Rebuild, Clean | yes, kpp's `--rebuild` and `--clean` (build.md; until 2026-11-08 Rebuild only built and Clean deleted the executable) | same | yes |
| debugger | VS's, raw structs (natvis from the server: kpp values) | same | DbgEng + the server's types and interpreter |
| go to definition, references, symbols, rename | no | yes | yes, plus package tree and `dependents` |
| errors as you type | no | yes | yes |
| edit to running game | VS build + start | same | one keystroke, buffer not saved, game started or hot-reloaded |
| hot reload | no (VS edit-and-continue needs MSVC's own compiler output) | no | phase 4 |
| footprint | VS (GBs, tens of seconds to start) | same | one small process |

**Where the IDE starts paying off:** phases 0 and 1 serve everyone, VS included, and should be done
first whatever is decided about the editor. The own editor starts paying off at **phase 3** (the
debugger with kpp values, which VS gets only partly through natvis) and clearly at **phase 4** (hot
reload, which nothing else gives). Phase 2 alone is a leaner editor with the same answers as VS +
LSP; its value is the dogfooding and the foundation for 3 and 4.

One more honest limit: today the game's source of truth is C++ in C:\Factorio, and the kpp tree is
generated by the converter, so editing converted code is an experiment that the next conversion
overwrites. On the game itself the IDE pays off from the day development moves to the kpp sources;
until then its users are the stdlib, the spec snippets, `programs/` and the compiler threads.

## Compiler features to anticipate

From design.md and compile-speed.md; each needs a place in the query layer, not a special case in
the editor.

- **Code packages** (decided 2026-11-04): the package tree, the directories with their README.md's
  first paragraph on hover, is the IDE's project view; search shows package paths.
- **Tests in the compiler** (design.md 8: `test name { ... }`, `kpp --tests`, `--filter`):
  run the test under the cursor, a package's tests, failures with their operand values as
  diagnostics. Thread G's work on testing kpp code defines the runner's output; the IDE consumes it.
- **Configurations** (thread H, debug and release) and `config` constants with `if constexpr` at
  every scope: inactive branches shown as inactive per configuration, a configuration switch that
  picks which server is queried.
- **Reflection, `for constexpr`, typed unions, real enums, compile-time evaluation**: hover shows a
  constant's value and a `for constexpr` body per element, from the interpreter; the debugger shows
  typed unions by tag and enums by name.
- **The persistent compiler's next steps** (interface edits beyond whole functions, finer
  dependency records by scope instead of by symbol): every step that makes builds incremental makes
  `check` incremental too, since it is the same machinery.
- **Inlining** (`noteInlined`): the debugger maps an inlined body's code back to its callee
  (CodeView inline sites, if B emits them), and hot reload re-emits the callers that inlined it.
- **Release builds (ThinLTO)**: debugging stays on debug builds; the IDE only builds and runs release.
- **Draft types, struct/class, the syntax-without-lookup question**: they change what the parser and
  resolver accept, not the queries; semantic highlighting comes from the resolve, never from a
  separate grammar that could disagree.
- **kpp.net** (future): libraries fetched as top-level packages appear in the tree like the stdlib.

## Phased plan

Estimates are thread-weeks of one thread working on it full time, from this project's pace so far;
the ranges are honest, the upper ends assume compiler gaps found on the way.

| phase | what | estimate | done when |
|---|---|---:|---|
| 0 | **Query layer** in the server: pipe instances and the reader/writer lock, overlays, structured diagnostics, `at`, `definition`, `references` (index with instance copies), `symbols`, `search`, speculative `check` for body edits; `kpp --query` on the command line for tests and measurement; tests in run_tests (answers on tests/ programs) | 2 to 3 | the metrics below measured on the full game, the determinism rule holding |
| 1 | **LSP adapter** `kpp --lsp` and a minimal VS Code extension (grammar for colouring before semantic tokens, the language client); a note to thread E on hosting it in VS | 1 | navigation and diagnostics in VS Code on the full game |
| 2 | **Minimal kpp IDE** in kpp: window, buffers, rendering, file/package tree, go to definition and symbol, references panel, diagnostics as you type, build and run through the server, output panel | 4 to 6 | kovarex can open the game, navigate, edit and run it from the IDE |
| 3 | **Debugger**: DbgEng, breakpoints, stepping, call stack, locals and watches with the server's `layout`, `evaluate`; `.natvis` export for VS | 3 to 5 (after `--debug-info` lands) | a crash in the game stops in the IDE with kpp values shown |
| 4 | **Rename and refactors, test runner, hot reload** (research spike first: one body patched into the running game) | 2 for rename and tests; 4 to 8 for hot reload, with a real chance the spike says no | an edited body takes effect in the running game without a restart |

Minimal first version: phases 0 to 2, **7 to 10 thread-weeks**, of which phases 0 and 1 (3 to 4)
are useful on their own.

## What to measure to prove it is worth it

Each with the command and numbers, paired where there is something to compare (CLAUDE.md, "Measure,
don't guess"), on the full converted game.

1. **Edit to running game**: from the keystroke to the game's first frame with the change, for a
   body edit, a signature edit and a layout edit. Against: the same edits through VS + E's
   integration, and the C++ build (16 s and 55 s plus the game's start). Target for a body edit:
   under 2 s to a linked game (projected 1.2 to 1.8 s today), under 2 s to the change visible in a
   running game with hot reload.
2. **Query latency**, p50 and p99 over a fixed seeded set of 1,000 positions and declarations:
   `at`, `definition`, `references`, `search`, `check` after a body edit. Targets: navigation under
   16 ms at p99 including the pipe, `check` under 100 ms for a body edit.
3. **Correctness of answers**: for 500 random declarations, `references` against an independent
   count (a walk of all nodes and instance copies, which is what the probe did); every rename in
   the test series followed by a build that must succeed and match `--verify-incremental`.
4. **Footprint**: the IDE's own memory beyond the server (target under 100 MB with the game open),
   start to usable with a warm server (target under 0.5 s), the server's extra memory for the
   reference index (24 MB measured) and per-file tables.
5. **Use**: whether kovarex and the threads actually switch to it. If after phase 2 VS + LSP is what
   people keep open, phases 3 and 4 go into the LSP side and VS (natvis, a hot-reload command
   through the server) instead of the editor.

## Decisions for kovarex

1. **Build the query layer and the LSP adapter now** (phases 0 and 1, 3 to 4 thread-weeks)?
   **Decided 2026-10-31: yes, LSP** (kovarex: "Integrate with the Language Server Protocol ... which
   will allow intellisense to work in most editors"). Recommended: yes. It serves VS, VS Code and any later IDE, and the server is where the value is.
2. **Build an own editor at all**, and when? **Decided 2026-11-06 (kovarex): later, only when kpp is
   fully mature with all features implemented.** No editor work until then. Decisions 3 to 8, as far
   as they depend on the editor, are parked with it.
3. **Written in kpp** (dogfooding, compiler gaps become spec snippets) **or C++**? Recommended: kpp.
4. **Editor core**: own (piece table, GDI text) or Scintilla through its messages? Recommended:
   own; it is small, and Scintilla's model fights semantic colouring and overlays.
5. **Debugger**: DbgEng with the compiler's types, or our own debugger? Recommended: DbgEng; own only
   if DbgEng is measured to be the limit.
6. **Hot reload** in scope, as a research spike after the debugger? Recommended: yes; it is the one
   feature nobody else can give the game.
7. **Protocol**: the server's own requests for the IDE plus an LSP adapter, or LSP only?
   Recommended: both, one query layer.
8. **Ownership.** The query layer lives in the server, which is thread A's. Proposed: thread F owns
   the new `query.cpp`, the new request kinds and `--lsp`; changes to the server's locking and pipe
   instances are made with thread A's review. Thread E's build description is the IDE's project
   file (no second format).

## The language server as built (2026-10-31)

Decision 1 (LSP) is `kpp --lsp`. An editor starts it and speaks the Language Server Protocol 3.17
on its stdin and stdout; its log goes to stderr.

**Launch**, as thread E's clients start it ([editors.md](editors.md), "The language server", whose
interface this follows): `kpp --lsp` with no other arguments checks the project of the editor's
workspace folder: build.kpp, found from the folder up (or `buildFile`), gives the sources and options
of one cell, a configuration (`configuration`, debug by default) of one target (`target`), or of all
targets together (their sources and exclusions with the first one's options), with build.kpp's
`settings` (`projectCheckArguments`, compiler/src/Project/Project.cpp; those are the keys of initializationOptions and of
`workspace/didChangeConfiguration`'s `kpp`; saving build.kpp describes the project again). Without
a build.kpp the folder itself is the program. `kpp --lsp OPTIONS SOURCES` checks exactly those. A
check always adds
`--quiet --diagnostic-columns --check` and the standard library; `--exe`, `--emit-llvm` and
`--server` given are left out (logged). `--lsp-log FILE` writes the log to a file too.

**Test code is checked** (2026-11-08): when the program's own files (not the standard library's or a
library's) have a test or a suite, the cell is checked with `--tests`
(a library's cell has it already), so a test body's names have their errors, colors, hover and
navigation (`g.check(3)` in a test is a method). The first check of such a cell runs again with it
(`testsChanged`, compiler/src/lsp.cpp; ParsedFile::hasTestCode, set whether the parser parsed the test
or skipped it); once no test is left, it is checked without. A
test declaration alone (`test void helper()`) does not count: the game's `factorio` cell has one in
src/Util/ReleaseAssert.kpp and no test, and stays a build without tests (factorio-test is its tests' cell). The editor then sees the code as a
`--tests` build does: `config::tests` is true, `when (config::tests)` code is active, and an error in
main still names main, which such a build renames for the test runner's. A name the parser made in
the test machinery (a suite's registration) sits at the place of the token it was made from, and is
no occurrence: its text there is not its name.

**Cells** (kovarex, 2026-11-01: the configuration selected in the IDE "is the context of editing
the code"). A cell is a target and a configuration of build.kpp's (`projectCells`, compiler/src/Project/Project.cpp);
the server checks one at a time, the one the client selected: initializationOptions,
`workspace/didChangeConfiguration` or the request
`kpp/selectCell`, which answers with the cell or an error; `kpp/cells` lists them for a picker, and
the notification `kpp/activeCell` names the cell after each switch. Visual Studio sends its
solution configuration (`Debug|x64`, matched by the generated files' configuration names, any case)
and its startup project (the target). A cell build.kpp does not have is an error and the cell stays
as it was. Switching does not restart anything: the checked cell's kept build is parked
(`takeKeptState`, main.cpp) and the new cell's put back (`putKeptState`), so a switch back to a cell
checked before is incremental; at most `keptCells` (4) are kept, the least recently used dropped. A
cell's kept build is used only for the arguments it was made with: a change of `settings` or of
what build.kpp describes checks it from scratch. The open documents' unsaved texts stand in every
cell. Interface in [editors.md](editors.md), "Cells"; tested by tests/lsp/cells.jsonl. Hover on a `config::`
name says which cell's value the code sees; on a library's option (build.md, "Library options") it
gives the value, who set it, the default (or "required"), the type, the allowed values and the
description, from build.kpp's description of the cell (`ProjectCell::options`); with every target
checked, the options of all of them. Not done: completing option names in build.kpp (build.kpp
is not part of the checked program).

Measured on the game (factorio-in-kpp 73c8aeb1, its build.kpp, a scratch copy; scratchpad
cellsmeasure.py), target factorio: the first check of a cell 10.5 to 10.7 s (debug, then release);
switching back to a kept cell 0.12 to 0.15 s (debug) and 1.17 s (release), the switch request itself
2 ms. Each kept cell of the game holds about 6 GB (the process: 6.2 GB with one cell, 12.3 GB with
two), so `keptCells` is the memory's limit.

**How it holds the program.** In its own process, through the compile server's machinery
(`buildInThisProcess`, server.cpp): each check is a build of the kind a compile server runs, kept
for the next and incremental from it where the server's paths allow (step 3b body edits, step 4
whole functions, codegen's kept session), its output captured instead of printed. This differs from
the proposal above (the IDE talking to the build's own server over its pipe): the build's server is
keyed by arguments that include `--exe` and serves one client at a time, so a check would wait
behind a build's clang and link, and every query would need the server's new locking first. In
process, nothing in the server changed but a client-less session, and queries read the kept program
under the lock a build already takes (`withKeptProgram`, main.cpp). The cost is a second kept program
when a command-line build server for the same sources also runs (the full game: about 2 GB).

**Unsaved buffers.** An open document's text stands for its file (`setFileOverlay`, source.cpp:
`readFile` gives it instead of the disk's); closing it brings back the file on disk.

**Errors as you type.** After every change, once no other message is waiting, the program is checked
with `--check` (new): every error a build reports, codegen's included, nothing written. Codegen is
needed: the checker's type errors (`int n = "s";`, a member that does not exist) are reported by
codegen, not by the front end. A check whose codegen has no kept session to follow the edit (the
first, or one after codegen could not keep its session across errors) stops at the front end's
errors when there are any, and codegen's show once they are fixed (main.cpp, reportResolve;
tests\checkerrors.ps1). Codegen keeps no session across some errors, so while many persisted every
check generated the whole program again: the game took 17-22 s a check with 264 errors and 6-9 s with
1,602, for a front end of 0.4 s. Diagnostics are published per file, only when they changed, and
cleared when gone. `--diagnostic-columns` (new) adds the column where the error's maker knows the
token: parse errors and the resolver's checker errors (`path:line:column`); their range is the
token. Codegen's errors carry the line only (its range is the line's text): a gap.

**Messages queued behind a check** (kovarex, 2026-11-18: "apply all changes queued, always only process the last
state"). A check runs on the message thread, so what the editor sends meanwhile waits in the inbox. Until then
every request waited for a check of the text as it was when the request was read, and Visual Studio sends
requests after each key (codeAction and documentHighlight as the caret moves, its extension's semanticTokens after
each check): the server checked every state of the text, one check of 0.6 to 1.2 s per key on the game, and fell
behind by about 0.5 s a key (a replay of `InputAction::Tag::Build(` typed at 150 ms a key: 24 checks, the last
ending 13.7 s after the last key, completion after `Tag::` 10.4 s late). Now (lsp.cpp, the main loop):
- A request that reads the program, when a document changed since the last check, first takes every didChange
  queued behind it (`takeQueuedChanges`, up to the first didOpen, didClose, didSave, configuration change,
  kpp/selectCell or shutdown), so that one check covers them: the last state is checked, not each one on the way.
  The requests in between stay queued and are answered from that check's program.
- A caret request (documentHighlight, semanticTokens, foldingRange, documentSymbol: `answeredFromLastCheck`) is
  answered from the last checked program while newer text waits, and is never the reason for a check; the next
  caret move, or the request after the next check, brings the newer answer.
- A request whose `$/cancelRequest` is queued behind it is answered as cancelled (-32800) without a check.
- A request that does not read the program (a code action, the cells, what the server does not support) never
  waits for a check.
The check's log line says how many changes it covered and how many requests were answered from the last check or
cancelled since. tests\lsp\queue runs with `--read-input-first`, every message queued before the first is
handled, which makes this deterministic in a transcript.

**What a check of an edit costs** (kovarex, 2026-11-18: "It rebuilds the whole codebase when I change internals of one
method?"). A check after an edit inside function bodies is the compile server's incremental build (Driver/BodyGraft.cpp):
the edited file parsed and walked again, codegen's kept session emitting the edited functions again. What each check of
the game still did for the whole program, and what it does now:
- Codegen assembled the changed modules' texts (7 MB each), which a check writes nowhere: a check leaves them to the
  first build that writes them (`CodegenOptions::assemble`, rebuildLLVM's `assembleModules`). 0.38 s.
- Every class instance's static_asserts and overrides were checked again: an edit that changes no declaration (nor a
  name, a layout, a body the evaluator may run, an instance) checks those made since alone (`forgetInstanceChecks`). 0.15 s.
- The resolver's passes over every walk's records (forgetWalks, instancesWalksUse, dropUnusedInstances) read the
  edited file's walks through an index by file (`DeclDependencyShard::byFile`). 0.05 to 0.14 s.
- Codegen's passes over the program's 263,467 definitions took again, for each, what never changes for it: its owner's
  hash, the function an instance is emitted from as written, what its instance is made of that a function's body
  declares. They are kept on the definition (`Shared::Definition::Asked`; the written function while
  `GlobalScope::indexVersion` is the same), and the test for an instance made for an old lambda's closure runs only where
  one of those bodies was replaced or a lambda's writer is emitted again. 0.3 s.
- The unused-field report read what every walk named and every class: it stands when no walk named other fields and it
  reported none (`GlobalScope::unusedFieldsStand`). 16 to 34 ms.
- The edited functions' readers (`walksReading`) tested every name every walk recorded against hash sets: a mask of the
  changed names' symbols rejects nearly all of them first. 38 to 16 ms.
- The unchanged files' texts were compared with the kept build's (138 MB): a text copied from it is not. 10 ms.

Measured on the game (checkprof, paired runs alternating master 38c8a77b9 and this, an idle machine, 20 edits each): a
check after a body edit 1.04 s to 0.108 s (medians), after an edit that leaves a parse error 0.38 to 0.084 s; the first
edit after the program is open takes 0.4 to 0.6 s (the definitions' answers taken). The replay above: 26 checks of 0.07
to 0.09 s while typing, one per key, completion after `Tag::` 0.26 s, signature help after `(` 0.27 s (master: 12 checks
of 0.31 to 0.46 s, 0.58 s, 0.74 s). Left of the 0.1 s: reading the sources (each file's path made again, the unchanged
texts copied, the config:: scan of every text, the replay's fingerprint) 35 ms, codegen's pass over the definitions 25 ms,
walksReading's scan of every walk 15 ms.

**Queries** read the kept program: every name's `resolved` declaration and every declaration's own
name, found by token (`occurrencesIn`, one walk of the file, cached until the next check).

| request | answer |
|---|---|
| `textDocument/hover` | the declaration as written (to its body or initializer; a type alias's type, a later declarator's own text, `i32 height` in `i32 width = 1, height = 2;`), its kind and qualified name, an expression's type, the declaration's comments: the `//` lines and `/* */` or `/** */` blocks right above it (above its template header, attributes, `extern "C"`; no empty line between, none on the line of the code before them), and the comment after it on the line where it ends when it is written on that one line or the comment is marked as its (`/**<`, `///<`, `//!<`), without their marks; a definition with none has its declaration's (tests/lsp/comments.jsonl, 2026-12-02); on `sizeof(T)` or `alignof(T)`'s keyword its value (`sizeof(Big) == 144`), from the layouts the check's code generation gave the classes (none while errors stop code generation, or in a template where T has no value); on `static_assert` whether it holds or fails, with a comparison's operand values (`fails: sizeof(Big) <= 256 (320 <= 256)`) (tests/lsp/constants.jsonl, kovarex 2026-11-20) |
| `textDocument/definition` | a class's definition, a member function's or a static data member's out-of-line definition, else the declaration; on `This` (alone or as `This::`), the class or enum it names, as hover does; on a class's name in a construction (`RidingState(direction)`, `T{a}`, `new T(a)`), the constructor overload resolution gives it, when the class declares one (kovarex, 2026-11-21); in a file with parse errors (a line being typed), a name the check resolved nowhere is looked up by its spelling as completion looks it up (`A::B::name` among the scopes so named), each overload of a function so named (a `return agui::iconButton` with no `;` above the old body it replaces went nowhere until 2026-11-28: agui::iconButton has four; tests/lsp/scopes.jsonl, tests/lsp/incomplete.jsonl) |
| `textDocument/declaration` | a definition's in-class declaration (one declaration for both: `canonical`; the resolver links a static data member to its definition only, so the server keeps the way back) |
| `textDocument/references` | every name in the program resolved to the declaration or its other declarations; an index of all files made on the first request after a check, on all threads. A virtual function's are also those of what it overrides and of what overrides it (kovarex, 2026-11-09: a call through the base is listed on an override), not a sibling's or an overload's. A constructor's are also the constructions overload resolution gives it (`chooseConstructor`, the rule codegen uses), written with the class's name or none: `T x(a)`, `T x{a}`, `T x = a`, `T(a)`, `T{a}`, `new T(a)`, member and base initializers, an argument's, a return's and an assignment's conversion; a construction in an instance's body (a library's `new T(forward<Ts>(values)...)`) is shown at the name the program's own code called to ask for the instance in the end (`emplace` in `this->suspendedContext.emplace(this)`, `makeUnique`, `emplace_back`: the resolver's root request, InstanceRecord::rootFile). An operator function's are the operators that call it (`a + b`), a conversion operator's the conversions it makes (`i32 n = object`, `if (object)`); a destructor's, its name's (no implicit destruction). A copy or move counts only for the copy or move constructor itself. A class or enum a union enum class's alternative holds (`{Move, Pos}`) is also used where that alternative's creator is called (`Action::Move(1, 2)`, kovarex 2026-11-18), not where a function of that name the union declares itself is; a name the parser copies into what it writes (an anonymous struct alternative's member type into its creator's parameters) is listed once (tests/lsp/unions.jsonl). 0.6 s on the game for the first constructor asked after a check (`kpp --lsp` logs each request's count and time; `KPP_LSP_TRACE` set logs every method an editor sends) |
| `textDocument/documentHighlight` | the name's declarations and uses in its file: the declarations and the uses that can change a variable's, data member's or parameter's value as writes (kind 3), the other uses as reads (kind 2): "Reads and writes" under "Code queries" (tests/lsp/queue.jsonl) |
| `textDocument/documentSymbol` | the file's outline: namespaces, classes and their members, enums, functions, variables |
| `workspace/symbol` | every declaration outside function bodies, exact names first, then prefixes, substrings and the query's letters in order; 200 at most |
| `textDocument/completion` (`.`, `>`, `:`) | after `.` and `->`: the members of the class the expression before is (names, calls, indexing and `this` chained; its bases' members after its own), each with its declaration as the detail; right after `this`, only what an object names (data members and member functions, not statics, nested types or aliases); after `X::` (or `A::X::`, matched as written): the names declared in X, a function declared only by its definition outside the namespace among them (`IconButton& agui::iconButton(...) {...}`: missing until 2026-11-28, tests/lsp/incomplete.jsonl), and when X is a kpp enum (a typed union's Tag, or an alias of one) its enumerators and static built-ins (count, values, fromStr, UnderlyingType); after a value of an enum's `.`: its instance built-ins (str, enumeratorName, isValid) alone; the compiler's own names (`__tag`) never; a built-in's detail is its declaration as written (`static std::Optional<E> fromStr(const char* text)`); after `This::`, the enclosing class's or enum's statics, nested types and enumerators (an unscoped nested enum's too), its bases' after its own; else the function's parameters and locals declared before, its class's members, and the top-level names starting with what was typed (300 at most, `isIncomplete` past that). A token that starts at the caret is after it: `RidingState::|)`, the `)` an editor closed the call with, is completed as `RidingState::` (it gave nothing until 2026-11-21, tests/lsp/scopes.jsonl) |
| `textDocument/signatureHelp` (`(`, `,`) | the overloads of the function called (a member after `.` and `->`, a scope's after `X::`), each parameter's range in the label, the argument the cursor is at |
| `textDocument/prepareRename`, `textDocument/rename` | below |
| `textDocument/codeAction` | below, "Quick fixes" |
| `textDocument/semanticTokens/full` | every resolved name and declaration's own name by kind (namespace, type, class, enum, struct, typeParameter, parameter, variable, property, enumMember, function, method), `declaration` and `defaultLibrary` (the standard library's) as modifiers; kppKeyword for kpp's own words where the parser takes them (`check(`, `require(`, `fail(`, `requireThrows<`, `checkThrows<`, `assert(`, `fallthrough;`, `nameof(`, `implicit`, `This`, `super`, `when`, `test`, `suite`, `depends`, `tags`, `generate`, `caller`, `import`, a config declaration's `config`...; in test code skipped without `--tests`, as a check of a program without tests saw it before 2026-11-08, by their neighbours), drawn bold in a keyword's color (Visual Studio's "kpp Keyword", VS Code's `kppKeyword`), while a method `obj.check(x)` stays a method (tests/lsp/colors.jsonl). `super` (built in, design.md 23f) is a kpp word too; its hover and go to definition are its first base's, the class (tests/lsp/navigation.jsonl) |

**Names in a template's own body.** The resolver leaves unresolved in a template's own tree the names that
wait for its arguments, also ones that do not depend on them in the end (`SerialiserHelper<Serialiser>::save(this,
value)` in the member template `Serialiser::operator<<`, `SerialiserHelper` too); each instance's copy
(InstanceCopier) resolves them. A file's names (occurrencesIn: go to declaration and definition, hover,
references, highlights, semantic tokens) take such a name's meaning from the copies of the file's nodes
(GlobalScope::forEachInstanceCopy) where the original tree has none and every copy agrees (two
instances' copies of one declaration, a local or a class template's member, are one). Where the instances call
different overloads of one function (the game's `save`: the template for most types, the NoiseRegisterIndex one),
go to declaration and definition list each of them, hover shows the first and says how many there are,
and references count the call as the first's. A name meaning one thing in one instance and another in another
(`v.describe()` for an Apple and a Pear) means none, and a template with no instance shows nothing
(tests/lsp/templates.jsonl, 2026-11-18). On the game a file's copies cost 3-7 ms on the first query after a check.

**Rename never misses a use silently.** Every identifier spelled like the old name in the program's
own files must be accounted for: a name the compiler resolved to the declaration (or to one of its
other declarations; a class's constructors and destructor count as the class), a qualifier naming it
(`Shape` in `Shape::area`, `Shape::count = 2` too, `this.Shape::area()`, `Shape::Alias::value` through an
alias), a constructor's member initializer naming it (or naming a base of a base),
the same names in template instances' copies; or a name resolved to something else, which is left
alone. A union enum class's alternative is one name with the creator the parser writes for it: renaming
its tag (`Action::Tag::Move`, at the alternative or a use) or a call of its creator (`Action::Move(...)`)
renames both, every creator call included, and the tag's references list the creator's calls (kovarex,
2026-12-04: InputAction::RotateEntity renamed to Rotate had left its creator's calls as they were); a
function of that name the union declares itself keeps its name (tests/lsp/unions.jsonl).
`This` is a keyword, not the class's name: renaming a class leaves each `This` as written,
and a rename started on it is refused ("rename Shape at its name"); through `This::count` the member
renames as through `Shape::count`. A name the compiler did not resolve (a template's dependent name
with no instance), a token that means the declaration in one instance and something else in another,
or a use in the standard library makes the rename an error that names the place. It is refused too
for an imported C or a standard library declaration, a constructor, destructor or operator, a
virtual function (its overrides would keep the old name), C linkage, a new name that is no
identifier or is a keyword, and a new name that would change what another name means: a member the
class or a base already has, a name used anywhere in a local's function, and, for everything else,
any declaration outside function bodies so named (one global scope). The edits are returned, not
applied: the editor applies them, and the next check is the build that confirms them.

**Rename onto an existing member merges** (kovarex, 2026-11-17: InputAction::getType onto the typed
union's own `tag()`). When the new name is the one member so named in the class and its bases, a
function of the same type (parameters and return), constness, volatility, reference qualifier and
staticness, neither function a template, virtual or under a `when`, and no derived class declares the
name, every use of the renamed function names that member and its declarations are removed (a whole line
when nothing else is on it, its line break too); `mergeInto` and `declarationSpan` in lsp.cpp. Another
member so named is refused, saying why (overloaded, not a function, another signature, a derived class's).
The rename covers the checked cell's program only: a target it does not build keeps the old name.

**Quick fixes** come from the diagnostic's message, so the compiler states each fix once, for the
command line and the editor alike. A mechanical error ends, before any parenthesized note such as
`(design.md 8)`, with one of two clauses, OLD copied from the source where the error points:
``write `NEW`, not `OLD` `` replaces OLD with NEW (``write `this.width`, not `width` ``);
``remove `OLD` `` removes it (``remove `explicit` ``, ``remove `break;` ``) with the spaces after it,
before it at the end of a line, or its whole line when nothing else is on it. The server offers the
fix only when OLD starts at the diagnostic's position or occurs once on its line; a message without
either clause has none. The fixes are `quickfix` code actions with the edit in them (`isPreferred`).

Gaps: an operator has no name token, so it is not found by position; completion and signature help
look a name up from its nearest resolved spelling before the cursor, the enclosing class and the
top-level names, not with the resolver's own lookup (a using-directive's names are missed).

**Tested** by tests/lsp.ps1 (in run_tests): a scripted session (tests/lsp/session.jsonl) on
tests/lsp/program, every message the server sends compared with tests/lsp/session.expected: the
first check, hover on a function, a data member and a local, definition, references with and without
the declaration, the outline, a workspace symbol, rename of a local, a function and a class (its uses
as a template argument too) and four refusals, signature help, semantic tokens, completion after
`.`, `->` and `::` and of a prefix, diagnostics of a misspelt member (codegen's), a misspelt name (the
resolver's, with its column), a type error, a parse error (the token's range), each cleared when
fixed, and closing a document. `--check-each-change` makes the check run after every change, so the
transcript does not depend on timing. Thread E's tools/vscode/test/lsp-smoke.js (what the editors'
clients rely on) runs against `kpp --lsp` in run_tests when Node.js is found.

**Measured on the full game** (scratchpad lspmeasure.py: a client that times each request from its
send to its answer; the converted tree of the resolver thread's worktree, 2026-10-31 19:19, frozen
copy, 0 diagnostics; run.cmd's sources and C include directories; kpp of this commit; the machine
85% busy with other threads). The first check is the whole program from scratch; a request waits
for the check of the documents as they are, so "after a body edit" is the check plus the answer.

| what | time |
|---|---:|
| first check (front end and codegen of the whole program, from scratch) | 11.4 to 11.8 s |
| check after opening a file, no change (the previous build's output again) | 0.18 to 0.41 s |
| hover, first in a file (its names found) | 6.9 ms |
| hover, definition, again | 0.1 ms |
| references, first after a check (the index of every file) | 0.72 s |
| references, again (7 results) | 0.1 to 0.2 ms |
| documentSymbol (15) | 0.2 ms |
| workspace/symbol, three queries (157 to 200 results) | 13 to 16 ms |
| diagnostics after a body edit (a statement added to `BuildEntityAchievement::gained` and taken out, three times each) | 0.92 to 2.07 s |
| of it: reading every source again / parse / walk / lexed again for the report | 0.09 to 0.23 / 0.03 to 0.07 / 0.10 to 0.27 / 0.06 to 0.19 s |
| diagnostics after typing an error (an undeclared name) | 8.0 s |
| diagnostics after fixing it | 17.4 s |

The requests of steps 3 and 4, the same tree and machine (scratchpad lspmeasure2.py), in
BuildEntityAchievement.kpp: semantic tokens of the file 7.4 ms (first) and 0.3 ms; signature help in
`TimeUtil::timeFormat(` 2.0 to 2.5 ms; prepareRename 0.1 ms; rename of `builtCount` (every
identifier so spelled in the program accounted for, the instances' copies walked) 1.1 to 2.5 s, 8
edits in one file, which are all of its 8 uses (three other classes' members of that name are left
alone); completion after typing `this->` 1.96 to 3.39 s (the check: the line does not parse, so
the front end runs from scratch and codegen not at all), 35 members, 0.2 ms when asked again;
taking the line out again 12.7 to 17.1 s (from scratch, codegen in full).

What makes the slow ones slow is where the compile server stops being incremental, not the
language server: codegen keeps its session only when the program has no codegen error
(codegen.cpp, `keepTexts`), so a check with an error is codegen in full; and a kept build with
checker errors in the edited file is not taken incrementally ("the file has checker errors"), so the
fix is a build from scratch; a file that does not parse (a line half typed) is a front end from
scratch too. On the older conversion in factorio-in-kpp (d9080751), which has 109 format errors under
today's compiler, every check after an edit was codegen in full (8 to 10 s) for the same reason.
Errors as you type need these paths to take a program with errors (codegen's session kept with the
failed functions marked, a file's checker errors kept per unit so that its walk can take them back,
a body that does not parse checked as an error body); reported to the codegen and resolver threads. Smaller items: every check reads all 4,126 sources again although the
language server knows which document changed, and lexes them again for a report nobody reads.

Since then (resolver thread, [compile-speed.md](compile-speed.md), "Edits with errors stay
incremental"): a file with checker errors and a body that does not parse stay on the incremental
path, the sources are read only when their stamp changed, and nothing is lexed again under
`--quiet`. The same measurement: completion after typing `this->` 0.31 to 0.40 s, taking the line out
0.49 to 0.72 s, a body edit 0.39 to 0.44 s; an error typed and fixed were still 7.7 to 10.8 s, codegen
in full both times, until codegen kept its session across errors (006315e6): with both, master
d336a43e, every check of the session is 0.17 to 0.44 s (an error typed 0.35 to 0.37 s, fixed 0.37 s,
`this->` 0.17 s, the line taken out 0.35 to 0.42 s).

## Code queries (2026-12-02)

An agent (Claude Code, a script) reads a program with grep and whole files: a name's uses are every line
that spells it, a class's members are its file read top to bottom, and a comment is found by reading
around a line. kovarex asked (2026-12-02) for the compiler to answer instead: where a function or class is
used, a class's data members and methods, a method's comment, its code. `kpp query` answers from what the
compiler resolved, as the language server does, by name rather than by a place in a file.

**Command:** `kpp query [--target T] [--configuration C] [--set NAME=VALUE] [--no-server] TOOL [WORDS]
[--PARAMETER VALUE]...` in a project's folder or below it (build.kpp found upward; without one, the folder
is the program). The cell is a language server's (debug and every target by default; `--tests` added when
the program has test code). The words after the tool are its names, texts or files, one or several, each
answered in turn ("Several in one call" below; `test Stacking::Empty` and `Box::operator ==` are one name
each); `kpp query --help` lists the tools:

| Tool | Answers |
|---|---|
| `find TEXT... [--limit N]` | the declarations whose names match: exact first, then starting with it, holding it, and (only when none holds it) holding its letters in order; one line each, kind, qualified name, `path:line`. `Box::` lists Box's names, `geometry::sq` looks in geometry |
| `declaration NAME... [--line N]` | each declaration of the name as written (a signature, an alias's type, a variable's type and initializer, a template's header), its comment, and its definition's place when that is elsewhere |
| `members NAME... [--what all\|fields\|methods\|types] [--inherited] [--filter TEXT]` | a class's, struct's or enum's members by group, each with its line, its access (in a class), its declaration and its comment's first line; its friend classes last (`friends:`); an enum's built-ins (`count`, `str()` ...) on one line; `--inherited` adds the bases' public and protected members, an overridden one once |
| `references NAME... [--line N] [--limit N] [--access read\|write]` | every use the compiler resolved, by file and line, each with the function it is in and the line's text (a virtual function's through what it overrides and its overrides, a constructor's constructions); a variable's, data member's or parameter's each marked `read` or `write` and the writes counted, or with `--access` one kind alone ("Reads and writes" below); then the places where the name appears and nothing was resolved: code the cell does not compile (`if constexpr`, `when`: "not compiled in this cell") and templates no instance uses |
| `callers NAME... [--line N] [--limit N] [--access read\|write]` | the functions with a use, each once, with the place of its first use and the number of uses; of a variable or data member, `writes` on those that write it, or with `--access` only the functions that write it (or read it) |
| `body NAME... [--line N] [--limit N] [--full]` | the text with line numbers and the comment above it: a function's definition (an out-of-line member's, with its in-class comment), a variable's declaration, a test, a class or enum; one of more than 60 lines as an overview, its functions written over several lines folded ("A class's overview" below), `--full` its whole text |
| `implementations NAME... [--line N]` | a class's derived classes at every depth, or a virtual function's overrides |
| `tests NAME... [--line N] [--limit N]` | the tests that reach it (their code uses it, or calls what does, at any depth), each with its place and the functions between, or by suite when more than `--limit` (50), after those whose own code or suite uses it; those that reach it only through a call of a virtual function apart, with the call; the likeliest of many; then the test runner's arguments that run them ("Which tests run it" below) |
| `rename NAME --to NEW [--line N]` | renames the declaration in the files themselves, as the language server's rename edits them, or refuses and says why; the places changed, by file, and the lines made longer than 130 characters ("Rename" below) |
| `outline FILE...` | a file's declarations nested as they are, each with its line, kind and declaration |
| `check` | what was checked (target, configuration, with its tests) and its errors and warnings, `path:line:column: severity: message` |

A name is written as code writes it, and the tail of a qualified name is enough (`grow`, `Box::grow`,
`geometry::Shape::grow`); a class's member that only a base declares is found there, as C++ finds it
(`Inserter::isActive` is UpdatableEntity's); `--line`, or `NAME:LINE` for one name of several, picks one of several
declarations (overloads) by the line `find` or `declaration` gave (`Box::grow:14`), else by a line its text holds,
as a use's line in `references` gives the function it is in. A friend class's declaration (`friend class Train;` in
RollingStock) names the class declared elsewhere: it is no declaration of that name (`Train` is the class alone, not
also `RollingStock::Train`) and `members` lists it under `friends`, not among the types (329 classes of the game are
befriended so, and `members Train` answered with RollingStock's friend, empty, until 2026-12-03). Tests, fixtures'
tests, generators and suites are named as written (`test BoxGrows`, `test Stacking::StartsWithBoxes`, `suite
Stacking`), not by the functions the parser writes for them, which no answer shows (nor a test's registration, a
fixture's class or the test runner's sources); a `--tests` build's renamed main is `main`. Places are `path:line`,
the path from the project's folder (the standard library's absolute). The exit code is 0 for an answer, 1 for none
(no such name, file or line: the message lists the names most like it, or the declarations to pick from) and 2 for a
request the tool does not take. While the program has errors an answer ends with a note: a use in code an error
leaves unresolved is not in it (`check` lists them).

**Reads and writes** (lsp.cpp, WriteFinder; kovarex asked on 2026-12-02, for agents and for people reading
code): each use of a variable, a data member or a parameter is a write when it can change the value, and
otherwise a read. A write is the left side of an assignment (`=`, `+=` ...), the operand of `++` or `--`, the
object of a call of a non-const member function or operator that has no const one of its name and parameter
count beside it (`push_back`, `clear`, a String's `<<`; not `operator[]`, `begin` or `find`, which a
non-const object calls to read as well), an argument bound to a non-const lvalue reference (`std::swap`'s;
not a const argument of a template's `T&`), `std::move`'s argument, and the operand of `&` unless it is
const, compared (`&stack == &this.heldStack`) or bound to a pointer to const (a parameter's, a local's). A
write to a member or an element of a value writes the value too (`a.b.c = 1` writes c, b and a; `p->c = 1`
and `p[i] = 1` read p), and so does a write through the non-const reference a member function returns
(`a.back() = 1`). A local non-const reference that is written through writes what it was bound to, at the
line it was bound (`i32& sum = this.boxes; sum = 0;`, a range for's `auto& e`). A member initializer
(`: radius(radius)`) writes its member. Every other use is a read: a constructor's argument, a forwarding
reference's (`T&&`), and a use whose iterator or pointer is written through later (`std::sort(v.begin(),
v.end())`). `references` marks each line of such a name's uses `read` or `write` (a write when any use on it
writes) and counts the writes in its first line; `--access write` keeps the lines that write, `--access read`
those that read, so a line that does both is in each. `callers` notes `writes` on the functions that write
it, and `--access` keeps the functions with a write, or a read, among their uses. The language server's
highlights show the same split: documentHighlight's kind is write (3) for the declarations and the writes,
read (2) for the other uses (tests/query/project/src/Stock.kpp, tests/lsp/queue.jsonl).

**Which tests run it** (Lsp/Queries.hpp, Queries::tests; an agent that changed a function asks which tests to run):
the tests whose code uses the declaration, or calls a function that does, at any depth: from its uses outward
through the functions they are in (a use in a member's initializer is the class's constructors', a constructor's
uses are its constructions, an operator's its operators), stopping at a test (a fixture's test, a generator: what
the parser writes for them), and never through the test runner's code. A virtual function is reached through its
own calls and through those of what it overrides, which run it only for its class's objects: a test that reaches
it only through such a call is counted apart, with the call nearest to the declaration (`UpdatableEntity::update
running Inserter::update`), for the game's tests that run its update loop reach every entity's update that way.
The tests too many to list (more than `--limit`) are given by suite, `Inserter 76 of 100`, after those of them whose
own code, or a function of their suite's they call, uses the declaration, each with its place and the runner's
arguments that run just them: the tests a change to it is checked by first (on the game, 7,463 tests and 13
generators reach `TrainStop::setPriority`, and the 7 TrainPriorities tests that call it come first; an agent asked
which tests to run looked for them with `callers`, in the benchmark of 2026-12-03). Of the tests too many to list
and of those through a virtual call, those whose code, or a function of their suite's they call, names the class (the
declaration's, or one derived from it) are listed as the likeliest to run it: code that runs for the objects there
are (an entity's update, a train's) runs where a test made one. Through a virtual call, the class is the override's
that the call runs when that is the same object's (the declaration's class or one derived from it:
`Entity::getPictureBox` through `SpiderVehicle::getPictureBox`) or the declaration is in no class; not another
object's (`TrainStop::setPriority` through a `Character`'s override, which every test with a player has: the
likeliest were 161 tests that name TrainStop, TestScenarioGui or Character, and are the 129 that name TrainStop).
A use in a global's initializer, which runs before the tests (or takes a function to call later), is a note.
Then the test runner's arguments that run them (tests.cpp, its command line): a `--filter` of each test's name,
`Suite.Name`, `"> name"` outside a suite (the runner's `FILE > name`), `Suite.Generator.` for a generator's tests,
or `Suite.` when every test of the suite is there and the filter takes no other suite's test (a filter matches a
part of a name: `Area.` would take `BoxArea.Volume`); a run for the untagged suites and one for each tag
(`--tag slow`), each in as many command lines as it takes, up to 4 of 7,900 characters (cmd.exe takes 8,191);
past that the suites whole, and past that "run them all". The tests a filter takes besides are named.
On the game (as below, the server running): `tests Inserter::setHandPosition` 3 tests in 0.17 s;
`tests Inserter::handHeight` 4, and 7,797 through a call of a virtual function, of which 256 name Inserter, in
2.3 s; `tests Inserter::moveHandTo` none but through `UpdatableEntity::update`'s calls (7,788 tests and 13
generators), of which 260 name Inserter (76 of the Inserter suite's 100), their filters in 3 runs, in 4.2 s; `tests Train::update` 6,214 tests and 12 generators through the
trains' loop, which every test that updates the game runs, of which 176 name Train, in 2 runs, in 2.1 s;
`tests MapPosition` 7,782 tests and 13 generators: run them all, in 4.7 s. What the compiler cannot tell is which
objects a test makes: a coverage run with `--coverage-tests` (design.md 28) records which tests ran each place.

**Rename** (Queries::rename; for an agent, one call instead of an edit of every file that names it): the language
server's rename ("Rename never misses a use silently" and "Rename onto an existing member merges" above; lsp.cpp,
renameEdits, which both use) of the declaration the name and `--line` give, its edits written to the files: each
file only when it is still as the program was checked, else none ("changed since the program was checked: ask
again"). It refuses as the editors' rename does (a place named from the project's folder), and the next query
checks the renamed files. kpp --mcp's rename is the one tool that is not read-only (its annotations say so). A
token the parser copies into what it writes stands at the written one's place, and both were edits of the same
range: a fixture's base class (`test StartsWithBoxes : Shelf(3)`) became `Rack3)` here, and the editors' rename of
it was two overlapping edits, which VS Code refuses; one edit now. A class or enum whose file is named after it
(code-style.md) keeps the file's name, and a note says to rename the file too. Another names the lines the rename
made longer than 130 characters, the style's limit, numbered as the files are written now (a line longer already
is not one of them): on the game, `rename TrainStop::controlBehavior --to stopControlBehavior` made two lines of
127 and 130 characters 139 and 142, and of the benchmark's four sessions that renamed it, three left them so. On the
game (wube/kpp-factorio 88f2281d, 4 cores, the compile server running): `rename Inserter::handHeight --to
handLift`, 18 places in 2 files, in 2.5 s; `rename Inserter::getHandPosition --to handPosition`, 4 places in 3
files, 2.6 s; `rename TransportLine --to BeltLine`, 273 places in 23 files; `check` after the first and the third:
no errors, in 26 s.

**Several in one call** (lsp.cpp, answerQuery; kovarex, 2026-12-03, after the benchmark of that day): every tool but
`rename` and `check` takes several names (`find` several texts, `outline` several files), each answered in turn as
it would be alone, a blank line between. In the benchmark's open question on the game (what a train stop's trains
limit does), the sessions with the queries asked about one name a call, about 40 calls each, and each call is a
model turn that reads the conversation again: many small calls cost more than a few broad ones, and the sessions
without the queries, which grepped many terms at once and read four or five places a command, took 13 calls and cost
no more. On the game (wube/kpp-factorio 88f2281d, the cloud container of the measurements below), `body` of the five
functions that `callers TrainStop::setColor` lists is one call of 0.29 s and 160 lines, against five of 0.14 to 0.19
s each that give the same lines: four model turns fewer. A name that fails (no such name, no declaration at its
line) says why in its place, and the query fails (exit 1, `isError`) only when all do; `--line` is each name's that
has no `:LINE` of its own; `find` heads each list with the number of names that match its text when there are
several. On the command line each word is a name, but for the words of one (`test Stacking::Empty`, `Box::operator
==`, and while a `<`, `(` or `[` is open); kpp --mcp's `names`, `texts` and `paths` are lists, of which a string is
one value. `NAME:LINE` picks, of several declarations so named, the one whose name is on that line, else the one
whose text holds it: a use's line from `references` names the function it is in, of overloads too (`body
Ledger::add:82`).

**A class's overview** (Queries::body and foldMembers; kovarex: "if it means whole class with all function bodies,
it is probably too much as some classes can be thousands of lines big"): `body` of a class or enum of more than 60
lines gives its text with its line numbers, comments, data members and one-line functions as written, and each
function written over several lines as one line, `N-M`, its signature's last line as written, `{ ... }` (`: ... {
... }` for a constructor's initializers) and its number of lines. A nested class or enum is shown so too, or as one
line `N-M class Archive { ... }` when that still leaves more than 30 lines; a data member of more than 3 lines (a
table's initializer) is its first line and `...`. A note ends it: `body CLASS::NAME` gives a member folded so, with
the comment above it (`NAME:LINE`, a line of it, picks one of several so named), and `--full` the whole text, as
`body` gave it before. `members` stays the index without the code: each member on a line, by kind. On the game
(88f2281d): TrainStop's 825 lines are 186 (8,801 characters instead of 34,141), Train's 1,262 are 245, Inserter's
2,979 are 457, Character's 4,942 are 850 and LuaEntity's 8,149 are 2,771, 1,549 of them its Lua API comments;
TrainStopLimitLogic's 147 are 16. A third of an overview's lines are the empty lines between functions, kept as
written. `body` stops at 400 lines unless `--limit` asks for more, so of Inserter's overview it gives 400 lines and
says how many are left.

**Answered by the compile server** (server.cpp, queryThroughServer; lsp.cpp, answerQuery and
Lsp/Queries.hpp): a query is a request of kind 3 to the server of the project's folder and the cell's
options ([compile-speed.md](compile-speed.md), "The compile server: protocol"), started first when none
runs. The server checks the program as the language server does (buildInThisProcess, kept between
queries): when no input changed since the last query the check replays and the kept program and its
indexes are used as they are, else it is checked again incrementally. So every answer is of the files as
they are now, with no editor and no saving to wait for, and the next answer costs the query alone. The
client's environment is an input, each variable of it, as for a build: a query from another one (`kpp query`
in a shell beside `kpp --mcp`, two sessions in one folder) is checked again, and when that check finds no file
changed, the program and its indexes are kept as they are too. Until 2026-12-03 they were dropped: the next
`references` or `callers` indexed the uses of every file again, 2 to 3 s on the game with the cloud's 4 cores
each time the client changed (two benchmark sessions in one checkout spent 18 and 24 s of their 71 and 76 s
so). The server exits after an idle hour as a build's does (`kpp --stop-all-servers` ends it at once). With
`--no-server`, or when no server can be reached (the client says why), the query checks the program in its
own process.

Measured in the cloud (Linux, 4 cores, compiler/tests/query/project, eight files with the standard
library): the first query 0.32 s (the server started and the program checked), each next one 8 to 20 ms
(`references` the slowest: the uses of every name indexed once per check), a query after an edit 16 to
24 ms; with `--no-server`, 0.19 to 0.24 s each.

On the game (wube/kpp-factorio 201f5fe8 in the same container, `kpp query --set buildNumber=87995`: every
target, debug, with its tests): the first query 36 s, after which the server holds 7.5 GB; each next one
0.1 to 0.2 s, 85 ms of it the server's check that no file changed (it reads every source); the first
`references` or `callers` after a check 1.3 s (the uses indexed), a constructor's first 0.55 s (its
constructions). After an edit inside a function body a query takes 0.8 to 1.8 s (those bodies checked
again), after a new data member 25 s (the program checked again whole). The 13 tasks of the study that
led here (the doc "kpp code queries for AI agents") took 35,886 tokens in 18 calls through `kpp --mcp`
(each call's input and output in Claude's tokenizer, plus 25 a call), against 38,234 with the prototype,
92,338 with an expert's grep and 475,207 with grep and whole files read.

**For an agent: `kpp --mcp`** (lsp.cpp, runMcpServer): the same tools as a Model Context Protocol server,
which an agent starts in a project's folder and asks on stdin and stdout, one JSON-RPC 2.0 message a line
(the protocol's versions 2024-11-05 to 2025-11-25 alike: tools alone, answering text, which each of them
has). `kpp --mcp [--target T] [--configuration C] [--set NAME=VALUE] [--no-server]` serves one cell.
`initialize` tells the agent what the tools are for and when to prefer them to grep (its instructions),
`tools/list` gives each tool with its parameters as a JSON Schema (kpp query's option names: `texts`,
`names` and `paths`, lists of strings, of which one string is taken as one, as is a request's `query`, `name`
and `path`, their names of one value before 2026-12-03; rename's `name` and `to`; `line`, `limit`, `what`,
`inherited`, `filter`, `full`), marked read-only, and each `tools/call` is
a query of the cell, answered as `kpp query` answers it: through the compile server, which keeps the
program for the next call and for the next session's, or with `--no-server` in this process, which keeps
it between calls. The answer is the text `kpp query` prints, with `isError` where it exits with 1 or 2 (no
such name; an argument the tool does not take, of another type or not among its values, said so that the
agent can correct it). An unknown tool is error -32602, a method other than `initialize`, `ping`,
`tools/list` and `tools/call` -32601, a line that is no JSON -32700, one that is no request object (a batch)
-32600; notifications are not answered. Claude Code starts it from a project's `.mcp.json` (`claude mcp
add --scope project kpp -- kpp --mcp` writes it):

```json
{"mcpServers": {"kpp": {"command": "kpp", "args": ["--mcp"]}}}
```

(`command` is the kpp to ask: one on the PATH, or its full path.) Tried with the protocol's Python SDK (mcp
2.3.0, its stdio client) on compiler/tests/query/project: the versions agreed on 2025-11-25, the tools
listed and called as the SDK expects; the first call 0.33 s (the server started and the program checked),
the next ones 1 to 16 ms (with `--no-server` 0.19 s, then 0 to 13 ms).

**Tests:** compiler/tests/query: `queries.txt` is a session of 104 queries on `project/` (every tool, names of
each kind, a test, a fixture's test, two overloads, code the debug configuration does not compile, a template
no instance uses, an edit that adds an error and one that fixes it, another directory, another client's
environment and an edit made then, the release configuration, several names in one query, a class of more
than 60 lines and its overview (Ledger.kpp), a
friend class, the requests the command line refuses), each answer as `queries.expected` has it; `run_query.py`
runs it through the compile servers and again with `--no-server` (each query in a copy of its own), and both
must answer alike (run_tests' `query`; Linux CI's "code queries" step). `mcp.jsonl` is a session of 28
messages to `kpp --mcp` (initialize, tools/list, calls of ten of the tools, of several names too, a cancelled
request's notification, arguments the tools refuse, an unknown tool and method, a newer protocol version, a
line that is no JSON, a message with no method, an answer to no request, a batch), sent one at a time, each
followed by a ping whose answer ends what the server wrote back to it; `mcp.expected` has each line and those
messages, and the session runs through the compile servers and with `--no-server` alike. `--update` writes
`queries.expected` and `mcp.expected` from a run.
