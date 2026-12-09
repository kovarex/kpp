#pragma once
#include "server.hpp"
#include <functional>
#include <memory>
#include <vector>

struct ParsedFile;
class SymbolTable;
class GlobalScope;

// The language server (docs/editors.md, "The language server"): `kpp --lsp [OPTIONS SOURCES]`,
// started by an editor, speaks the Language Server Protocol as JSON-RPC on stdin and
// stdout. It builds the program's front end in this process as a compile server does (kept between
// builds, incremental where it can be), with the editor's unsaved buffers standing for their files,
// and answers from what that build resolved. Without sources it checks the project of the editor's
// workspace (build.kpp, found from the workspace folder up), or the workspace folder itself.
// --check-each-change: a check after every change (tests: the transcript does not depend on timing).
// --read-input-first: the whole input read before the first message is handled, every message queued as behind a
// long check (tests\lsp\queue: changes taken ahead of a check, caret requests, cancellations).
int runLanguageServer(int argc, char** argv, CompileFunction compile);

// Code queries (docs/code-queries.md): `kpp query [CELL] TOOL [ARGUMENTS]`, what an agent asks of a program by name (a
// declaration, a class's members, a function's uses, callers and body ...), answered as compact text by the compile
// server of the project's cell (server.hpp, queryThroughServer), which keeps the program checked for the next.
int runQuery(int argc, char** argv, CompileFunction compile);
// The fixes the diagnostics state (docs/build.md, "kpp fix"): `kpp fix [CELL] [--no-server]` in a project's folder
// checks the program as `kpp query check` does, makes every exact fix ("write `NEW`, not `OLD`", "remove `OLD`":
// fix.hpp) in the project's own files and checks again until none is left. The exit code: 0 no error left, 1 some, 2
// a command line it does not take.
int runFix(int argc, char** argv, CompileFunction compile);

// The code queries as the tools of a Model Context Protocol server (docs/code-queries.md): `kpp --mcp [--project DIR] [--target T]
// [--configuration C] [--set NAME=VALUE] [--no-server]`, started by an agent (Claude Code's .mcp.json) in a project's
// folder, speaks JSON-RPC on stdin and stdout, one message per line; each tool call is a query of that cell, answered as
// kpp query answers it.
int runMcpServer(int argc, char** argv, CompileFunction compile);

// A query's answer from the program as its files are now, in this process (a compile server's, or a client's that
// reached none): the cell's options (`--target T`, `--configuration C`, `--set NAME=VALUE`) in the current directory,
// the project's folder, checked first (from the program kept for the last query where it can be); arguments: the
// tool's, a JSON object. self: the kpp the client ran (its standard library is the one checked). The exit code: 0 an
// answer, 1 none (nothing of that name, a file the program does not have), 2 a request it does not take.
int answerQuery(CompileFunction compile, const std::string& self, const std::vector<std::string>& cell, const std::string& tool,
                const std::string& arguments, std::string& answer);

// The program the last build kept (main.cpp), for queries: f runs with it locked, so no build
// changes it meanwhile. False when no build was kept.
struct KeptProgram
{
  std::vector<ParsedFile*> files; // in the build's order: the standard library, the program, the configuration, the C import
  SymbolTable* symbols = nullptr;
  GlobalScope* global = nullptr;
};
bool withKeptProgram(const std::function<void(const KeptProgram&)>& f);

// The kept build taken out of the process (main.cpp), none left kept, and put back (replacing and
// freeing what is kept then; null: none): the language server keeps one per cell it checked (a
// target and a configuration), so that switching back is incremental.
struct KeptState;
std::shared_ptr<KeptState> takeKeptState();
void putKeptState(std::shared_ptr<KeptState> state);
