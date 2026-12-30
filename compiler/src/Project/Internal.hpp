#pragma once
// What project.cpp's parts share (kpp's projects: build.kpp, its description, the builds of its cells;
// docs/build.md): their types and functions, in namespace projects. Moved out of project.cpp on
// 2026-11-05 without a change (thread J's refactoring list), each part a file of this directory.
#include "project.hpp"
#include "generate.hpp"
#include "run.hpp"
#include "source.hpp"
#include "target.hpp"
#include "config.hpp"
#include "Project/UserSettings.hpp"
#include <algorithm>
#include <atomic>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <chrono>
#include <thread>
#include <unordered_map>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include "host.hpp"

namespace projects
{
  // When kpp started (runProject), for KPP_STEP_TIMES' line (buildProgram).
  extern std::chrono::steady_clock::time_point kppStarted;
  extern double describedAt, usesResolvedAt; // (seconds after kppStarted: build.kpp described, its libraries too)

  namespace fs = std::filesystem;

  // A kpp library used (Project.kpp's Dependency): its lowest version ("" for any) and its directory
  // ("" for libraries/NAME), relative to the directory of the build.kpp that uses it.
  struct Use
  {
    std::string name, minimum, path;
    std::vector<std::string> configs; // its options' values given here (use(...).config): NAME=VALUE
    std::vector<std::string> platforms; // use(NAME, Platform)'s: the platforms whose builds use it; none, every one
    bool operator==(const Use&) const = default;
  };

  // An option a kpp library declares (Project.kpp's LibraryOption).
  struct Option
  {
    std::string name, type, defaultValue, description;
    bool required = false;
    std::vector<std::string> allowed;
    std::string declaredType, declaredAt; // one declared in the library's source (config TYPE NAME): its type and where
  };

  // One library found for a program: where it is, which build.kpp asked for it first, its options and
  // the values its users' use() gave them.
  struct Found
  {
    std::string name;
    std::filesystem::path directory;
    std::string by;
    std::vector<Option> options;
    std::vector<std::pair<std::string, std::string>> configs; // NAME=VALUE, and which use() in which build.kpp
    std::vector<Use> uses; // the libraries its build.kpp uses, each for its platforms (usedFor)
  };

  // A named configuration (docs/build.md, "Targets and configurations"), its bases' settings in and the
  // project's constants and arguments first: what a library's tests and a check without a target
  // are built with.
  struct Configuration
  {
    std::string name;
    bool optimize = false, debugInfo = false;
    std::vector<std::string> configs, clangFlags, arguments;
    std::vector<std::string> sanitizers; // kpp's --sanitize (build.kpp's sanitize)
    std::string sanitizeCallbacks; // kpp's --sanitize-callbacks (build.kpp's sanitizeCallbacks); "": none
    std::vector<std::string> cFlags; // its C libraries' compiles, after kpp's own flags (build.kpp's cFlag)
    std::vector<std::string> configFrom; // per config, who set it: project, configuration, target, cell, option
  };

  // Executable::buildInfo()'s (projectlib's BuildInfo): what kpp writes as build\kpp\buildinfo\TARGET\BuildInfo.kpp.
  struct BuildInfoWanted
  {
    bool wanted = false;
    std::string since, base = "0", number;
    std::vector<std::string> texts; // NAME=PATH
  };

  // A step kpp runs itself after the build (projectlib's BuildStep): link, link-if-there, write-if-missing.
  struct BuildStep
  {
    std::string kind, from, to;
    std::vector<std::string> lines; // write-if-missing's text, a line each
  };

  // A command of the project's own (projectlib's Step; Steps.cpp, "Command steps"): a program and its
  // arguments, the files it reads and writes, and the steps of its target it comes after.
  struct CommandStep
  {
    std::string name, program, directory;
    std::vector<std::string> arguments, inputs, outputs, after;
  };

  // One cell, an executable in a configuration, as build.kpp described it (projectlib\Project.kpp's
  // describe, configure(cell) applied). After resolveUses, kppLibraries holds the libraries it uses,
  // each with its roots, absolute, and its scope.
  struct Program : Configuration
  {
    std::string configuration;
    std::vector<std::string> roots, excluded, libraries, cIncludes, links;
    std::vector<std::string> systemLibraries; // NAME or PLATFORM NAME: an executable's own (Executable::systemLibrary), a library's when its tests are built (libraryProgram)
    std::vector<std::string> natvis; // Executable::natvis's files, relative to the project
    std::vector<std::string> frameworks, weakFrameworks; // Executable::framework's and weakFramework's: a macOS build's
    std::string debugCommand, debugArguments, debugDirectory;
    BuildInfoWanted buildInfo;
    std::vector<BuildStep> steps; // after the build
    std::vector<CommandStep> commands; // Executable::step's
    std::string platform; // the platform configure(cell) saw (Cell::platform): windows, linux, freebsd
    std::string unavailable; // Cell::unavailable's reason: the cell is not built (Description::unavailable)
    std::vector<std::string> universal; // Cell::universal's configurations: its executable is theirs, joined by lipo
    std::vector<Use> uses;
    std::vector<ProjectOption> options; // after resolveUses: its libraries' options, with their values
    std::vector<ProjectLibrary> kppLibraries; // after resolveUses: the kpp libraries it uses
    bool thisReference = false; // a library's own program, its sources `this` the object (Library::thisReference)
  };

  // A kpp library the project is (Project.kpp's Library). After resolveUses, kppLibraries holds the
  // libraries it uses.
  struct KppLibrary
  {
    std::string name, version, license, minimumKpp;
    bool unscoped = false; // its names bare everywhere (design.md 16)
    bool thisReference = false; // its sources written with `this` the object (design.md 23d), whoever uses it
    std::vector<std::string> roots, testRoots;
    std::vector<std::string> systemLibraries; // NAME or PLATFORM NAME (Library::systemLibrary)
    std::vector<std::string> cIncludes; // PATH or PLATFORM PATH, inside its directory (Library::cInclude)
    std::vector<ProjectLibrary> kppLibraries;
    std::vector<Use> uses;
    std::vector<Option> options;
    std::vector<Found> used; // after resolveUses: itself and the libraries it uses (applyOptions)
    // What its releases say beside its version (Release.cpp, kpp publish): the package revision, its page's
    // lines, a port's upstream and converter, the platforms it supports (none: every one) and the paths its
    // releases hold beside build.kpp, its roots and its readme and licence files.
    std::string revision, summary, homepage, repository, converter;
    std::vector<std::string> authors, platforms, releasePaths;
    struct Upstream { std::string name, version, url, sha256; } upstream;
  };

  // A C or C++ library of the project (Project.kpp's CLibrary).
  struct CLibrary
  {
    std::string name, language;
    std::string precompiled; // its precompiled header, as its sources #include it ("": none)
    std::string prefix;      // the header its sources are compiled after ("": none), but the unprefixed files and directories
    bool objcArc = false;    // its Objective-C files compile with -fobjc-arc (CLibrary::objcArc)
    std::vector<std::string> sources, excluded, includes, defines, prebuilt, resources, unprefixed;
  };

  // What `kpp measure` times (Project.kpp's Measure): the cell, build.kpp's edits, and the commands of
  // another build to compare with, by row.
  struct Measurement
  {
    struct Edit { std::string row, file, from, to; };
    struct Compare { std::string row, command, touch; };

    std::string target, configuration;
    std::vector<Edit> edits;
    std::vector<Compare> compares;
  };

  // build.kpp's matrix: its configurations, then its cells, target by target.
  struct Description
  {
    std::vector<Configuration> configurations;
    std::vector<Program> programs;
    std::vector<Program> unavailable; // the cells configure(cell) said do not exist (Cell::unavailable), not in programs
    std::vector<CLibrary> cLibraries;
    std::vector<KppLibrary> libraries;
    Measurement measurement;
    std::vector<std::string> solutionFiles; // Project::solutionFile's, relative to the project
    std::string minimumKpp;                 // Project::minimumKpp: the lowest kpp that builds the project ("": any)
    std::vector<std::string> errors;
  };

  struct Request
  {
    std::vector<std::string> names;          // the targets and configurations asked for (act sorts them)
    std::vector<std::string> configurations; // --debug, --release
    std::vector<std::pair<std::string, std::string>> settings;
    std::vector<std::string> passed;         // kpp's own options, given to every build
    bool run = false, test = false, visualStudio = false, vsCode = false, msvc = false, stop = false;
    bool server = host::compileServer; // through the compile server (--no-server: not), where the host has one
    bool verbose = false; // --verbose: kpp's report of each build (its phases' times), not --quiet
    bool options = false; // kpp options: list the libraries' options of the cells asked for
    bool clean = false;   // --clean: the cells' kpp build state gone (their compile servers, objects, executables)
    bool rebuild = false; // --rebuild: the same, then the build from scratch (the C libraries' objects kept)
    std::vector<std::string> runArguments;   // --run's: the program's; --test's: the runner's
    // The registry's libraries (Registry.cpp): --registry, an https:// URL (ending in /) or a store's directory
    // (absolute; "": the one build.lock names); --locked, a change to build.lock an error; writeLock, the command writes build.lock (a
    // build's, kpp options', kpp publish's; the language server's checks only read it).
    std::string registry;
    bool locked = false, writeLock = false;
  };

  // A release's place among its library's (library-registry.md, "The package revision"): its version's numbers,
  // then its revision (zlib 1.3.2#1 after 1.3.2#0, before 1.3.3#0).
  struct ReleaseNumber
  {
    bool operator<(const ReleaseNumber& other) const { return numbers != other.numbers ? numbers < other.numbers : revision < other.revision; }
    bool operator==(const ReleaseNumber& other) const { return numbers == other.numbers && revision == other.revision; }

    std::vector<unsigned long> numbers;
    long revision = 0;
  };

  // One file of a release (Store.cpp): its path in the release ('/' between parts, UTF-8), where it was read
  // from (empty when it came from an archive), and its bytes.
  struct ReleaseFile
  {
    std::string path;
    std::filesystem::path full;
    std::string content;
  };

  // A line of build.lock (Registry.cpp; docs/build.md, "build.lock and the copies"): a registry library's release,
  // its name, version, revision and tree hash; the registry it came from (file:///... for a store in a directory);
  // and the project's copy of it (libraries/NAME, "" when the project keeps none).
  struct Locked
  {
    // The release as people read it: zlib 1.3.2#1.
    std::string shown() const { return this->name + " " + this->version + "#" + std::to_string(this->revision); }

    std::string name, version, tree, registry, copy;
    long revision = 0;
  };

  // A release in a store's index/NAME.json (kppnet/registry/layout.md): what choosing it and unpacking it need.
  struct StoreRelease
  {
    std::string version, tree, archive, archiveSha256, minimumKpp;
    long revision = 0;
    std::vector<unsigned long> numbers;
    std::string yanked, removed; // their reasons; "" when it is neither
  };

  // The registry's libraries in one resolution of a project's uses (Registry.cpp; docs/build.md, "build.lock and
  // the copies"): build.lock read, each library found in no directory given the release minimal version
  // selection chooses, that release found in kpp's read-only cache or unpacked into it from its registry (--registry,
  // or the one build.lock names: a store in a directory, or one over HTTPS) with its tree hash checked, and build.lock
  // written when the releases changed (with --locked, an error instead).
  class Registry
  {
  public:
    Registry(const std::filesystem::path& root, const Request& request);

    // build.lock read: false, the error printed, when it is not build.lock's form.
    bool load();
    // A new pass of the resolution: resolveUses starts again from the project's uses after a restart.
    void startPass();
    // The directory of the release of a library use names, which user (a build.kpp) uses and which is in no
    // directory (looked: the project's libraries/NAME): true with directory set; false with the error printed,
    // or with restart set, when the use needs a later release of a library already chosen in this pass.
    bool find(const Use& use, const std::string& user, const std::filesystem::path& looked, std::filesystem::path& directory);
    // The release find() chose for name in this pass, or null.
    const Locked* chosen(const std::string& name) const;
    // The project's libraries/NAME was used for name: build.lock's line for its copy is kept.
    void ownUsed(const std::string& name) { this->owned.insert(name); }
    // Whether directory is a release in kpp's cache (whose build.kpp names its libraries by registry name only).
    bool inCache(const std::filesystem::path& directory) const;
    // The directory of a release in kpp's cache, from its registry when it is not there (--registry's, else
    // the one build.lock names); false with the error printed (user: who needs it; looked: the copy it is not).
    bool obtain(const Locked& release, const std::string& user, const std::filesystem::path& looked, std::filesystem::path& directory);
    // kpp update's release of line's library: its store's newest within line's major (the version's first number) that
    // this kpp can build, not yanked or removed (line itself when none is newer), and the newest version of a later
    // major in later ("" for none). False with the error printed.
    bool newest(const Locked& line, const std::string& user, Locked& release, std::string& later);
    // After the last pass: build.lock compared with the releases chosen, and written when they differ (printing each
    // change), or with --locked an error naming them. False, the error printed, when it fails.
    bool finish();

    bool restart = false;
    // The used libraries' descriptions, by their directory and their cache, each made once in a resolution
    // (resolveUses): every cell of a project uses the same libraries, and describing them for each cell again
    // read and hashed projectlib, read the description and listed and stamped the library's files 700 times in
    // every build of the game (its 50 cells, 14 libraries), 0.25 to 0.35 s before kpp started (2026-12-12).
    std::map<std::string, Description> descriptions;

  private:
    struct Picked
    {
      Locked release;
      ReleaseNumber number;
      std::filesystem::path directory;
    };

    bool storeOf(const std::string& name, const std::string& user, const std::filesystem::path& looked, std::filesystem::path& store, std::string& url);
    bool index(const std::string& name, const std::string& user, const std::filesystem::path& looked, const std::vector<StoreRelease>*& releases,
               std::filesystem::path& store, std::string& url);
    std::filesystem::path mirrorOf(const std::string& url);
    std::string named(const std::filesystem::path& store) const;
    int cached(const Locked& release, std::filesystem::path& directory);
    bool unpack(const Locked& release, const StoreRelease& entry, const std::filesystem::path& store, std::filesystem::path& directory);

    std::filesystem::path root, cache;
    std::string registry; // --registry's: an https:// URL or a store's directory, "" for none
    bool locked = false, write = false;
    std::map<std::string, Locked> lock;     // build.lock's lines, by name
    std::map<std::string, Picked> picks;    // this pass's releases, by name
    std::map<std::string, std::vector<unsigned long>> floors; // the highest minimum each library has had, in any pass
    std::set<std::string> owned;            // this pass's libraries from the project's libraries/
    std::map<std::string, std::vector<StoreRelease>> indexes; // by store and name, each read once
    std::vector<std::pair<std::string, std::string>> unpacked; // the releases unpacked into the cache: tree, what to say
    std::map<std::string, std::string> mirrors; // kpp's copies of https registries (by their directory): the registry's URL
    std::set<std::string> fetched;              // the index files downloaded in this run, by their path
  };

  // The config declarations of files (findConfigDeclarations), each kept in cache (a file of
  // describe's directory) with the file's stamp, its time and size as the listing gives them: a file
  // whose stamp is the cache's is not read again. Reading a library's every file on every build took
  // 25 ms of each edit build of the game, which uses six scoped libraries (2026-11-05). A declaration
  // with a tab or a line end in a field is not kept (its file is read each time).
  struct FileDeclarations
  {
    std::vector<ConfigDeclaration> declared;
    std::vector<ConfigError> errors;
  };

  // The platform a program's C libraries are built for, its target's (build.kpp's and the command
  // line's --target): windows (clang-cl, or the bundled toolchain's GNU dialect), or linux and freebsd
  // (clang for the target's triple, with the target's sysroot: --sysroot, else kpp's own beside it).
  struct LibraryTarget
  {
    bool posix() const { return platform != "windows"; }

    std::string platform = "windows"; // windows, linux, freebsd: platformNames' short names
    bool gnu = false;                 // windows-gnu: Windows' GNU dialect (llvm-mingw's clang), not MSVC's
    std::string triple;               // clang's --target, off Windows and for windows-gnu
    std::string sysroot;              // off Windows; empty when there is none
    std::string sysrootName;          // the one beside kpp that it is when none is given: linux-x86_64, linux-arm64
  };

  // A C library's part of a build (prepareLibrary): its objects' compile commands and its resources',
  // which run in one pool with every other library's of the program (runLibraries), alongside kpp's
  // own work, and then its archive (finishLibrary). Only the objects whose source, headers or flags
  // changed are compiled; prebuilt libraries need nothing. Errors are clang's, at their file and line.
  struct LibraryJob
  {
    const CLibrary* library = nullptr;
    fs::path directory, lib;
    std::vector<std::string> commands;    // the objects' compiles, then the resources' (llvm-rc)
    size_t compiles = 0;                  // how many of commands are the objects'
    std::vector<fs::path> objects, logs, scripts; // scripts: the resources', by command after the compiles
    std::vector<fs::path> resources;      // the .res files those commands write, in the same order
    std::string stamp;                    // what the objects are built with (flags.txt)
    bool gnu = false, archive = false;    // archive: the objects changed, or the library is not there
    std::unique_ptr<std::atomic<bool>[]> failed; // by command
    // Its precompiled or prefix header's builds, one per language its sources that use it are in (C,
    // C++), each before the compiles that use it: the command ("" when it is up to date), its log, and
    // its state (0 not built yet, 1 built or up to date, 2 failed); usesPch, by command: the build it
    // waits for, or -1.
    struct Precompiled
    {
      std::string command;
      fs::path log;
      std::unique_ptr<std::atomic<int>> state = std::make_unique<std::atomic<int>>(1);
    };
    std::vector<Precompiled> pchs;
    std::vector<int> usesPch;
  };

  // What Run and the debugger start (Executable::debug): the program, its arguments and its directory,
  // {exe} and {configuration} expanded as in the build steps (a configuration's own copy of the game,
  // bin\Releasex64\factorio.exe).
  struct Launch
  {
    fs::path program, directory;
    std::string arguments;
  };

  // The functions, by the file they are in.
  // Describe.cpp
  fs::path findProject(fs::path directory);
  std::string kppString(const std::string& text);
  uint64_t hashText(uint64_t h, const std::string& text);
  std::string readText(const fs::path& path);
  std::vector<FileDeclarations> configDeclarationsOf(const std::vector<fs::path>& files, const std::vector<FileStamp>& stamps,
                                                     const fs::path& cache);
  std::string settingsSource(const fs::path& root, const Request& request);
  const Configuration* findConfiguration(const Description& d, const std::string& name);
  const Program* findCell(const Description& d, const std::string& target, const std::string& configuration);
  // The cell configure(cell) said does not exist (Cell::unavailable), or null.
  const Program* findUnavailableCell(const Description& d, const std::string& target, const std::string& configuration);
  std::vector<std::string> targetNames(const Description& d);
  int runAndRead(const std::string& command, std::string& out);
  // A description's cache: cache, else root's build\kpp (describe()).
  fs::path descriptionCache(const fs::path& root, const fs::path& cache);
  // (threads: the kpp's -j, its default without)
  std::vector<std::string> describeArguments(const fs::path& root, const Request& request, const fs::path& cache = {}, unsigned threads = 0);
  bool describe(const fs::path& root, const Request& request, Description& out, const fs::path& cache = {}, bool quietly = false, unsigned threads = 0);
  bool writeText(const fs::path& path, const std::string& text, const char* what);
  fs::path rooted(const fs::path& root, const std::string& path);
  bool isInside(const fs::path& directory, const fs::path& path);
  bool versionNumbers(const std::string& text, std::vector<unsigned long>& numbers);
  std::vector<std::string> literalMinimums(const std::string& text);
  bool kppNewEnough(const std::string& minimum, const std::string& file, const std::string& what);
  bool resolveUses(const fs::path& project, const fs::path& by, const std::vector<Use>& uses, const Request& request, Registry& registry,
                   std::vector<Found>& found, std::vector<ProjectLibrary>& libraries);
  std::string setBy(const std::string& from, const Program& p);
  bool applyOptions(Program& p, const std::vector<Found>& used, const std::vector<std::string>& allUsed, const Request& request,
                    std::string& error);
  bool resolveUses(const fs::path& root, const Request& request, Description& d);
  const CLibrary* findLibrary(const Description& d, const std::string& name);
  bool libraryProgram(const fs::path& root, const Configuration& c, const KppLibrary& l, const Request& request, Program& p);
  // DescribeFile.cpp
  Description parse(const std::string& text);
  // CLibraryBuild.cpp
  LibraryTarget libraryTarget(const Program& p, const Request& request);
  std::vector<std::string> forPlatform(const std::vector<std::string>& entries, const std::string& platform);
  std::string entryPath(const std::string& entry); // an entry's path or name without forPlatform's "PLATFORM " before it
  fs::path clibDirectory(const fs::path& root, const std::vector<std::string>& cFlags, const std::string& platform = "windows");
  std::vector<std::string> libraryFlags(const Program& p, const Request& request);
  fs::path libraryDirectory(const fs::path& root, const CLibrary& c, const std::vector<std::string>& cFlags, const std::string& platform = "windows");
  std::vector<fs::path> libraryFiles(const fs::path& root, const CLibrary& c, const std::vector<std::string>& cFlags,
                                     const std::string& platform = "windows");
  std::vector<std::string> cppRuntimeLibraries(const fs::path& root, const CLibrary& c, const std::string& platform, bool gnu);
  fs::file_time_type modified(const fs::path& path);
  std::vector<fs::path> resourceInputs(const fs::path& script);
  bool upToDate(const fs::path& object, const fs::path& dependencies, std::unordered_map<std::string, fs::file_time_type>& times);
  bool prepareLibrary(const fs::path& root, const CLibrary& c, const std::vector<std::string>& cFlags, const std::string& prefixMap, LibraryJob& job,
                      std::unordered_map<std::string, fs::file_time_type>& times, const LibraryTarget& target = {});
  bool runLibraries(std::vector<LibraryJob>& jobs, host::PriorityGroup* lowered);
  // Build.cpp
  int invoke(std::vector<std::string> args, bool server, CompileFunction compile, bool stop = false);
  std::string withExe(std::string command, const fs::path& exe, const std::string& configuration);
  std::string libraryPrefixMap(const fs::path& root, const Program& p, bool gnuDriver);
  std::string toolchainOf(const Program& p, const Request& request);
  std::string targetPlatform(const Program& p, const Request& request);
  fs::path exeOf(const fs::path& root, const Program& p, const Request& request);
  std::vector<std::string> buildArguments(const fs::path& root, const Description& d, const Program& p, const Request& request);
  std::vector<std::string> buildCommand(const fs::path& root, const Description& d, const Program& p, const Request& request);
  int buildProgram(const fs::path& root, const Description& d, const Program& p, const Request& request, CompileFunction compile);
  Launch launchOf(const fs::path& root, const Program& p, const Request& request);
  int runProgram(const fs::path& root, const Program& p, const Request& request, const std::vector<std::string>& extra);
  int runTests(const fs::path& root, const Description& d, const Configuration& configuration, const std::vector<std::string>& targets,
               const Request& request);
  int act(const fs::path& root, const Request& request, CompileFunction compile);
  // Steps.cpp
  bool insideProject(const fs::path& root, const fs::path& path);
  fs::path buildInfoFile(const fs::path& root, const Program& p);
  bool writeBuildInfo(const fs::path& root, const Program& p, std::string& error);
  bool runSteps(const fs::path& root, const Program& p, const fs::path& exe);
  // Licenses.cpp
  bool asksNoNotice(const std::string& expression); // an SPDX expression whose code asks nothing of a program built from it
  bool writeLicenses(const fs::path& root, const Description& d, const Program& built, const Request& request);
  // A cell's command steps in the order they run, each with whether it runs after the link (it names {exe},
  // or comes after one that does); false, with error set, for a step that is wrong (planCommands).
  struct CommandPlan
  {
    std::vector<size_t> order;   // indexes into Program::commands
    std::vector<char> afterLink; // by index
    std::vector<char> ran;       // by index: it ran in this build (runCommands)
  };
  bool planCommands(const fs::path& root, const Program& p, const fs::path& exe, CommandPlan& plan, std::string& error);
  // Runs the plan's steps before the compile (afterLink false) or after the link, those that are out of date.
  bool runCommands(const fs::path& root, const Program& p, const fs::path& exe, CommandPlan& plan, bool afterLink);
  // IdeProjects.cpp
  std::string visualStudioName(std::string name);
  int generate(const fs::path& root, const Description& d, const Request& request);
  // Measure.cpp
  int measureProject(const fs::path& root, int argc, char** argv);
  // Release.cpp: kpp publish, from the directory kpp was started in (from), which relative paths are relative to.
  int publishLibrary(const fs::path& root, const fs::path& from, int argc, char** argv);
  // OpenSSH's ssh-keygen, which signs a release and makes a key: on PATH, else Windows' own; "": none.
  fs::path sshKeygen();
  // The maintainer's SSH key (its private file): the given one, else KPP_PUBLISH_KEY, else ~/.ssh/id_ed25519.
  fs::path signingKey(const std::string& given);
  // The publish URL that the registry at the https:// URL registry names in its index/config.json, downloaded into
  // work/registry/; false with error set when it is no registry or takes no releases.
  bool registryPublishUrl(const std::string& registry, const fs::path& work, std::string& publishUrl, std::string& error);
  // Login.cpp: kpp login, from the directory kpp was started in (from), in a project or not.
  int loginRegistry(const fs::path& from, int argc, char** argv);
  // Copies.cpp: kpp vendor [NAMES], kpp diff NAME and kpp update [NAMES], from the directory kpp was started in (from).
  int vendorLibraries(const fs::path& root, const fs::path& from, int argc, char** argv);
  int diffLibraries(const fs::path& root, const fs::path& from, int argc, char** argv);
  int updateLibraries(const fs::path& root, const fs::path& from, int argc, char** argv);
  // Https.cpp: a registry over HTTPS, through curl. httpsUrl: https:// and a host, nothing a URL may not hold.
  bool httpsUrl(const std::string& text);
  // url's body into file (through a temporary file and a rename) when the answer is 200; else false with status set
  // (0 when none came) and error saying why, the URL first.
  bool download(const std::string& url, const fs::path& file, int& status, std::string& error);
  // A multipart/form-data POST to url of parts (a field's name, the file in directory that is its value): the answer's
  // status and body, and its headers when asked for (as the server wrote them, a line each); false with error set, the
  // URL first, when none came.
  bool postForm(const std::string& url, const fs::path& directory, const std::vector<std::pair<std::string, std::string>>& parts, int& status,
                std::string& body, std::string& error, std::string* headers = nullptr);
  // An application/x-www-form-urlencoded POST to url of fields (a name and its value; each value goes to curl in a file
  // in directory, never on its command line): as postForm.
  bool postFields(const std::string& url, const fs::path& directory, const std::vector<std::pair<std::string, std::string>>& fields, int& status,
                  std::string& body, std::string& error);
  // The value of the header name (in any letter case) in headers as postForm gives them, the last one's; "": none.
  std::string headerValue(const std::string& headers, const std::string& name);
  // A registry as --registry gives it: an https:// URL (ending in /), else a store's directory relative to from; false,
  // the error printed, for an http:// one.
  bool registryArgument(const fs::path& from, const std::string& value, std::string& registry);
  // Registry.cpp
  fs::path libraryCache();
  std::string fileUrl(const fs::path& directory);
  bool readLock(const fs::path& file, std::vector<Locked>& lines, std::string& error);
  std::string lockText(const std::vector<Locked>& lines);
  // Store.cpp: a release's files, their manifest (kppnet/registry/tree_hash.py's) and tree hash, its archive.
  std::string utf8Path(const fs::path& path);
  bool readBytes(const fs::path& path, std::string& out);
  // bytes into path, through a temporary file and a rename, so that a reader sees the old file or the new one.
  bool writeBytes(const fs::path& path, const std::string& bytes, std::string& error);
  // Every regular file under directory (tree_hash.py's files_of), read and sorted by path, but those left (by their
  // path under directory; a directory left is not entered); false for a symbolic link or another special file, or two
  // paths that differ only in letter case.
  bool filesOf(const fs::path& directory, std::vector<ReleaseFile>& files, std::string& error, bool (*left)(const std::string& path) = nullptr);
  // What a project's copy of a release (libraries/NAME) holds that is no part of the library, as a release leaves it out:
  // a name starting with a dot, and at its top build/, libraries/, build.kpp.user and build.lock.
  bool copyLeaves(const std::string& path);
  // The files written under directory, read-only when asked (kpp's cache of releases).
  bool writeFiles(const fs::path& directory, const std::vector<ReleaseFile>& files, bool readOnly, std::string& error);
  std::string manifestOf(const std::vector<ReleaseFile>& files);
  std::string treeHashOf(const std::string& manifest);
  uint32_t crc32(std::string_view data);
  std::string zipOf(const std::vector<ReleaseFile>& files);
  // The files of a release's archive (stored or deflated entries), sorted by path, each checked against its CRC and
  // size, their total at most limit bytes; false for a damaged archive, a path that leaves its directory, an
  // entry that is no regular file, or two paths that differ only in letter case.
  bool unzip(const std::string& archive, size_t limit, std::vector<ReleaseFile>& files, std::string& error);
  // TextDiff.cpp: line diffs of a project's copy of a release and the release (kpp diff).
  struct LineChange
  {
    size_t a = 0, aCount = 0, b = 0, bCount = 0; // the lines a.. of the old text replaced by the lines b.. of the new
  };
  // The text's lines, each with its line end (the last may have none).
  std::vector<std::string_view> splitLines(std::string_view text);
  // The changes from before to after, the fewest lines changed (Myers' difference), lines compared without a CR before
  // their LF.
  std::vector<LineChange> diffLines(const std::vector<std::string_view>& before, const std::vector<std::string_view>& after);
  // A file's changes from before to after (null: the file is new, or gone) as a unified diff with git's headers (a/PATH,
  // b/PATH), three lines of context; "" when the texts differ only in CRs before LFs. A binary file (a NUL in its first
  // 8000 bytes) is git's "Binary files ... differ".
  std::string unifiedDiff(const std::string& path, const std::string* before, const std::string* after);
  // A three-way merge of a file (kpp update): the copy's changes (ours) against the release it came from (base) and the
  // new release's (theirs). A change of one side alone is taken, a change both made the same once, and the rest are
  // conflicts, marked as git marks one with the base between (merge.conflictStyle diff3): <<<<<<< ours, ||||||| base,
  // =======, >>>>>>> theirs. Changes next to each other are a conflict too. The lines that are not the copy's own take
  // its line ends.
  struct MergeNames
  {
    std::string ours, base, theirs;
  };
  struct MergedText
  {
    std::string text;
    size_t conflicts = 0;
  };
  MergedText mergeLines(std::string_view base, std::string_view ours, std::string_view theirs, const MergeNames& names);
  // Menu.cpp
  int newProject(const fs::path& directory);
  std::string ask(const char* prompt);
  bool interactiveInput();
  int menu(const fs::path& root, CompileFunction compile, bool asking);
}
