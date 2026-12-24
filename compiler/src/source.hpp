#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct SourceFile
{
  std::filesystem::path path;
  std::string text; // Always followed by a '\0' sentinel so the lexer needs no bounds checks.
};

// A file's last write time and size, as a directory listing gives them: a compile server takes a
// file whose stamp is its last build's as unchanged (main.cpp, compile), as build tools do.
struct FileStamp
{
  int64_t time = 0;
  uint64_t size = 0;
  bool operator==(const FileStamp&) const = default;
};

// The file clock now (std::filesystem::file_time_type's, as a stamp's time counts it).
int64_t fileClockNow();
// Whether a stamp a listing gave, the file clock at listedAt before it, stands for the text read after the listing: a
// write time is a tick of the file system's clock (Windows' 15.6 ms, a Linux jiffy, FAT's 2 s, HFS+'s second), so a file
// written again in the tick of its last write keeps its stamp when its size stays, and a write after the read can leave
// the stamp as it was only when the file's write time is that recent. Settled: older than listedAt by more than such a
// tick and a network drive's clock a little behind the machine's (3 s). A stamp that is not settled is kept by no build:
// the next one reads the file and compares its text (git's racily clean index entries).
bool stampSettled(const FileStamp& stamp, int64_t listedAt);

// Recursively collects files with the given extensions under root (sorted), and with stamps each
// one's stamp (the listing's: no file opened). A project's or library's build directory under root
// (isBuildDirectory) is left out: it holds what kpp wrote, never sources.
bool isBuildDirectory(const std::filesystem::path& directory);
// Whether a path under root (relative to it) is in a build directory below root.
bool underBuildDirectory(const std::filesystem::path& root, const std::filesystem::path& relative);
std::vector<std::filesystem::path> collectFiles(const std::filesystem::path& root,
                                                const std::vector<std::string>& extensions, std::vector<FileStamp>* stamps = nullptr);

// collectFiles for a compile server: the listing of a directory is kept between its builds and
// brought up to date by the directory's change notifications (ReadDirectoryChangesW): a file written
// is stamped again alone, and a file or directory added, removed or renamed, lost notifications
// (an overflow) or a watch that cannot be made list the directory again. An edit build of the game
// listed its 3,500 files every time, 37 to 68 ms (2026-11-05). note says what it did, for the log.
// KPP_WATCH_LOST=1 takes every notification as lost (tests/incremental.ps1); KPP_NO_WATCH=1 lists every
// build (Driver/Compile.inl).
// KPP_WATCH_CHECK=1 lists every time too and names each difference in missed (the listing is what it
// gives then): the tests' check that the watch misses nothing.
std::vector<std::filesystem::path> collectFilesWatched(const std::filesystem::path& root, const std::vector<std::string>& extensions,
                                                       std::vector<FileStamp>& stamps, std::string& note, std::string& missed);
// A file the server itself wrote (a query's edit): the watches that hold it stamp it again at the next build, as a
// notification would, since that notification may come only after the next build has begun.
void noteFileWritten(const std::filesystem::path& path);

bool readFile(const std::filesystem::path& path, std::string& out);
// Whether readFile gives an overlay's text for path (setFileOverlay), not the file's.
bool hasFileOverlay(const std::filesystem::path& path);

// A text that stands for a file on disk, as an editor holds it unsaved (`kpp --lsp`, lsp.hpp):
// readFile gives it instead of the file's contents. Null removes it. Paths compare as Windows
// does (absolute, normalised, case-insensitive).
void setFileOverlay(const std::filesystem::path& path, const std::string* text);
std::string overlayKey(const std::filesystem::path& path);

// Where a diagnostic is: `path:line`, or with --msvc-diagnostics `path(line)`, the form Visual
// Studio's Error List reads (docs/build.md, "Visual Studio"). Every diagnostic's place is made here.
// diagnosticColumns (--diagnostic-columns): the column too where the caller knows it,
// `path:line:column` or `path(line,column)`; columns count bytes from 1.
extern bool msvcDiagnostics, diagnosticColumns;
std::string sourceLocation(const std::string& path, size_t line, size_t column = 0);
// A place in the file of the diagnostic that names it: `line N`, in every form. In a compile server it is marked as a place
// sourceLocation makes is (markDiagnosticLocations), so that it moves where the server moves the places of a kept message
// (GlobalScope::moveMessagePlaces).
std::string sourceLine(const std::string& path, size_t line);
// A place inside a message, by its file's name alone: `name.kpp:line`, in every form (the constant evaluator's). Marked in a
// compile server as sourceLine's is.
std::string sourceNameLine(const std::string& path, size_t line);

// --zero-null-warnings: the literal 0s that would be pointers (an error, design.md, "The core language") are warnings
// instead, "PATH:LINE[:COL]: warning: the literal 0 is no pointer: write nullptr (design.md, "The core language")", each token
// once, printed after codegen (takeZeroNullWarnings): convert.cmd's nullptr pass (fix-null.py) rewrites
// what they name in the C++ it converted. set turns the mode on and clears the notes.
// --this-warnings: an unqualified name that finds a data member or a member function, "PATH:LINE: warning:
// NAME is a data member: write this.NAME" (a member function; a static member's `This::NAME`), each once per
// place; one beside a global of its spelling says so. The count before required `this.`
// (the readme's Planned, design.md 23c) becomes an error.
// Explicit by default (design.md "Explicit by default"): a constructor or a conversion operator converts implicitly
// only when marked `implicit`, and the rule's errors are on (plain `explicit`, `explicit(cond)`, a braced list as an
// argument of a constructor). On but while converting (--convert: the C++ a conversion reads converts as C++).
void setExplicitByDefault(bool on);
bool explicitByDefaultOn();
// No implicit fallthrough (design.md "No implicit fallthrough"): each label of a kpp switch begins a group of its own,
// which ends with an implicit break (an empty one does nothing), `fallthrough;` runs on into the next, each group is a
// scope, and the rules' errors are on (a trailing `break;`, `[[fallthrough]];`, `fallthrough;` elsewhere, a nested
// label). On but while converting (--convert: the C++ a conversion reads is C++); a switch of C or C++ text keeps C's
// meaning either way (SwitchStmt::cRules).
void setNoImplicitFallthrough(bool on);
bool noImplicitFallthroughOn();
// --implicit-uses FILE: each constructor and conversion operator marked `implicit`, how often the compiler asked whether
// it converts implicitly (every convertibility question: a conversion, an overload's candidate, a requires clause, a trait;
// whatever the answer) and the places where codegen converted through it (GlobalScope::implicitUses writes the lines). The
// converter's list of the marks it may drop: one never asked about changes nothing when it goes (kovarex, 2026-11-09).
// A declaration is its file and its token (a class template's member counted once over its instances).
void setImplicitUses(bool on);
bool implicitUsesOn();
void noteImplicitAsked(const void* file, uint32_t token);
void noteImplicitUse(const void* file, uint32_t token, const std::string& place);
struct ImplicitRecord
{
  const void* file = nullptr;
  uint32_t token = 0;
  uint64_t asked = 0;
  std::vector<std::string> places; // sorted, each once
};
std::vector<ImplicitRecord> takeImplicitRecords();
// --this-reference: `this` the kpp way (design.md 23c, 23d), in the program's own files: required `this.`, a bare
// name never a member (Walker::bareMemberRule, thread J); `this` as a reference (thread A's, beside it).
void setThisReference(bool on);
bool thisReferenceOn();
void setThisWarnings(bool on);
bool thisWarningsOn();
void noteThisWarning(const std::string& warning);
std::vector<std::string> takeThisWarnings();
// --this-reference-warnings: each use of `this` that changes once `this` is a reference (design.md 23d), in the
// editor's fix form: `this->` ("write `this.`, not `this->`"), `*this`, its address passed, returned, compared or
// deleted, a `[this]` capture, a `[=]` lambda using the object, a null test. The converter's list before the change.
// --plain-enum-warnings: kpp has no plain (unscoped) enum (kovarex, 2026-11-07): each one in kpp code, and each use
// of its enumerators by kind (a bit operation, as an integer, an array's index or size), the count before the error.
void setPlainEnumWarnings(bool on);
bool plainEnumWarningsOn();
void notePlainEnumWarning(const std::string& warning);
std::vector<std::string> takePlainEnumWarnings();
// --char-sign-warnings (and kpp --convert of a program whose predefines define __CHAR_UNSIGNED__, a build with
// -funsigned-char): each place where a plain char's value gives another result signed, as kpp's char is, than unsigned,
// as the program's build has it (an index, a widening, a comparison by size or with an int, a division, a shift right).
void setCharSignWarnings(bool on);
bool charSignWarningsOn();
void noteCharSignWarning(const std::string& warning);
std::vector<std::string> takeCharSignWarnings();
void setThisReferenceWarnings(bool on);
bool thisReferenceWarningsOn();
void noteThisReferenceWarning(const std::string& warning);
std::vector<std::string> takeThisReferenceWarnings();
void setZeroNullWarnings(bool on);
bool zeroNullWarningsOn();
// The misleading-indentation warning (on by default): a statement indented as if it were in an unbraced body it is not in
// (Walker::checkMisleadingIndentation).
void setIndentationWarnings(bool on);
bool indentationWarningsOn();
// Whether a local, parameter or lambda capture nothing uses is an error (on by default; Walker::checkUnusedNames).
void setUnusedChecks(bool on);
bool unusedChecksOn();
// Whether the likely slips are errors (on by default; Walker::FlowChecks): an assignment as a
// condition, an `if` whose body is `;`, a switch on an enum naming neither every enumerator nor a default, an integer
// division stored in a floating variable or returned as one.
void setSlipChecks(bool on);
bool slipChecksOn();
// Whether a private data member nothing names is an error (on by default; GlobalScope::reportUnusedFields).
void setUnusedFieldChecks(bool on);
bool unusedFieldChecksOn();
void noteZeroNullWarning(const std::string& warning);
std::vector<std::string> takeZeroNullWarnings();
// Whether the literal 0 at token of file is reported for the first time in this build (the walk
// reports what it sees, codegen the rest, a brace list's members: each once, an instance's copy too).
bool firstZeroNull(const void* file, uint32_t token);

// In a compile server, a diagnostic's place is written marked and the client that prints it gives
// it its form (renderDiagnostics): Visual Studio's builds (--msvc-diagnostics) and a terminal's share
// one server, whose kept errors and replayed output were written for one of them (server.hpp,
// serverKey). The mark: '\1' path ':' line [ '\2' column ] '\3', the column with --diagnostic-columns
// alone (which stays in the server's key: it decides which errors are one error); a place sourceLine
// makes, `line N`: '\1' path ':' line '\4' '\3', and one sourceNameLine makes, `name.kpp:N`: '\1' path ':' line '\5' '\3'.
// Set once, by the server before its first build.
void markDiagnosticLocations();
// text with each marked place written as sourceLocation writes it for msvc (`path(line)`) or not
// (`path:line`), sourceLine's as `line N` and sourceNameLine's as `name.kpp:N`; what is not a whole mark stays as it is.
std::string renderDiagnostics(std::string_view text, bool msvc);
// A diagnostic as it sorts: a marked place as `path:line[:column]`, as a build outside a server
// writes it without --msvc-diagnostics, so that a server's diagnostics come in the same order as that
// build's (text without a mark is returned as it is).
std::string plainDiagnostic(std::string_view text);
// Sorts diagnostics as their texts outside a server sort (by plainDiagnostic).
void sortDiagnostics(std::vector<std::string>& diagnostics);

// --file-prefix-map FROM=TO (each one): the source paths a program's own text holds (an assertion's
// message, a CallerLocation's file) start with TO in place of the directory FROM, '/' between their
// names, so that a binary does not hold this machine's paths (kpp's release and final builds: the
// standard library's directory as stdlib, each kpp library's as its name, the project's as nothing).
// The longest FROM a path is under is taken; an empty TO leaves the path relative to FROM.
// Diagnostics and debug info keep the paths as they are: an IDE and a debugger open them.
void setFilePrefixMap(const std::vector<std::pair<std::string, std::string>>& map);
std::string programPath(const std::string& path);

// The running compiler's executable, and the standard library a compiler at `compiler` uses
// unless --std names one: stdlib\ next to it in an installation (docs/build.md, "Installing"),
// ..\..\stdlib from compiler\build\ in this repository. A compile server runs from a copy of kpp
// elsewhere, so it is given its client's path (main makes argv[0] that), and a query's answer makes
// it compilerPath too (setCompilerPath): describing the project and checking it read kpp's own files.
std::filesystem::path compilerPath();
// What compilerPath gives from now on: path, or the running executable when path is empty.
void setCompilerPath(const std::filesystem::path& path);
// The kpp an IDE's files build with: the kpp on PATH, as PATH names it, when that is this kpp through a link (an unpacked
// Linux release, its folder named by its version, linked into ~/.local/bin); otherwise compilerPath. The files then build
// with the kpp the link names after an update, not with a folder that is deleted.
std::filesystem::path compilerPathForIde();
std::filesystem::path defaultStdlib(const std::filesystem::path& compiler);
// A target's sysroot (its C headers and libraries) that comes with kpp: sysroots\NAME next to it,
// NAME freebsd-x86_64, linux-x86_64 or linux-arm64 (a release brings FreeBSD's; tools\sysroot's
// scripts and tests\targets.ps1 make them in compiler\build\sysroots for a build of kpp). "" when
// there is none.
// what is the sysroot's own description (its kpp-sysroot.txt: "FreeBSD 14.3-RELEASE ..."), if any.
std::filesystem::path defaultSysroot(const std::filesystem::path& compiler, const char* name, std::string* what = nullptr);
// What is wrong with sdk as the macOS SDK of a build for a Mac (arch "arm64" or "x86_64"), "" when
// nothing: a directory whose SDKSettings.json says version 11.0 or newer, with usr/include/stdio.h and a
// usr/lib/libSystem.tbd that lists the architecture (design.md, "Targets and hosts", Q7: each user
// supplies one, and kpp says what to have when it is missing or wrong).
std::string macSdkProblem(const std::string& sdk, const char* arch, const char* system = "macos");
// The macOS SDK a build for a Mac uses: given (--sysroot), else SDKROOT, else on a Mac the Mac's own,
// as `xcrun --sdk macosx --show-sdk-path` names it (Xcode's or the Command Line Tools'). "" when none;
// asked says whether xcrun was asked (thread O, 2026-11-13).
std::string macSdk(const std::string& given, bool* asked = nullptr, const char* xcrunSdk = "macosx");
// The official libraries kpp brings (libraries\ beside stdlib\: a release's, or a checkout's for a
// build of kpp), where use("NAME") looks last (docs/build.md, "kpp libraries").
std::filesystem::path defaultLibraries(const std::filesystem::path& compiler);

// kpp's version, MAJOR.MINOR.PATCH with "+dirty" for a build of uncommitted changes, or "unknown"
// outside git, and the commit it was built from ("" when unknown): compiler/version.cmake writes them
// at every build (docs/build.md, "Versions").
const char* kppVersion();
const char* kppCommit();

// The clang kpp compiles and links with (docs/build.md, "The toolchain"): --toolchain's choice
// (selectToolchain), else KPP_CLANG, else an installation's own (bin\clang.exe next to kpp.exe, the
// bundled toolchain: clang, lld-link, ld.lld, llvm-lib and llvm-rc of LLVM 19.1.7), else the clang of
// the newest Visual Studio with its Clang component, any edition (vswhere), else Community 2022's.
// lld-link, llvm-lib and llvm-rc are next to it.
std::string clangPath();
// --toolchain bundled|msvc for the compiler at `compiler` (argv[0]: the client's, in a compile
// server): bundled is bin\ next to it, msvc Visual Studio's clang; empty is the default above. The
// error, if the one named is not there (never the other one in its place). A list, `msvc,bundled`,
// takes the first of them that is there, and is an error when none is.
std::string selectToolchain(const std::filesystem::path& compiler, const std::string& toolchain);
// Whether clangPath() is the bundled toolchain's: its links are lld-link's (Visual Studio's link.exe
// is not part of it).
bool bundledToolchain();
// --toolchain xcode (a Mac's, for a macOS target; design.md, "Xcode's tools for what is not kpp code"): the
// clang of everything that is not kpp's own code is Xcode's (`xcrun --find clang`): the C import's
// preprocessing, the C libraries' compiles, and the link, which is then Apple's linker's. kpp's own modules
// are compiled by clangPath() as ever, an LLVM clang that reads kpp's IR. platformClangPath() is that
// clang, clangPath() without the option.
bool xcodeToolchain();
std::string platformClangPath();
// For a Windows target (triple: clang's --target) on a host whose file names have case (Linux,
// FreeBSD): ` -ivfsoverlay "FILE"`, an overlay in which the toolchain's system include directories are
// found without case, as on Windows: MinGW-w64's headers are lower case, and Windows code includes
// <Windows.h> and <WinSock2.h>. Made once per toolchain and target, in the imports' cache; "" on a
// Windows host or for another target.
std::string headerCaseOverlay(const std::string& clang, const std::string& triple);
// " -L DIR" of the toolchain's Windows import libraries under the names a Windows library may give them
// (libCrypt32.a), on a host whose file names have case; "" elsewhere.
std::string libraryCaseDirectory(const std::string& clang, const std::string& triple);
// The toolchain a build takes, as --toolchain names it ("bundled", "msvc"), or "KPP_CLANG".
std::string toolchainName();
// Why the last selectToolchain's list did not take its toolchains before the one it took (`--toolchain
// msvc needs Visual Studio's "C++ Clang Compiler for Windows" ...`), what kpp says of such a build;
// empty when it took its first one, or was no list.
std::string toolchainSkipped();
// Visual Studio's clang (visualStudioClang: of the newest Visual Studio with its Clang component, a
// prerelease one if no other has it), or why there is none: what kpp --version says.
std::string visualStudioToolchain(std::string& missing);

