#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// The compile server (docs/compile-speed.md, "The compile server: protocol"). `kpp --server ARGS`
// is a client: it hands ARGS to a server process that builds them and streams back what the build
// printed and its exit code, starting the server first if there is none. `kpp --serve KEY` is the
// server; it is started by a client, never by hand.

// The build itself, with main's arguments (argv[0] is the kpp the client ran).
using CompileFunction = int (*)(int argc, char** argv);

// The client: argv without --server. Builds in this process if no server can be reached or the
// server ends without an answer, or by withoutServer where its caller gives one: a project's build
// (Project/Build.cpp), which links after kpp's build and reports it, builds in a kpp process of its
// own, since a build in this process ends the process when it is done (buildDone).
int runClient(int argc, char** argv, CompileFunction compile, const std::function<int()>& withoutServer = {});

// The server (`--serve KEY ORIGIN STAMP`): serves builds for its key until it has been idle for an hour (a project's
// cell: its build.kpp.user's serverIdleMinutes; a build's --server-idle MINUTES holds until the next build), the kpp it
// was started from (ORIGIN) no longer has the size and time STAMP, or a client asks it to stop (--stop-server,
// --stop-all-servers).
int runServer(const char* key, const char* origin, const char* stamp, CompileFunction compile);

// `kpp --stop-server ARGS`: stops the server for ARGS if one runs.
// Whether the compile server of these arguments (args[0]: kpp) in the current directory runs.
bool serverRuns(const std::vector<std::string>& args);

int stopServer(int argc, char** argv);
// The same without a word: whether one ran.
bool stopServerQuietly(int argc, char** argv);
// `kpp --stop-all-servers` (and `kpp --stop-all-servers`): stops every compile server of this user
// (of this %TEMP%), of any arguments and any kpp.
int stopAllServers();
// Stops every running server, of any arguments, whose arguments whose accepts (the client that
// starts a server keeps them in %TEMP%\kpp-server\KEY.args), and returns the arguments of each one
// it stopped. A record whose server has ended is removed.
std::vector<std::vector<std::string>> stopServers(const std::function<bool(const std::vector<std::string>& args, const std::string& directory)>& whose);

// Called by the build when it is done and only freeing what it built is left: a process exits on
// the spot (freeing costs seconds), a server answers its client first and frees afterwards.
void buildDone(int exitCode);

// Whether this build runs in a compile server (for its client).
bool servingBuild();

// A build in this process as a compile server runs one, for the language server (`kpp --lsp`,
// lsp.hpp): kept for the next, which is incremental from it where it can be, and what it printed
// captured into out and err instead of reaching this process's streams (they point at NUL after
// it); notes: what a server would log about it (why it was not incremental). One at a time.
// programKept: whether the kept program was left as it was: the previous build's output sent again (replayBuild), or an
// incremental build that found no file changed (asked from another environment, which a replay's fingerprint counts).
int buildInThisProcess(CompileFunction compile, std::vector<std::string> args, std::string& out, std::string& err,
                       std::vector<std::string>* notes = nullptr, bool* programKept = nullptr);

// A code query (`kpp query`, `kpp --mcp`; docs/code-queries.md), answered by the compile server of the cell's
// arguments (args: the cell's options, cwd: the project's folder), started first if none runs: it checks the program as
// its files are now and answers from it (lsp.hpp, answerQuery), keeping it for the next query. answer: the answer's
// text; exitCode: answerQuery's. False, with why, when no server could be reached or it ended without an answer.
bool queryThroughServer(const std::string& cwd, const std::vector<std::string>& args, const std::string& tool, const std::string& arguments,
                        std::string& answer, int& exitCode, std::string& why);

// A line in the compile server's log, from what it runs between its builds (a query's checks; nothing outside a server).
void logServerLine(const std::string& line);

// Step 3a: a server's build whose inputs are as the previous build's. fingerprint hashes every
// input (the sources, the configuration, the environment); outputs are the files the build
// writes, which --verify-incremental compares; left lists every file the build leaves (its modules'
// objects too), listed again when the build is kept. When the previous build had the same
// fingerprint, every file it left is as it left it (none removed, none changed) and the C headers it
// imported are unchanged (headersUnchanged), its stdout and stderr are sent again and its exit code
// returned: true. Otherwise false, and the build goes on and is kept when done.
bool replayBuild(uint64_t fingerprint, const std::vector<std::string>& outputs, const std::function<std::vector<std::string>()>& left,
                 bool headersUnchanged, int& exitCode);

// Forgets the build replayBuild would send again: the kept program went (kpp --lsp changes a cell's
// arguments, or its cell: replaying what another's arguments printed would be no check of these, and
// would leave no program).
void forgetReplay();

// Whether path, a file this server's last kept build left (replayBuild's left), is still as that
// build left it: not removed, not written since. False for any other file, and outside a server.
// Another server of the same outputs (Visual Studio's builds have --msvc-diagnostics, a terminal's do
// not) writes them too: its objects are not this server's program.
bool leftAsKept(const std::string& path);

// --verify-incremental: after a replayed build, the server builds again from scratch (through
// compile, with replay off) and compares what it printed and wrote: any difference is an error.
bool replayDisabled();

// The process's environment, as GetEnvironmentStringsW gives it (UTF-16 bytes).
std::string environmentBlock();

// A line in the compile server's log about the build running (nothing outside a server).
void logBuildNote(const std::string& note);

// The build running is the kept one with changed bodies checked again (step 3b): --verify-incremental checks it.
// unchanged: it found no file changed (a request from another environment), the kept program left as it was.
void noteIncrementalBuild(bool unchanged);
