// The driver: the command line's options, the report, usage and the version; its declarations
// in Options.hpp (Driver.hpp). A translation unit of its own since 2026-11-05
// (main.cpp split, stage 2), moved without a change.
#include "Driver.hpp"

namespace driver
{
int report(const char* format, ...)
{
  if (quietOutput)
    return 0;
  va_list args;
  va_start(args, format);
  int n = vprintf(format, args);
  va_end(args);
  return n;
}

bool isCSource(const std::filesystem::path& path)
{
  return path.extension() != ".kpp" && path.string().rfind("<", 0) != 0;
}

void usage(FILE* out)
{
  fprintf(out,
          "usage: kpp [options] <file-or-dir>...\n"
          "       kpp [targets] [configurations] [options] in a project's directory (build.kpp: --run ARGS,\n"
          "       --test, --set NAME=VALUE, --verbose (kpp's report of each build), --rebuild (from scratch),\n"
          "       --clean (the cells' kpp objects and compile servers gone), --registry URL|DIR (registry libraries\n"
          "       from a registry over HTTPS or a store in a directory), --locked (build.lock kept as it is) and the\n"
          "       options below; kpp new, kpp options, kpp measure [--rounds N] [--compare DIR] [--check]; docs/build.md)\n"
          "       kpp publish (--registry URL | --store DIR) [--key FILE] in a library's directory: its release, signed,\n"
          "       sent to a registry over HTTPS or written into a store in a directory; kpp publish --confirm --registry URL:\n"
          "       the code from the registry's mail for a release it keeps back; kpp login --registry URL [--key FILE]: this\n"
          "       computer's key added to your account there (docs/build.md, \"Publishing a library\")\n"
          "       kpp vendor [NAMES], kpp diff NAME, kpp update [NAMES] [--check] [--overwrite] in a project's directory:\n"
          "       registry libraries' releases copied into libraries/NAME for the project to change; a copy's changes as a\n"
          "       patch; each library moved to its newest release, a copy's changes merged (docs/build.md, \"build.lock and\n"
          "       the copies\")\n"
          "       kpp query [--project DIR] [--target T] [--configuration C] TOOL [ARGUMENTS] in a project's directory, or\n"
          "       for the project at DIR (another checkout's, a worktree's): what an agent asks of the program by names, several in one query (find, declaration, members, references, callers,\n"
          "       body, implementations, tests, rename, outline, check), answered by the cell's compile server\n"
          "       (docs/code-queries.md; kpp query --help)\n"
          "       kpp fix [--target T] [--configuration C] in a project's directory: every fix an error or a warning\n"
          "       states exactly (\"write `NEW`, not `OLD`\", \"remove `OLD`\") made in the project's files, checked again\n"
          "       until none is left (docs/build.md, \"kpp fix\")\n"
          "       kpp --mcp [--project DIR] [--target T] [--configuration C] in a project's directory: the same tools for an agent, as a\n"
          "       Model Context Protocol server on stdin and stdout (started by the agent: .mcp.json)\n"
          "       kpp docs [PAGE [SECTION]]: kpp's documentation, installed beside the compiler: its pages, one page, or\n"
          "       the sections of it whose headings have SECTION's words (kpp docs build sanitizers)\n"
          "  --version     the version and commit, the compiler, the toolchain a build takes, the standard library\n"
          "  --help        this list\n"
          "  -j N          worker threads (default: hardware threads)\n"
          "  --ext .x,.y   file extensions to pick up (default .cpp,.hpp,.h,.kpp)\n"
          "  --repeat N    lex the corpus N times, report the best time\n"
          "  --dump        print tokens\n"
          "  --lex-only    skip parsing\n"
          "  --errors N    show the first N parse errors (default 20)\n"
          "  --unresolved N show the N most common unresolved names (default 25)\n"
          "  --why N       per cause of unknown expression types, the N most common failing constructs\n"
          "  --why-at F:L  print every expression typed on line L of the file whose path ends with F (F:L,F:L,... for several)\n"
          "  --access-warnings  warn of private and protected members named outside their class, its derived classes and\n"
          "                its friends, and of structs with a private member, a non-public base or a virtual function\n"
          "                (docs/design.md, \"struct and class\"); no error, no other change\n"
          "  --indentation-warnings  on by default (kept for scripts): warn of a statement indented as if it were in the body of\n"
          "                the if, else, for or while above it, a single statement without braces it is not part of\n"
          "                (clang's -Wmisleading-indentation)\n"
          "  --unused-checks  on by default (kept for scripts): a local, parameter or lambda capture nothing uses, and a local\n"
          "                only ever assigned, is an error (kovarex, 2026-11-11; `(void)x;` or [[maybe_unused]] keep one)\n"
          "  --slip-checks  on by default (kept for scripts): an assignment as a condition, an `if` whose body is `;`, a switch\n"
          "                on an enum naming neither every enumerator nor a default and an integer division stored in a\n"
          "                floating variable, parameter or member are errors (kovarex, 2026-11-11)\n"
          "  --unused-field-checks  on by default (kept for scripts): a private data member nothing names is an error\n"
          "                (kovarex, 2026-11-11; [[maybe_unused]] keeps one)\n"
          "  --zero-null-warnings  a literal 0 that would be a pointer (an error, docs/design.md, \"The core language\") is a\n"
          "                warning instead: convert.cmd's nullptr pass rewrites what they name\n"
          "  --implicit-uses FILE  write each constructor and conversion operator marked `implicit`, its uses as an\n"
          "                implicit conversion and how often whether it converts implicitly was asked (the converter's\n"
          "                list of the marks it may drop; docs/design.md \"Explicit by default\"); no other change\n"
          "  --this-warnings  warn of each unqualified name that finds a data member or a member function, which\n"
          "                required `this.` writes `this.x` (the readme's Planned); no error, no other change\n"
          "  --this-pointer  the program's own files keep C++'s `this` (the pointer, a bare name a member), for\n"
          "                --this-warnings and --this-reference-warnings, the warnings that convert from it (docs/design.md 23c, 23d)\n"
          "  --plain-enum-warnings  warn of each plain (unscoped) enum and each use of its enumerators by kind (bits,\n"
          "                integer, array index or size: kpp has only enum class, docs/design.md 8.4); no other change\n"
          "  --char-sign-warnings  warn of each place where a plain char's value of 128 to 255 gives another result\n"
          "                signed, as kpp's char is, than unsigned, as a build with -funsigned-char has it (an index, a\n"
          "                widening, a comparison by size or with an int, a division, a shift right, a conversion from a\n"
          "                float); no other change. On in --convert when the predefines define __CHAR_UNSIGNED__\n"
          "  --this-reference-library NAME  with --this-pointer: the sources of the library NAME (--library-root) have\n"
          "                kpp's `this`, the object, all the same\n"
          "  --this-reference-warnings  warn of each use of `this` that changes once it is a reference (`this->`,\n"
          "                `*this`, its address, `[this]`, a null test: docs/design.md 23d); no error, no other change\n"
          "  --return-copy-warnings  warn of each `return x;` of a class object that is copied or moved, not built in\n"
          "                the result's place (a named return), and why; no error, no other change\n"
          "  --struct-rule  a struct is a public value type: one with a private or protected section, a base that is not\n"
          "                public or a virtual function, or deriving from a polymorphic class is an error (docs/design.md,\n"
          "                \"struct and class\"; the default: accepted, it changes nothing)\n"
          "  --c-type-warnings  warn of each C name of an integer type (int, unsigned, short, long, long long, signed\n"
          "                and unsigned char, int32_t, size_t ...) written outside extern \"C\", the C headers and the\n"
          "                standard library, naming kpp's (i32, u64 ...) (docs/design.md, \"Integer types and sizes\"); no error\n"
          "  --quiet       no statistics\n"
          "  --msvc-diagnostics  diagnostics at path(line) instead of path:line, the form Visual Studio's\n"
          "                Error List reads (docs/build.md)\n"
          "  --diagnostic-columns  the column too where it is known: path:line:column, path(line,column)\n"
          "                (`kpp --lsp`, docs/editors.md)\n"
          "  --emit-llvm F write LLVM IR for the program to F\n"
          "  --emit-asm F  with --exe, or in a project's directory with one target and one configuration: the assembly\n"
          "                of the executable's code written to F, as that build compiles it (an optimized build's from\n"
          "                its link's optimization across modules); the build is one without the compile server\n"
          "  --via-cpp     each module written as C++ (EXE.k.cpp) and compiled as that: for a platform whose own C++\n"
          "                compiler builds the program (docs/cpp-backend.md)\n"
          "  --exe F       compile the program to the executable F (needs clang)\n"
          "  --check       every error a build reports, codegen's included, writing nothing\n"
          "  --packages    the code packages (each directory, named as it is; docs/design.md, \"Code packages\")\n"
          "                with their README.md's first paragraph and the names each file declares\n"
          "  --lsp [OPTIONS SOURCES]  a language server for an editor, on stdin and stdout (docs/editors.md)\n"
          "  --std DIR     standard library sources (default: stdlib next to the compiler)\n"
          "  --no-std      compile without the standard library\n"
          "  --library-root NAME DIR  the sources DIR (a directory or a file) are the library NAME's, whose\n"
          "                names are written NAME::name outside it (repeatable; design.md 16)\n"
          "  --unscoped-library-root NAME DIR  the same for an unscoped library: its names are bare everywhere\n"
          "  --cinclude D  directory searched by imported C headers (repeatable)\n"
          "  --lib F       a library (.lib) linked into the executable (repeatable)\n"
          "  --natvis F    the program's own .natvis (Visual Studio's rules for its types), linked into the PDB of\n"
          "                a --debug-info build for Windows beside the standard library's (repeatable; build.kpp's natvis)\n"
          "  --keep-symbol S  link in what defines the symbol S although nothing names it (a library's object that\n"
          "                registers itself), with any toolchain: link.exe's /INCLUDE:S, the GNU driver's -u S (repeatable)\n"
          "  --exclude F   leave out the file F found under the sources (repeatable; build.kpp's exclude)\n"
          "  --file-prefix-map FROM=TO  the paths the program's text holds (an assertion's message, a\n"
          "                CallerLocation's file) under the directory FROM start with TO (repeatable; kpp's\n"
          "                release and final builds: no path of this machine in the program)\n"
          "  --config N=V  build configuration constant config::N (bool, integer, enumerator or string)\n"
          "  --release     the same as --config debug=false\n"
          "  --optimize, --no-optimize  clang -O2 (ThinLTO, a whole link) or -O0, whatever config::debug is\n"
          "                (default: -O2 when config::debug is false; build.kpp's fastdebug: asserts in, optimized)\n"
          "  --lto thin|full  how an optimized build optimizes across its modules, in the link (lld): ThinLTO (the\n"
          "                default: each module with what it imports from the others, in parallel), or full LTO (one\n"
          "                optimization over the whole program, its code generated in one partition per thread:\n"
          "                build.kpp's final, as FinalRelease's /GL and /LTCG)\n"
          "  --lto-partitions N  full LTO's code generated in N partitions (default: one per thread); 1 when C\n"
          "                libraries built with -flto join it (their statics stay theirs: docs/build.md)\n"
          "  --opt-level N  clang's -O for an optimized build's modules and its link: 2 (the default) or 3\n"
          "  --profile-generate D  an optimized build whose program counts what it runs, and as it ends adds the counts to\n"
          "                those in the directory D (docs/build.md, \"Profile guided optimization\")\n"
          "  --profile-use P  an optimized build optimized for such counts, those in the directory P or a profile merged\n"
          "                from them (EXE.profdata); functions that changed since are optimized without, and a note says how many\n"
          "  --modules N   split the program into N IR modules compiled in parallel (default: four per thread, two in a release build)\n"
          "  --codegen-threads N  threads emitting IR (default: --threads; the IR does not depend on it)\n"
          "  --keep-going  compile and link the IR codegen emitted even when it reported errors (functions with\n"
          "                errors are left out; the link lists what is missing); with --check: codegen's errors\n"
          "                beside the front end's, which --check alone reports first\n"
          "  --stub-missing  with --keep-going, a bring-up tool: every function left out (or used without a\n"
          "                definition) is a stub that prints its name and line and aborts when called, so the\n"
          "                program links; the errors are still reported and the exit code is still 1\n"
          "  --no-inline   keep every call a call: no trivial function is emitted in its caller\n"
          "                (docs/compile-speed.md, \"Inlining trivial functions\")\n"
          "  --no-fold     compile every instance of a template: a debug or release build compiles once the instances\n"
          "                whose code is the same, and the debugger shows the others as the one compiled (docs/debugging.md)\n"
          "  --coverage    record which of the program's own code runs: its statements, each condition's true and\n"
          "                false, a switch's missing default (docs/design.md 28); the tests' runner writes it\n"
          "                (--coverage FILE after --), a program at its exit (KPP_COVERAGE_FILE, else kpp-coverage.json);\n"
          "                the constant config::coverage says it; no trivial function is inlined\n"
          "  --clang-flags F  more flags clang compiles the modules with; they are part of each module's cache key\n"
          "  --sanitize L  sanitizers, a comma-separated list: address (clang's AddressSanitizer: every load\n"
          "                and store of kpp's code checked, its runtime linked; Windows, Linux and macOS arm64,\n"
          "                whose runtime goes beside the executable), thread (ThreadSanitizer, Linux\n"
          "                only), undefined (kpp's own checks of division by zero, shift counts and float to\n"
          "                integer conversions, through the assert hook) and overflow (signed overflow, which kpp\n"
          "                wraps, checked the same way); config::sanitizeAddress, config::sanitizeThread,\n"
          "                config::sanitizeUndefined and config::sanitizeOverflow say which (docs/build.md, \"Sanitizers\")\n"
          "  --sanitize-callbacks PREFIX  with --sanitize address, a program that brings its own checker: every load\n"
          "                and store of kpp's code calls the program's PREFIXload1/2/4/8/16(address),\n"
          "                PREFIXstore1/2/4/8/16(address), PREFIXloadN and PREFIXstoreN(address, size), and a copy or\n"
          "                fill its PREFIXmemcpy, PREFIXmemmove or PREFIXmemset, in place of AddressSanitizer's checks\n"
          "                (docs/build.md, \"Sanitizers\")\n"
          "  --incremental-link  a debug build links incrementally: the next link redoes only the objects that\n"
          "                changed. For Windows link.exe's (/INCREMENTAL), as long as the executable and its .ilk\n"
          "                stay, every function kept (/OPT:NOREF); for x86-64 Linux, on such a machine, kpp's own:\n"
          "                what an edit changed is written over its last version in the executable\n"
          "  --subsystem S  a Windows program's subsystem: console (the default) or windows, the GUI one:\n"
          "                started, it opens no console window (/SUBSYSTEM:WINDOWS, main still its entry)\n"
          "  --defer-link  write the link command to EXE.link.command (and EXE.link.pending when this build's\n"
          "                objects are new) instead of linking: kpp links once the C libraries, built alongside, are there\n"
          "  --toolchain T  bundled: the installation's own, beside kpp (bin, the default where there is one):\n"
          "                llvm-mingw on Windows, which builds windows-gnu with nothing of Visual Studio's, and\n"
          "                LLVM's clang and lld on a Mac; msvc: Visual Studio's clang and link.exe (Windows' default\n"
          "                otherwise, and what --incremental-link needs; design.md 17); xcode: on a Mac, Xcode's clang\n"
          "                and Apple's linker for what is not kpp code; a list in the order preferred (msvc,bundled):\n"
          "                the first of them this machine has\n"
          "  --debug-info  line tables in the objects (CodeView) and a .pdb next to the executable: a debugger\n"
          "                steps through the kpp source (docs/debugging.md)\n"
          "  --target T    build for T: windows, linux, freebsd, macos, macos-x64, or a triple; the host's own\n"
          "              by default (docs/design.md, \"Targets and hosts\"); sets config::platform and config::arch\n"
          "  --sysroot D   the target's C headers and libraries, for a target other than the host\n"
          "                (tools/sysroot/ makes one for Linux from WSL); for macos, the macOS SDK (or SDKROOT)\n"
          "  --convert D   rewrite the C++ inputs as kpp sources under D, each file at its input's name and its path\n"
          "                below it (two inputs of one name are an error where their files would meet, or with\n"
          "                --convert-base; see the readme's Existing code)\n"
          "  --convert-base B  with --convert: each file at its input's path below B, not below its input\n"
          "  --convert-release with --convert: preprocess as the game's Release (NDEBUG), not FastDebug\n"
          "  --convert-final   with --convert: preprocess as the game's FinalRelease (Release, FINAL_RELEASE, ALL_IN_ONE)\n"
          "  --convert-marks   with --convert: mark each #if group, for --convert-merge\n"
          "  --convert-platform windows|linux|freebsd|mac  with --convert: preprocess as the game's build for that platform\n"
          "  --convert-predefines FILE  with --convert: the compiler's predefined macros (clang -dM -E) and the build's\n"
          "                -D flags, with --convert-platform linux, freebsd or mac, or with windows in place of MSVC's:\n"
          "                a program's whole build, none of the game's defines\n"
          "  --convert-game-defines  with --convert-predefines: the game's defines too (its conversions give clang's alone)\n"
          "  --convert-fmt-version N  with --convert: the program's {fmt} major version (11 or later), whose precision cuts\n"
          "                a text: to code points before 12, to display columns from 12 (without it no such field is written)\n"
          "  --convert-merge-platform W L OUT  one configuration's marked Windows and Linux conversions as one, by config::platform\n"
          "  --convert-define NAME, --convert-undefine NAME  with --convert: a variant of the build, NAME defined or not\n"
          "                (UNICODE: a wide build, Windows' W functions where the game's narrow one has A)\n"
          "  --convert-merge-flag OFF ON OUT COND  two builds' marked conversions as one, by the config constant\n"
          "                COND (config::steam): false in OFF's builds, true in ON's\n"
          "  --convert-this-reference DIR...  write `this` as a reference in the .kpp files below each directory\n"
          "  --convert-style PATH...  the converter's code style (long lines split, one-liners, empty lines) on\n"
          "                each .kpp file given and those below each directory given\n"
          "  --convert-merge D R OUT [CHOICES [F]]  the configurations' marked conversions D and R (and the final F) as one, into OUT\n"
          "                root's name (B\\libraries\\Lua\\lapi.c as D\\libraries\\Lua\\lapi.kpp)\n"
          "  --c-sources   with --convert: the inputs are C (a C library), converted by C's rules\n"
          "  --convert-library NAME DIR  with --convert: the program uses the scoped library NAME, converted\n"
          "                into DIR: its names are written NAME::name (design.md 16)\n"
          "  --server      build through a compile server for these arguments, started if none runs\n"
          "                (docs/compile-speed.md, \"The compile server: protocol\")\n"
          "  --stop-server stop the compile server of the other arguments\n"
          "  --stop-all-servers  alone: stop every compile server of this user (a server also exits by\n"
          "                itself once the kpp it was started from changes, or after an idle hour)\n"
          "  --server-idle MINUTES  the compile server of this build exits after MINUTES without a build, not after\n"
          "                an hour (0: as soon as the build is done); in a project, build.kpp.user's serverIdleMinutes\n"
          "                says it for every build\n"
          "  --no-server   in a project's directory, and with --run and --test: build in a kpp process that ends\n"
          "                with the build; no compile server is started or left running\n"
          "  --generate-visual-studio-files, --generate-vs-code-files  write project files for the build the\n"
          "                other arguments describe, debug and release, listing every source file, instead of\n"
          "                building (build\\visual-studio\\, .vscode\\; docs/build.md, \"Project files for an IDE\")\n"
          "  --run F ARGS  build F (a file or directory) with the options before --run and run it with ARGS;\n"
          "                the exit code is the program's (docs/design.md, \"Running and testing kpp code\");\n"
          "                it builds through the compile server unless --no-server is among the options;\n"
          "                in a project's directory F is a .kpp file, any other first argument the project's\n"
          "  --tests       build the program's `test \"name\" { }` declarations with the test runner as main\n"
          "                (config::tests is true; docs/design.md 8.6)\n"
          "  --test F... [-- ARGS]  build the tests of F (files or directories) with the options before --test\n"
          "                and run them; ARGS go to the runner: --filter TEXT, --list, --report FILE\n"
          "  --no-run      with --run or --test: build only, and name the executable (one for another\n"
          "                --target, which this machine does not run, needs it)\n");
}

int printDocs(int argc, char** argv)
{
  namespace fs = std::filesystem;
  // Beside the compiler in an installation, the repository's in a build of kpp (as the standard library is found).
  fs::path docs = defaultStdlib(compilerPath()).parent_path() / "docs";
  const char* docsUsage = "usage: kpp docs                 the pages of kpp's documentation\n"
                          "       kpp docs PAGE            one page (kpp docs build, kpp docs stdlib/vector)\n"
                          "       kpp docs PAGE SECTION    the sections of PAGE whose headings have SECTION's words\n"
                          "                                (kpp docs build compile server)\n";
  if (argc == 3 && std::string(argv[2]) == "--help")
    return fputs(docsUsage, stdout), 0;
  for (int i = 2; i < argc; ++i)
    if (argv[i][0] == '-')
    {
      fprintf(stderr, "error: kpp docs has no option %s\n%s", argv[i], docsUsage);
      return 2;
    }
  std::error_code ec;
  // The pages: docs' .md files by their names without it, those of its directories as DIRECTORY/NAME; sorted.
  std::vector<std::pair<std::string, fs::path>> pages;
  for (fs::recursive_directory_iterator i(docs, ec), end; !ec && i != end; i.increment(ec))
    if (i->is_regular_file(ec) && i->path().extension() == ".md")
      pages.emplace_back(i->path().lexically_relative(docs).replace_extension().generic_string(), i->path());
  std::sort(pages.begin(), pages.end());
  if (pages.empty())
  {
    fprintf(stderr, "error: kpp's documentation is not at %s (an installation has it beside kpp; it is also at "
                    "https://github.com/kovarex/kpp/tree/master/docs)\n", docs.string().c_str());
    return 1;
  }
  auto linesOf = [](const fs::path& path)
  {
    std::vector<std::string> lines;
    std::string text;
    readFile(path, text);
    for (size_t at = 0; at < text.size();)
    {
      size_t end = std::min(text.find('\n', at), text.size());
      lines.push_back(text.substr(at, end - at));
      if (!lines.back().empty() && lines.back().back() == '\r')
        lines.back().pop_back();
      at = end + 1;
    }
    return lines;
  };
  if (argc == 2)
  {
    for (const auto& [name, path] : pages)
    {
      std::string title;
      for (const std::string& line : linesOf(path))
        if (line.starts_with("# "))
        {
          title = line.substr(2);
          break;
        }
      printf("%-28s %s\n", name.c_str(), title.c_str());
    }
    printf("\nkpp docs PAGE prints one, kpp docs PAGE SECTION its sections so headed (%s)\n", docs.string().c_str());
    return 0;
  }
  std::string wanted = fs::path(argv[2]).replace_extension().generic_string();
  const fs::path* page = nullptr;
  for (const auto& [name, path] : pages)
    if (name == wanted)
      page = &path;
  if (!page)
  {
    fprintf(stderr, "error: kpp's documentation has no page %s; its pages:", argv[2]);
    for (const auto& [name, path] : pages)
      fprintf(stderr, " %s", name.c_str());
    fprintf(stderr, "\n");
    return 2;
  }
  std::vector<std::string> lines = linesOf(*page);
  if (argc == 3)
  {
    for (const std::string& line : lines)
      printf("%s\n", line.c_str());
    return 0;
  }
  // A section is a heading's (to the next heading of its level or above) or a paragraph's or list item's that begins
  // with words in bold (to the next empty line, or the next item); headed: its heading in lower case, 0: none.
  auto lower = [](std::string text)
  {
    for (char& c : text)
      c = char(tolower(static_cast<unsigned char>(c)));
    return text;
  };
  auto headed = [&](const std::string& line, std::string& heading)
  {
    size_t level = line.find_first_not_of('#');
    if (level != std::string::npos && level > 0 && level <= 6 && line[level] == ' ')
      return heading = lower(line.substr(level + 1)), int(level);
    size_t bold = line.starts_with("- **") ? 4 : line.starts_with("**") ? 2 : 0;
    if (size_t end = bold ? line.find("**", bold) : std::string::npos; end != std::string::npos)
      return heading = lower(line.substr(bold, end - bold)), bold == 4 ? 8 : 7;
    return 0;
  };
  std::vector<std::string> words;
  for (int i = 3; i < argc; ++i)
    words.push_back(lower(argv[i]));
  size_t printed = 0;
  bool fenced = false; // (a # line of a code block is no heading)
  for (size_t i = 0; i < lines.size(); ++i)
  {
    if (lines[i].starts_with("```"))
      fenced = !fenced;
    std::string heading;
    int level = fenced ? 0 : headed(lines[i], heading);
    if (!level || !std::all_of(words.begin(), words.end(), [&](const std::string& w) { return heading.find(w) != std::string::npos; }))
      continue;
    if (printed++)
      printf("\n");
    size_t end = i + 1;
    for (bool inFence = false; end < lines.size(); ++end)
    {
      if (lines[end].starts_with("```"))
        inFence = !inFence;
      std::string next;
      int nextLevel = inFence ? 0 : headed(lines[end], next);
      if (level <= 6 ? nextLevel && nextLevel <= level : lines[end].empty() || (nextLevel && nextLevel <= level))
        break;
    }
    while (end > i + 1 && lines[end - 1].empty())
      --end;
    for (size_t k = i; k < end; ++k)
      printf("%s\n", lines[k].c_str());
    i = end - 1;
  }
  if (printed)
    return 0;
  fprintf(stderr, "error: no section of %s is headed with", wanted.c_str());
  for (const std::string& w : words)
    fprintf(stderr, " %s", w.c_str());
  fprintf(stderr, "; its headings:\n");
  fenced = false;
  for (const std::string& line : lines)
  {
    if (line.starts_with("```"))
      fenced = !fenced;
    if (size_t level = line.find_first_not_of('#'); !fenced && level != std::string::npos && level > 0 && level <= 6 && line[level] == ' ')
      fprintf(stderr, "  %s\n", line.c_str());
  }
  return 1;
}

int printVersion()
{
  std::filesystem::path compiler = compilerPath();
  if (*kppCommit())
    printf("kpp %s, commit %s\n", kppVersion(), kppCommit());
  else
    printf("kpp: version unknown (built outside a git checkout)\n");
  printf("compiler: %s\n", compiler.string().c_str());
  std::string problem = selectToolchain(compiler, "");
  std::string clang = problem.empty() ? clangPath() : "";
  // (the toolchain's default target: the bundled one's windows-gnu on Windows, else the host's own platform: a
  // Mac release's bundled toolchain, LLVM's clang and lld, builds macos)
  std::string byDefault = std::string("builds ") + hostTarget().name + " by default";
  std::string bundled = hostTarget().windows() ? std::string("builds windows-gnu by default") : byDefault;
  std::string kind = bundledToolchain()      ? "bundled: " + bundled
                     : getenv("KPP_CLANG") ? std::string("KPP_CLANG's")
                     : hostTarget().windows() ? "Visual Studio's: " + byDefault
                                              : "the system's: " + byDefault;
  std::error_code ec;
  if (!problem.empty())
    printf("toolchain: none: %s\n", problem.c_str());
  else if (std::filesystem::exists(clang, ec))
    printf("toolchain: %s (%s)\n", clang.c_str(), kind.c_str());
  else
    printf("toolchain: none: %s (%s) does not exist\n", clang.c_str(), kind.c_str());
  // Visual Studio's too where it is not the default: whether --toolchain msvc (and a build.kpp's
  // msvc,bundled) finds it here, and if not, what to install.
  if (!problem.empty() || bundledToolchain() || getenv("KPP_CLANG"))
  {
    std::string missing, msvc = visualStudioToolchain(missing);
    if (msvc.empty())
      printf("toolchain msvc: none: %s\n", missing.c_str());
    else
      printf("toolchain msvc: %s (Visual Studio's: --toolchain msvc)\n", msvc.c_str());
  }
  const char* backEnd = "clang's";
  if (tpdeBackend())
    backEnd = "LLVM's, in kpp, for a debug build of windows, windows-gnu or linux, and TPDE for the functions it takes of "
              "linux x86-64's (clang otherwise)";
  else if (inProcessBackend())
    backEnd = "LLVM's, in kpp, for a debug build of windows, windows-gnu or linux (clang otherwise)";
  printf("back end: %s\n", backEnd);
  // The sysroots --target freebsd, linux and linux-arm64 take without --sysroot (FreeBSD's always shown: a
  // release brings it; Linux's when there is one).
  for (const char* name : {"freebsd-x86_64", "linux-x86_64", "linux-arm64"})
  {
    std::string what;
    std::filesystem::path root = defaultSysroot(compiler, name, &what);
    if (!root.empty())
      printf("sysroot %s: %s%s\n", name, root.string().c_str(), what.empty() ? "" : (" (" + what + ")").c_str());
    else if (std::string_view(name) == "freebsd-x86_64")
      printf("sysroot %s: none (--target freebsd needs --sysroot)\n", name);
  }
  std::filesystem::path stdlib = defaultStdlib(compiler);
  printf("stdlib: %s%s\n", stdlib.string().c_str(), std::filesystem::is_directory(stdlib, ec) ? "" : " (missing)");
  // The official libraries use("NAME") finds when a project has no copy of its own.
  std::filesystem::path libraries = defaultLibraries(compiler);
  // (sorted: a directory's order is its file system's, alphabetical on NTFS and not on Linux's)
  std::vector<std::string> found;
  for (std::filesystem::directory_iterator i(libraries, ec), end; !ec && i != end; i.increment(ec))
    if (std::filesystem::is_regular_file(i->path() / "build.kpp", ec))
      found.push_back(i->path().filename().string());
  std::sort(found.begin(), found.end());
  std::string names;
  for (const std::string& n : found)
    names += (names.empty() ? "" : ", ") + n;
  printf("libraries: %s (%s)\n", libraries.string().c_str(), names.empty() ? "none" : names.c_str());
  // The allocator, checked (allocator.hpp): a kpp whose malloc is not it says so and exits 1.
  std::string allocatorProblem = allocator::check();
  if (allocatorProblem.empty())
    printf("allocator: %s\n", allocator::name());
  else
    printf("allocator: not %s: %s\n", allocator::name(), allocatorProblem.c_str());
  if (const char* test = getenv("KPP_ALLOCATOR_TRIM_TEST"); test && std::string(test) == "1" && allocatorProblem.empty())
  {
    allocatorProblem = allocator::trimCheck();
    printf("allocator trim: %s\n", allocatorProblem.empty() ? "checked" : allocatorProblem.c_str());
  }
  return allocatorProblem.empty() ? 0 : 1;
}
}
