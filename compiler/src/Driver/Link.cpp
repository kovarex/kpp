// The driver: the link's command and flags; its declarations in Link.hpp (Driver.hpp). A
// translation unit of its own since 2026-11-05 (main.cpp split, stage 2), moved without a change.
#include "Driver.hpp"

namespace driver
{
void deferLinkCommand(const Options& options, const std::string& command)
{
  for (auto [suffix, text] : {std::pair<const char*, const std::string*>{".link.command", &command}, {".link.pending", nullptr}})
    if (FILE* f = fopen((options.exe + suffix).c_str(), "wb"))
    {
      if (text)
        fwrite(text->data(), 1, text->size(), f);
      fclose(f);
    }
    else
    {
      fprintf(stderr, "cannot write %s%s\n", options.exe.c_str(), suffix);
      codegenExit = 1;
    }
}

std::string natvisPath(const Options& options)
{
  return std::filesystem::path(options.exe).replace_extension(".natvis").string();
}

// The link of every target but MSVC's takes lld (-fuse-ld=lld: ld.lld, lld's GNU driver), which clang
// finds beside itself or on PATH. Where it is not, the build fails naming it (B, 2026-11-06: a Linux
// host's clang may come without lld; never GNU ld in its place, whose links differ).
void requireLld()
{
  std::string ld = std::string("ld.lld") + host::executableSuffix();
  std::filesystem::path clang = clangPath();
  std::error_code ec;
  if (std::filesystem::exists(clang.parent_path() / ld, ec) || std::filesystem::exists(std::filesystem::canonical(clang, ec).parent_path() / ld, ec) ||
      !host::findOnPath("ld.lld").empty())
    return;
  fprintf(stderr, "error: the link needs ld.lld (lld), which is neither beside %s nor on PATH: install lld (apt install lld, dnf install lld, "
                  "pkg install llvm)\n",
          clang.string().c_str());
  codegenExit = 1;
}

std::filesystem::path clangRuntime(const std::string& directory, const std::string& name)
{
  std::error_code ec;
  std::filesystem::path own = compilerPath().parent_path() / "lib" / "clang" / "19" / "lib" / directory / name;
  if (std::filesystem::is_regular_file(own, ec))
    return own;
  // Else its clang's own, in that clang's resource directory (BIN/../lib/clang/VERSION/lib/DIRECTORY): a Mac's
  // LLVM has macOS's (Homebrew's llvm@19, KPP_CLANG on CI's Mac), a Linux distribution's clang Linux's
  // (Ubuntu's libclang-rt-19-dev), Visual Studio's and llvm-mingw's neither. The newest version's when there
  // are several.
  std::string clang = clangPath();
  std::vector<std::filesystem::path> found;
  if (!clang.empty())
    for (const std::filesystem::path& bin : {std::filesystem::path(clang).parent_path(), std::filesystem::canonical(clang, ec).parent_path()})
      if (!bin.empty())
        for (const std::filesystem::directory_entry& version : std::filesystem::directory_iterator(bin.parent_path() / "lib" / "clang", ec))
          if (std::filesystem::path runtime = version.path() / "lib" / directory / name; std::filesystem::is_regular_file(runtime, ec))
            found.push_back(runtime);
  std::sort(found.begin(), found.end());
  return found.empty() ? own : found.back(); // (none: kpp's own place, which the error names)
}

std::filesystem::path llvmTool(const std::string& name)
{
  std::filesystem::path clang = clangPath();
  std::error_code ec;
  // (first where clang is itself: beside a link to it, /usr/bin/clang-19, the tool may be another LLVM's)
  for (const std::filesystem::path& dir : {std::filesystem::canonical(clang, ec).parent_path(), clang.parent_path()})
    if (std::filesystem::path tool = dir / (name + host::executableSuffix()); !dir.empty() && std::filesystem::is_regular_file(tool, ec))
      return tool;
  return host::findOnPath(name);
}

std::filesystem::path macAddressSanitizerRuntime()
{
  return clangRuntime("darwin", "libclang_rt.asan_osx_dynamic.dylib");
}

std::filesystem::path linuxClangRuntime(const Options& options, const std::string& name)
{
  // (LLVM's per-target layout, lib/<triple>/libclang_rt.tsan.a, which LLVM's releases and kpp's copy have;
  // a distribution's clang may keep the older one, lib/linux/libclang_rt.tsan-<arch>.a)
  std::filesystem::path runtime = clangRuntime(options.target.triple, "libclang_rt." + name + ".a");
  std::error_code ec;
  if (!std::filesystem::is_regular_file(runtime, ec))
  {
    std::string arch = options.target.triple.substr(0, options.target.triple.find('-'));
    if (std::filesystem::path old = clangRuntime("linux", "libclang_rt." + name + "-" + arch + ".a"); std::filesystem::is_regular_file(old, ec))
      return old;
  }
  return runtime;
}

std::filesystem::path windowsThreadRuntime(const Options& options)
{
  // KPP_TEST_TSAN_RUNTIME (specs kpp/sanitize_thread_on_windows_*): another library's name, or `none`, the program brings a stand-in.
  const char* test = getenv("KPP_TEST_TSAN_RUNTIME");
  if (test && std::string_view(test) == "none")
    return {};
  return clangRuntime("windows", test ? test : options.target.gnu ? "libkpp_tsan-x86_64.a" : "kpp_tsan-x86_64.lib");
}

// --sanitize address for windows-gnu: MinGW-w64's AddressSanitizer is a DLL only (llvm-mingw's
// libclang_rt.asan_dynamic-x86_64.dll, beside its clang, which needs that toolchain's libc++.dll and
// libunwind.dll), so the executable gets a copy of each beside it and runs from anywhere. macOS's is a
// dylib only, LLVM's libclang_rt.asan_osx_dynamic.dylib, which the executable looks for beside itself
// (@executable_path): a copy goes there too. Linux's runtime is linked statically, and so is MSVC's where
// its clang has the static one (clang_rt.asan-x86_64.lib, to LLVM 18); a later clang has the DLL alone
// (clang_rt.asan_dynamic-x86_64.dll, in its resource directory), which the executable then imports: a copy
// of it goes beside the executable too. A file that is there with its size and time is left: a build that
// changes nothing copies nothing.
void placeSanitizerRuntime(const Options& options)
{
  if (!options.sanitizeAddress || !(options.target.windows() || options.target.mac()) || options.exe.empty())
    return;
  std::error_code ec;
  std::filesystem::path clang = std::filesystem::canonical(clangPath(), ec);
  std::filesystem::path into = std::filesystem::absolute(options.exe, ec).parent_path();
  std::vector<std::filesystem::path> runtime;
  if (options.target.mac())
    runtime.push_back(macAddressSanitizerRuntime());
  else if (options.target.gnu)
    for (const char* name : {"libclang_rt.asan_dynamic-x86_64.dll", "libc++.dll", "libunwind.dll"})
      runtime.push_back(clang.parent_path() / name);
  else if (std::filesystem::path dynamic = clangRuntime("windows", "clang_rt.asan_dynamic-x86_64.dll");
           std::filesystem::is_regular_file(dynamic, ec) && !std::filesystem::is_regular_file(dynamic.parent_path() / "clang_rt.asan-x86_64.lib", ec))
    runtime.push_back(dynamic);
  for (const std::filesystem::path& from : runtime)
  {
    std::string name = from.filename().string();
    if (!std::filesystem::exists(from, ec))
    {
      fprintf(stderr, "error: --sanitize address for %s needs AddressSanitizer's runtime, %s, beside %s, which has none\n", options.target.name.c_str(),
              name.c_str(), from.parent_path().string().c_str());
      codegenExit = 1;
      return;
    }
    if (std::string error; !placeRuntimeFile(from, into, error))
    {
      fprintf(stderr, "error: %s\n", error.c_str());
      codegenExit = 1;
      return;
    }
  }
}

bool linkKeepsEverySection(const Options& options)
{
  return options.incrementalLink || (!options.optimize && !options.target.windows() && !options.target.mac());
}

std::string linkFlags(const Options& options, bool wideEntry)
{
  if ((options.target.gnu || !options.target.windows()) && !xcodeToolchain()) // (--toolchain xcode: Apple's linker)
    requireLld();
  // Windows' GNU dialect (windows-gnu): lld's GNU driver, unused sections dropped as /OPT:REF
  // drops them, the Windows libraries programs commonly reach, ucrtbase's functions MinGW-w64's
  // import libraries leave out, -municode for a wmain, --lib files.
  if (options.target.gnu)
  {
    std::string flags = targetFlags(options).substr(1) + " -fuse-ld=lld -Wl,--gc-sections -luser32 -ladvapi32 -lshell32 -lole32 -lws2_32";
    flags += gnuRuntime(options);
    flags += libraryCaseDirectory(clangPath(), options.target.triple);
    if (!options.sysroot.empty())
      flags += " \"--sysroot=" + options.sysroot + "\"";
    if (wideEntry)
      flags += " -municode";
    // --subsystem windows: the GUI subsystem, no console window; lld then enters through MinGW-w64's
    // WinMainCRTStartup, which calls main (or wmain) as mainCRTStartup does.
    if (options.windowsSubsystem)
      flags += " -Wl,--subsystem,windows";
    // The PDB, with the .natvis in it as the MSVC link's /NATVIS puts it (lld's COFF option through
    // --Xlink): Visual Studio shows the library's values in a windows-gnu build too, the bundled
    // toolchain's default.
    if (options.debugInfo)
    {
      flags += " -g -Wl,--pdb= \"-Wl,--Xlink=/natvis:" + natvisPath(options) + "\"";
      for (const std::string& file : options.natvisFiles)
        flags += " \"-Wl,--Xlink=/natvis:" + file + "\"";
      if (options.optimize) // (the PDB named without its directory, as below)
        flags += " -Wl,--Xlink=/pdbaltpath:%_PDB%";
    }
    for (const std::string& symbol : options.keepSymbols)
      flags += " -Wl,-u," + symbol;
    for (const std::string& lib : options.libs)
      flags += " \"" + linkedLibrary(options, lib) + "\"";
    if (options.sanitizeThread) // (a renamed function that a library takes from a DLL is the runtime's, linked in)
      flags += " -Wl,--Xlink=/ignore:4217";
    return flags;
  }
  // macOS (design.md, "Targets and hosts", stage 8, M3): ld64.lld through clang's Darwin driver,
  // which passes -arch, -platform_version (the triple's oldest system and the SDK's version, read from
  // its SDKSettings.json), -syslibroot and -lSystem: the C library, its math, threads and the unwinder
  // are all libSystem's. The SDK goes as -isysroot (given --sysroot instead the driver reads no
  // version from it), unused code is dropped (-dead_strip, as --gc-sections), and ld64.lld signs arm64
  // output ad hoc itself (macOS runs no unsigned arm64 program). A symbol to keep has Mach-O's
  // leading underscore.
  if (options.target.mac())
  {
    // --toolchain xcode: Apple's linker, which Xcode's clang runs by default; it takes the same flags.
    std::string flags = targetFlags(options).substr(1) + (xcodeToolchain() ? "" : " -fuse-ld=lld") + " -Wl,-dead_strip";
    // The personality's weak references to kpp_eh_offset and kpp_eh_terminate (Runtime.cpp), which a
    // program without a throw of its own does not define: ELF makes a missing one null, ld64.lld wants
    // every undefined symbol found unless told (-U), and dyld then binds the missing weak import to
    // null too. A program that defines them links them as any symbol.
    flags += itaniumRuntime(options); // (an empty one, its error printed, fails the link by name)
    flags += " -Wl,-U,_kpp_eh_offset -Wl,-U,_kpp_eh_terminate";
    if (!options.sysroot.empty())
      flags += " -isysroot \"" + options.sysroot + "\"";
    for (const std::string& symbol : options.keepSymbols)
      flags += " -Wl,-u,_" + symbol;
    for (const std::string& lib : options.libs)
      flags += " \"" + lib + "\"";
    return flags;
  }
  // Another target (ELF): ld.lld with the target's sysroot, unused sections dropped as /OPT:REF
  // drops them in an optimized build, the C library's math and threads (libm and pthreads are
  // libraries of their own there), --lib files. An unoptimized build keeps its unused sections: lld's
  // search for them is serial, 0.15 s of the game's 0.72 s debug link, which every edit build ran
  // (2026-12-12; the executable 6 MB larger, of 172). Its link takes 8 of lld's threads at most: lld takes 16 where the
  // machine has them, and the time they spend starting and waiting for one another is more than they save.
  if (!options.target.windows())
  {
    std::string flags = targetFlags(options).substr(1) + " -fuse-ld=lld" +
                        (linkKeepsEverySection(options) ? " -Wl,--threads=" + std::to_string(std::clamp(options.threads, 1u, 8u)) : " -Wl,--gc-sections") +
                        " -lm -pthread";
    // FreeBSD links statically: kpp.net's programs then need none of the host's shared libraries,
    // and keep running when NearlyFreeSpeech.NET upgrades its realm (design.md, "Targets and
    // hosts", stage 6).
    if (options.target.os == Target::Os::FreeBSD)
      flags += " -static";
    flags += itaniumRuntime(options); // (an empty one, its error printed, fails the link by name)
    if (!options.sysroot.empty())
      flags += " \"--sysroot=" + options.sysroot + "\"";
    for (const std::string& symbol : options.keepSymbols)
      flags += " -Wl,-u," + symbol;
    for (const std::string& lib : options.libs)
      flags += " \"" + lib + "\"";
    return flags;
  }
  // (an optimized build's /OPT:ICF said, not left to the default, which /DEBUG turns off: a release
  // build's code is the same with its PDB and without)
  std::string flags = options.optimize           ? "-Wl,/OPT:REF -Wl,/OPT:ICF"
                      : options.incrementalLink ? "-Wl,/OPT:NOREF -Wl,/INCREMENTAL"
                                                : "-Wl,/OPT:REF -Wl,/OPT:NOICF";
  flags += " -llegacy_stdio_definitions -luser32 -ladvapi32 -lshell32 -lole32 -lws2_32";
  // The bundled toolchain links with its lld-link; Visual Studio's clang with link.exe, named, since clang's default
  // differs by release (Visual Studio 2026's clang 22 takes lld-link, which has no /INCREMENTAL, .ilk or /time+). An
  // optimized build's LTO puts its own -fuse-ld=lld first, which a later one would undo.
  if (bundledToolchain())
    flags += " -fuse-ld=lld";
  else if (!options.optimize)
    flags += " -fuse-ld=link";
  // --subsystem windows: the GUI subsystem, no console window, as Factorio's C++ Release and FinalRelease
  // link (/SUBSYSTEM:WINDOWS). Its default entry would be WinMain's: main's is named instead (wmain's,
  // as Factorio's /ENTRY:"wmainCRTStartup", or main's).
  if (wideEntry)
    flags += " -Wl,/ENTRY:wmainCRTStartup";
  else if (options.windowsSubsystem)
    flags += " -Wl,/ENTRY:mainCRTStartup";
  if (options.windowsSubsystem)
    flags += " -Wl,/SUBSYSTEM:WINDOWS";
  if (options.debugInfo)
  {
    flags += " -Wl,/DEBUG \"-Wl,/NATVIS:" + natvisPath(options) + "\""; // (the .natvis in the PDB: Visual Studio loads it with it)
    for (const std::string& file : options.natvisFiles) // (the program's own: --natvis, build.kpp's natvis)
      flags += " \"-Wl,/NATVIS:" + file + "\"";
    // An optimized build (release, final: debug information by default, kovarex 2026-11-07) names its
    // PDB without the directory, so that the executable holds no path of this machine; the debugger
    // and dbghelp (a crash report's names) find it beside the executable.
    if (options.optimize)
      flags += " -Wl,/PDBALTPATH:%_PDB%";
  }
  for (const std::string& symbol : options.keepSymbols)
    flags += " -Wl,/INCLUDE:" + symbol;
  // (a copy as a linker option: clang's driver, asked for link.exe's arguments before the copies are made, refuses a file that is
  // not there, as it does one whose path has a letter outside ASCII)
  for (const std::string& lib : options.libs)
  {
    const std::string linked = linkedLibrary(options, lib);
    flags += (linked != lib ? " -Xlinker \"" : " \"") + linked + "\"";
  }
  if (options.sanitizeThread) // (as above)
    flags += " -Wl,/IGNORE:4217";
  return flags;
}

// An optimized ELF build's debug information goes into a file of its own, NAME.debug beside the
// executable, as a Windows build's goes into its PDB (kovarex 2026-11-07: release builds have debug
// information for crash reports, the code unchanged): llvm-objcopy copies the DWARF out, then strips
// it from the executable and leaves a .gnu_debuglink naming the file, where gdb, lldb and a crash
// report's symbolizer look for it. A debug build keeps its DWARF in the executable.
std::string linkTemporaryFolder(const Options& options)
{
  if (!options.target.msvc() || !hostTarget().windows())
    return "";
  std::error_code ec;
  std::filesystem::path temp = std::filesystem::temp_directory_path(ec);
  if (!ec && !temp.empty())
    return "";
  return "set \"TMP=" + std::filesystem::absolute(options.exe, ec).parent_path().string() + "\"&& ";
}

std::string splitDebugInfoCommand(const Options& options)
{
  // (macOS keeps its DWARF in the module objects, which the executable's debug map names, as a Mac
  // build does until dsymutil gathers it into a .dSYM: the macOS plan's M5)
  if (!options.debugInfo || !options.optimize || options.target.windows() || options.target.mac() || options.exe.empty())
    return "";
  std::filesystem::path tool = llvmTool("llvm-objcopy");
  if (tool.empty())
  {
    fprintf(stderr, "error: an optimized build's debug information goes into %s.debug with llvm-objcopy, which is neither beside %s nor on "
                    "PATH: install LLVM's tools (apt install llvm, dnf install llvm, pkg install llvm), or build without --debug-info\n",
            options.exe.c_str(), clangPath().c_str());
    codegenExit = 1;
    return "";
  }
  std::string debugFile = options.exe + ".debug";
  return " && \"" + tool.string() + "\" --only-keep-debug \"" + options.exe + "\" \"" + debugFile + "\" && \"" + tool.string() +
         "\" --strip-debug \"--add-gnu-debuglink=" + debugFile + "\" \"" + options.exe + "\"";
}

std::string ltoLinkFlags(const Options& options)
{
  std::string flags;
  if (!options.optimize || xcodeToolchain()) // (--toolchain xcode: these are lld's options, and the link is Apple's linker's)
    return flags;
  bool msvc = options.target.msvc();
  std::string partitions = std::to_string(options.ltoPartitions ? options.ltoPartitions : std::max(1u, options.threads));
  std::string level = std::to_string(options.optLevel);
  // (ld64.lld has no LTO partitions: a full LTO link for macOS is one)
  if (options.fullLTO && !options.target.gnu && !options.target.mac())
    flags += msvc ? " -Wl,/opt:lldltopartitions=" + partitions : " -Wl,--lto-partitions=" + partitions;
  if (options.optLevel != 2)
    flags += msvc ? " -Wl,/opt:lldlto=" + level : " -Wl,--lto-O" + level;
  // The link verifies no module again: clang did as it compiled each one (-fverify-intermediate-code, ModuleCompile.cpp). lld
  // would before and after it optimizes them, and LLVM's reader each copy of a module that another imports functions from
  // (UpgradeDebugInfo, for debug information of older versions than kpp writes): 4% of the game's release link, for the same
  // executable. (lld's COFF drivers have no option for the first, nor has LLVM 19's ld64.lld.)
  if (!msvc && !options.target.gnu && !options.target.mac())
    flags += " -Wl,--disable-verify";
  flags += msvc ? " -Wl,/mllvm:-disable-auto-upgrade-debug-info" : " -Wl,-mllvm,-disable-auto-upgrade-debug-info";
  // MinGW-w64's startup walks .ctors from its end, and LLVM writes the list reversed for that only
  // when told it has .ctors: lld's LTO back end assumes .init_array, so a release build's globals
  // were built last to first.
  if (options.target.gnu)
    flags += " -Wl,-mllvm,-use-ctors";
  // macOS: compact unwind for the functions whose personality is kpp's (ModuleCompile.cpp's compileFlags). A ThinLTO
  // build's back end is ld64.lld's, and the FDEs it would write otherwise were dropped from its objects: main's,
  // whose handlers no exception reached (thread O, 2026-11-13).
  if (options.target.mac())
    flags += " -Wl,-mllvm,-emit-compact-unwind-non-canonical";
  return flags.empty() ? flags : flags.substr(1);
}

// The program's global definition of main or wmain (`name`), or null.
static const FunctionDecl* entryDefinition(const std::vector<std::unique_ptr<ParsedFile>>& parsed, const SymbolTable& symbols, std::string_view name)
{
  for (const auto& file : parsed)
    for (Decl* d : file->decls)
      if (d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->body)
      {
        const QualifiedName& q = static_cast<FunctionDecl*>(d)->name;
        if (q.parts.size() == 1 && q.parts[0].special == 0 && q.parts[0].symbol != UINT32_MAX && symbols.name(q.parts[0].symbol) == name)
          return static_cast<FunctionDecl*>(d);
      }
  return nullptr;
}

bool definesWideEntryOnly(const std::vector<std::unique_ptr<ParsedFile>>& parsed, const SymbolTable& symbols)
{
  return !entryDefinition(parsed, symbols, "main") && entryDefinition(parsed, symbols, "wmain");
}

bool wideEntry(const std::vector<std::unique_ptr<ParsedFile>>& parsed, const SymbolTable& symbols, const Target& target)
{
  if (!target.windows())
    return false;
  if (const FunctionDecl* main = entryDefinition(parsed, symbols, "main"))
    return !main->params.empty();
  return entryDefinition(parsed, symbols, "wmain") != nullptr;
}

std::vector<std::string> splitFlags(const std::string& text)
{
  std::vector<std::string> out;
  std::string current;
  bool quoted = false;
  for (char c : text)
  {
    if (c == '"')
      quoted = !quoted;
    else if (c == ' ' && !quoted)
    {
      if (!current.empty())
        out.push_back(current);
      current.clear();
    }
    else
      current += c;
  }
  if (!current.empty())
    out.push_back(current);
  return out;
}
}

// (project.hpp's: a project's build calls them too)
static std::vector<std::filesystem::path> emittedAssemblyPieces(const std::string& exe)
{
  std::filesystem::path program = std::filesystem::absolute(exe);
  std::string prefix = program.filename().string() + ".emit-asm.s";
  std::vector<std::filesystem::path> pieces;
  std::error_code ec;
  for (std::filesystem::directory_iterator i(program.parent_path(), ec), end; !ec && i != end; i.increment(ec))
    if (i->path().filename().string().starts_with(prefix) && i->is_regular_file(ec))
      pieces.push_back(i->path());
  std::sort(pieces.begin(), pieces.end());
  return pieces;
}

void clearEmittedAssembly(const std::string& exe)
{
  std::error_code ec;
  for (const std::filesystem::path& piece : emittedAssemblyPieces(exe))
    std::filesystem::remove(piece, ec);
}

bool joinEmittedAssembly(const std::string& exe, const std::string& file, std::string& error)
{
  std::vector<std::filesystem::path> pieces = emittedAssemblyPieces(exe);
  std::error_code ec;
  std::erase(pieces, std::filesystem::absolute(file, ec)); // (a file so named is no piece of itself)
  if (std::filesystem::path directory = std::filesystem::absolute(file, ec).parent_path(); !directory.empty())
    std::filesystem::create_directories(directory, ec);
  FILE* out = host::openFile(file, "wb");
  if (!out)
  {
    error = "cannot write it";
    return false;
  }
  uintmax_t bytes = 0;
  size_t joined = 0;
  bool written = true;
  std::vector<char> buffer(1 << 20);
  for (const std::filesystem::path& piece : pieces)
  {
    FILE* in = host::openFile(piece, "rb");
    if (!in)
      continue;
    bool first = true;
    for (size_t n; (n = fread(buffer.data(), 1, buffer.size(), in)) > 0; bytes += n, first = false)
    {
      if (first) // (an empty piece has no line)
        written = fprintf(out, "%s# %s\n", joined++ ? "\n" : "", piece.filename().string().c_str()) > 0 && written;
      written = fwrite(buffer.data(), 1, n, out) == n && written;
    }
    fclose(in);
  }
  written = fclose(out) == 0 && written;
  for (const std::filesystem::path& piece : pieces)
    std::filesystem::remove(piece, ec);
  std::filesystem::remove(exe + ".emit-asm.rsp", ec); // (its link's arguments, when the link wrote them)
  // No piece, or none with a line: never an empty file taken for a program without code.
  if (!bytes || !written)
  {
    std::filesystem::remove(file, ec);
    error = bytes ? "not all of it could be written" : "the build left no assembly beside " + exe;
    return false;
  }
  printf("kpp: wrote %s, the assembly of %s (%zu module%s, %.1f MB)\n", file.c_str(), exe.c_str(), joined, joined == 1 ? "" : "s",
         double(bytes) / 1048576.0);
  fflush(stdout);
  return true;
}

const std::vector<std::string>& sanitizerRuntimeNames()
{
  static const std::vector<std::string> names = {"libclang_rt.asan_dynamic-x86_64.dll", "libc++.dll", "libunwind.dll",
                                                 "clang_rt.asan_dynamic-x86_64.dll", "libclang_rt.asan_osx_dynamic.dylib"};
  return names;
}

bool placeRuntimeFile(const std::filesystem::path& from, const std::filesystem::path& into, std::string& error)
{
  std::filesystem::path to = into / from.filename();
  std::error_code ec, there, size, time;
  if (std::filesystem::is_regular_file(to, there) && std::filesystem::file_size(to, size) == std::filesystem::file_size(from, size) && !size &&
      std::filesystem::last_write_time(to, time) == std::filesystem::last_write_time(from, time) && !time)
    return true;
  std::filesystem::create_directories(into, ec);
  std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
  if (ec)
  {
    error = "cannot copy " + from.string() + " to " + into.string() + ": " + ec.message();
    return false;
  }
  std::filesystem::last_write_time(to, std::filesystem::last_write_time(from, time), ec); // (the next build's comparison)
  return true;
}
