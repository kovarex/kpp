#pragma once
#include "server.hpp"
#include <filesystem>
#include <string>
#include <vector>

// A project described by build.kpp (docs/build.md, "build.kpp"): `kpp` with no sources, in the
// project's directory or below it, builds cells of its targets x configurations matrix (`kpp
// [targets] [configurations] [--run ARGS] [--set NAME=VALUE] [--config NAME=VALUE]`), runs its
// executables' and libraries' tests (`kpp --test [names] [-- runner arguments]`), writes its IDE
// files (`--generate-visual-studio-files`,
// `--generate-vs-code-files`), and `kpp` alone in a console asks what to do. `kpp new` makes a
// project. Returns notAProject when the arguments are no project's (a build of the sources they
// name, or `--run FILE.kpp ARGS`, which runs that file); any other value is the project's exit code,
// a negative one too (a cell's kpp that crashed on Windows: 0xC0000005 is negative as an int, and it
// sent the arguments to the compiler, which said only `error: unknown option --no-server`).
constexpr int notAProject = -2147483647 - 1;
int runProject(int argc, char** argv, CompileFunction compile);

// How many values kpp's option arg takes, -1 when kpp has no such option (main.cpp). A project's
// command line passes kpp's options on and rejects every other.
int compileOptionValues(const std::string& arg);
// An option that is not kpp's, or lacks its value: the error, a hint at `kpp --help`, exit code 2.
int optionError(const std::string& arg);

// What a build and a project's build after it share (Driver/Link.cpp).
// --emit-asm (docs/build.md, "The assembly of a build"): the pieces of assembly a build of exe left beside it
// (EXE.emit-asm.s...: its modules', or its LTO link's) made the one file, in their names' order, and removed; false
// with why when there is none or file cannot be written. clearEmittedAssembly removes what an earlier build left.
bool joinEmittedAssembly(const std::string& exe, const std::string& file, std::string& error);
void clearEmittedAssembly(const std::string& exe);
// The sanitizer runtime files a --sanitize address build places beside its executable, by name (the ones its
// toolchain has as dynamic libraries alone); a program copied elsewhere needs them beside it there.
const std::vector<std::string>& sanitizerRuntimeNames();
// from copied to into\NAME unless the file there has its size and time already: a build that changes nothing
// copies nothing. False with why when it cannot be copied.
bool placeRuntimeFile(const std::filesystem::path& from, const std::filesystem::path& into, std::string& error);

// The arguments a check of the project whose build.kpp is in directory or above it (or is
// buildFile) compiles with (`kpp --lsp`, docs/editors.md): one cell, an executable
// in a configuration (by its name or its Visual Studio name: fastdebug or Fastdebug), or every
// executable in it together (their sources and exclusions with the first one's options), without
// what only code generation and the link read; args[0] is the compiler. False when there is no
// build.kpp; true with error set when it does not describe what is asked.
struct ProjectCheck
{
  std::string configuration = "debug", target, buildFile; // target empty: every target
  std::vector<std::pair<std::string, std::string>> settings; // build.kpp's settings (`kpp --set`)
};
bool projectCheckArguments(const std::filesystem::path& directory, const ProjectCheck& check, std::vector<std::string>& args, std::string& error);

// The cells a project can be checked in (the language server's picker, docs/editors.md): every
// target in every configuration, in build.kpp's order; visualStudio is the configuration's name in
// the generated Visual Studio files (`Debug`), which Visual Studio's client sends. False and true
// with error as projectCheckArguments.
// An option of a library a cell uses (docs/build.md, "kpp libraries"): config::LIBRARY::NAME, its
// type (bool, int, string), default ("" when required), the cell's value and who set it ("the
// default", "use(\"zlib\") in ...build.kpp", "the configuration release", "the command line
// (--config)"), its description and a string option's allowed values (none: any).
struct ProjectOption
{
  std::string library, name, type, defaultValue, value, setBy, description;
  bool required = false;
  std::vector<std::string> allowed;
};
// A kpp library a cell uses (docs/build.md, "kpp libraries"; design.md 16): its name, its roots,
// absolute, and whether it is unscoped (its names bare everywhere) or scoped (others write NAME::x).
struct ProjectLibrary
{
  std::string name;
  std::vector<std::string> roots;
  bool unscoped = false;
  std::vector<std::string> excluded; // files under its roots that are not its sources: its build.kpp
  std::vector<std::string> systemLibraries; // what a program using it links: NAME or PLATFORM NAME (Library::systemLibrary)
  bool thisReference = false; // its sources written with `this` the object (design.md 23d), whoever uses it
  std::vector<std::string> platforms; // the platforms it supports (Library::targets: windows, linux, mac, freebsd); none: every one
  std::vector<std::string> cIncludes; // the C import's include directories it gives (Library::cInclude): absolute, PATH or PLATFORM PATH
  std::string directory, version, license; // its directory, its version (and #REVISION when not 0) and SPDX licence, for licenses.txt
};
struct ProjectCell
{
  std::string target, configuration, visualStudio;
  std::vector<ProjectOption> options;    // the libraries' options in this cell, library by library
  std::vector<ProjectLibrary> libraries; // the kpp libraries it uses, in kpp's order
  // Its sources: the folders and files it compiles, its libraries' too, and what it leaves out of them
  // (absolute; the language server's choice of a cell for a file, docs/editors.md "Cells").
  std::vector<std::string> roots, excluded;
};
bool projectCells(const std::filesystem::path& directory, const ProjectCheck& check, std::vector<ProjectCell>& cells, std::string& error);
