// The driver: profile guided optimization (docs/build.md, "Profile guided optimization"): a program that counts what it
// runs, with LLVM's counters and their runtime, and one optimized for such counts, which LLVM's llvm-profdata merges.
#include "Driver.hpp"

namespace driver
{
// The library that writes the counts as the program ends.
static std::filesystem::path profileRuntime(const Options& options)
{
  const Target& target = options.target;
  if (target.mac())
    return clangRuntime("darwin", std::string("libclang_rt.profile_") + (!target.ios ? "osx" : target.simulator ? "iossim" : "ios") + ".a");
  if (target.windows())
    return clangRuntime("windows", target.gnu ? "libclang_rt.profile-x86_64.a" : "clang_rt.profile-x86_64.lib");
  if (target.os == Target::Os::FreeBSD)
    return clangRuntime("freebsd", "libclang_rt.profile-x86_64.a");
  return linuxClangRuntime(options, "profile");
}

// llvm-profdata run, what it says in the file said: its exit code.
static int runProfileTool(const std::filesystem::path& tool, const std::vector<std::string>& arguments, const std::filesystem::path& said)
{
  host::Run how;
  how.appendTo = said;
  how.emptied = true;
  std::string why;
  int rc = host::run(tool.string(), arguments, how, why);
  if (!why.empty())
    fprintf(stderr, "%s\n", why.c_str());
  return rc;
}

// The profile clang reads: the file --profile-use names when it is one, else the counts of the program's runs, that file or
// the directory's .profraw files, merged into EXE.profdata. Empty when there is none, its error printed.
static std::filesystem::path mergedProfile(const Options& options)
{
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path given = fs::absolute(options.profileUse, ec);
  std::vector<std::string> counts;
  if (fs::is_directory(given, ec))
  {
    for (const fs::directory_entry& entry : fs::directory_iterator(given, ec))
      if (entry.path().extension() == ".profraw")
        counts.push_back(entry.path().string());
    std::sort(counts.begin(), counts.end());
  }
  else if (FILE* file = fs::is_regular_file(given, ec) ? host::openFile(given, "rb") : nullptr)
  {
    char start[8] = {};
    bool merged = fread(start, 1, sizeof start, file) == sizeof start && std::string_view(start, sizeof start) == "\377lprofi\201";
    fclose(file);
    if (merged)
      return given;
    counts.push_back(given.string());
  }
  if (counts.empty())
  {
    fprintf(stderr, "--profile-use %s: no counts there; a program built with --profile-generate DIR writes them into DIR as it ends (*.profraw)\n",
            options.profileUse.c_str());
    return {};
  }
  fs::path tool = llvmTool("llvm-profdata");
  if (tool.empty())
  {
    fprintf(stderr, "--profile-use %s: llvm-profdata, which merges the counts, is neither beside %s nor on PATH: kpp's release for Windows has "
                    "it, and so have LLVM's tools (apt install llvm-19, dnf install llvm, pkg install llvm)\n",
            options.profileUse.c_str(), clangPath().c_str());
    return {};
  }
  fs::path merged = fs::absolute(options.exe + ".profdata", ec), said = merged.string() + ".txt";
  std::vector<std::string> arguments = {"merge", "-sparse", "-o", merged.string()};
  arguments.insert(arguments.end(), counts.begin(), counts.end());
  if (int rc = runProfileTool(tool, arguments, said); rc != 0)
  {
    fprintf(stderr, "--profile-use %s: the counts were not merged (llvm-profdata's exit code %d)\n%s", options.profileUse.c_str(), rc,
            readWholeFile(said).c_str());
    return {};
  }
  fs::remove(said, ec);
  return merged;
}

bool profileOptions(Options& options)
{
  const bool counting = !options.profileGenerate.empty(), counted = !options.profileUse.empty();
  if ((!counting && !counted) || options.check || options.exe.empty())
    return true;
  if (counting && counted)
  {
    fprintf(stderr, "--profile-generate and --profile-use are two builds: a program that counts what it runs, and one optimized for the counts\n");
    return false;
  }
  if (const char* problem = !options.optimize              ? "goes with an optimized build (--release or --optimize)"
                            : counting && xcodeToolchain() ? "is LLVM's, which Apple's linker has no library for: leave out --toolchain xcode"
                                                           : nullptr)
  {
    fprintf(stderr, "--profile-%s %s\n", counting ? "generate" : "use", problem);
    return false;
  }
  std::error_code ec;
  std::string flags;
  if (counting)
  {
    std::filesystem::path runtime = profileRuntime(options);
    if (!std::filesystem::is_regular_file(runtime, ec))
    {
      fprintf(stderr,
              "--profile-generate for --target %s needs the library that writes the counts, which is neither at %s nor in its clang's "
              "resource directory: kpp's release for Windows has Windows' own; a clang with its compiler-rt has its platform's (Ubuntu's "
              "clang-19 with libclang-rt-19-dev, named by KPP_CLANG)\n",
              options.target.name.c_str(), runtime.string().c_str());
      return false;
    }
    flags = "-fprofile-generate=" + std::filesystem::absolute(options.profileGenerate, ec).generic_string();
    options.libs.push_back(flags);
    if (std::filesystem::path own = compilerPath().parent_path() / "lib" / "clang" / "19"; runtime.string().starts_with(own.string()))
      options.libs.push_back("-resource-dir=" + own.string());
    flags = "\"" + flags + "\"";
  }
  else
  {
    std::filesystem::path profile = mergedProfile(options);
    if (profile.empty())
      return false;
    options.profileUse = profile.string();
    std::string counts = readWholeFile(profile);
    options.profileKey = std::to_string(NameHash::hash(counts.data(), counts.size()));
    // (what changed since is said of a template's instances too, which LLVM leaves out by itself)
    flags = "\"-fprofile-use=" + profile.generic_string() + "\" -mllvm -no-pgo-warn-mismatch-comdat-weak=false";
  }
  // (what LLVM would inline before it counts is not the same in each toolchain and number of modules)
  flags += " -mllvm -disable-preinline";
  options.clangFlags += (options.clangFlags.empty() ? "" : " ") + flags;
  return true;
}

// The function a line of clang's says changed: "... (hash mismatch) NAME Hash = N up to N count discarded".
static std::string_view changedFunction(std::string_view line)
{
  constexpr std::string_view before = "(hash mismatch) ";
  size_t name = line.find(before), end = line.rfind(" Hash = ");
  return name == line.npos || end == line.npos || end < name ? std::string_view() : line.substr(name + before.size(), end - name - before.size());
}

std::string withoutProfileChanges(const std::string& messages)
{
  std::string others;
  for (size_t at = 0, end; at < messages.size(); at = end)
  {
    end = std::min(messages.find('\n', at), messages.size() - 1) + 1;
    std::string_view line = std::string_view(messages).substr(at, end - at);
    if (changedFunction(line).empty() && line.find(" generated.") == line.npos) // (and after them "2 warnings generated.")
      others += line;
  }
  return others;
}

namespace
{
  struct CountedFunction
  {
    uint64_t counts = 0;
    std::atomic<bool> defined = false;
  };
}

// The functions of a profile, from llvm-profdata's text of it: a function's name, its hash, the number of its counts and
// the counts, a line each, then what its indirect calls called, to an empty line; between them comments (#) and, first, the
// profile's kind (:ir).
static std::unordered_map<std::string, CountedFunction> countedFunctions(const std::string& text)
{
  std::unordered_map<std::string, CountedFunction> functions;
  CountedFunction* function = nullptr;
  uint64_t number = 0, counts = 0; // (of the function's numbers: its hash, how many counts it has, the counts)
  for (size_t at = 0, end; at < text.size(); at = end + 1)
  {
    end = std::min(text.find('\n', at), text.size());
    std::string_view line(text.data() + at, end - at);
    if (line.ends_with('\r'))
      line.remove_suffix(1);
    if (line.empty())
      function = nullptr;
    else if (line[0] == '#' || (!function && line[0] == ':'))
      continue;
    else if (!function)
    {
      size_t file = line.find(".ll;"); // (a module's own function: its file before its name)
      function = &functions[std::string(file == line.npos ? line : line.substr(file + 4))];
      number = 0;
    }
    else if (uint64_t value = strtoull(line.data(), nullptr, 10); ++number == 2)
      counts = value;
    else if (number > 2 && number <= counts + 2)
      function->counts += value;
  }
  return functions;
}

// Marks the functions a module's IR defines: `define ... @NAME(`, or @"NAME" with its quotes and backslashes as \22 and \5C.
static void markDefined(const std::string& ir, std::unordered_map<std::string, CountedFunction>& functions)
{
  std::string name;
  for (size_t at = ir.starts_with("define ") ? 0 : ir.find("\ndefine "); at != ir.npos; at = ir.find("\ndefine ", at + 1))
  {
    size_t start = ir.find('@', at) + 1;
    const bool quoted = ir[start] == '"';
    start += quoted;
    size_t end = std::min(ir.find(quoted ? '"' : '(', start), ir.size());
    name.clear();
    for (size_t i = start; i < end; ++i)
      if (ir[i] == '\\' && i + 2 < end)
      {
        name += char(strtoul(ir.substr(i + 1, 2).c_str(), nullptr, 16));
        i += 2;
      }
      else
        name += ir[i];
    if (auto function = functions.find(name); function != functions.end())
      function->second.defined = true;
  }
}

void reportProfile(const Options& options, const std::vector<ProfiledModule>& modules)
{
  std::set<std::string, std::less<>> changed; // (once each: a short function is in every module that calls it)
  for (const ProfiledModule& module : modules)
  {
    const std::string messages = readWholeFile(module.messages);
    for (size_t at = 0, end; at < messages.size(); at = end + 1)
    {
      end = std::min(messages.find('\n', at), messages.size());
      if (std::string_view name = changedFunction(std::string_view(messages).substr(at, end - at)); !name.empty())
        changed.emplace(name);
    }
  }
  const std::string text = options.exe + ".profdata.txt", said = text + ".log";
  std::filesystem::path tool = llvmTool("llvm-profdata");
  std::error_code ec;
  if (tool.empty() || runProfileTool(tool, {"merge", "-text", "-o", text, options.profileUse}, said) != 0)
  {
    if (!changed.empty())
      fprintf(stderr, "note: since the profile was made %zu function(s) changed; how many are gone and what share of its counts is not used takes "
                      "llvm-profdata, which is not there\n",
              changed.size());
    return;
  }
  std::unordered_map<std::string, CountedFunction> functions = countedFunctions(readWholeFile(text));
  std::filesystem::remove(text, ec);
  std::filesystem::remove(said, ec);
  parallelFor(modules.size(), options.threads, [&](size_t k) { markDefined(readWholeFile(modules[k].ir), functions); });
  size_t gone = 0;
  uint64_t all = 0, unused = 0;
  for (const auto& [name, function] : functions)
  {
    all += function.counts;
    if (function.defined && !changed.contains(name))
      continue;
    gone += !function.defined;
    unused += function.counts;
  }
  if (!changed.empty() || gone)
    fprintf(stderr, "note: since the profile was made %zu function(s) changed and %zu are gone: %.1f%% of its counts are not used\n", changed.size(), gone,
            100.0 * double(unused) / double(std::max(all, uint64_t(1))));
}
}
