// The driver: --sanitize thread for Windows, where ThreadSanitizer cannot intercept the C library's and the system's
// functions in the running process as it does on Linux: a sanitized module names the runtime's wrappers instead.
#include "Driver.hpp"

namespace driver
{
// compiler/tsan/heap.cpp: what gives and takes memory, in kpp code alone (a library's `free` is another wrapper).
static const std::vector<std::string_view> memoryFunctions = {
  "MapViewOfFile", "UnmapViewOfFile", "VirtualAlloc", "VirtualFree", "_aligned_free", "_aligned_malloc", "_aligned_realloc", "_strdup",
  "_wcsdup", "calloc", "free", "malloc", "realloc", "strdup",
};
// The other C functions whose uses become uses of the runtime's wrapper, wrapperPrefix before the name.
static const std::vector<std::string_view> wrappedFunctions = {
  // compiler/tsan/threads.cpp
  "CreateThread", "ResumeThread", "_beginthreadex",
  // compiler/tsan/thread_locals.cpp
  "__cxa_thread_atexit", "__tlregdtor",
  // compiler/tsan/addresses.cpp
  "GetProcAddress",
  // compiler/tsan/locks.cpp
  "AcquireSRWLockExclusive", "AcquireSRWLockShared", "ReleaseSRWLockExclusive", "ReleaseSRWLockShared", "SleepConditionVariableSRW",
  "TryAcquireSRWLockExclusive", "TryAcquireSRWLockShared",
  // compiler/tsan/waits.cpp
  "DeleteCriticalSection", "EnterCriticalSection", "GetQueuedCompletionStatus", "InitOnceExecuteOnce", "LeaveCriticalSection",
  "PostQueuedCompletionStatus", "PulseEvent", "QueueUserWorkItem", "ReleaseMutex", "ReleaseSemaphore", "SetEvent", "SignalObjectAndWait",
  "SleepConditionVariableCS", "TryEnterCriticalSection", "TrySubmitThreadpoolCallback", "WaitForMultipleObjects",
  "WaitForMultipleObjectsEx", "WaitForSingleObject", "WaitForSingleObjectEx",
};
static constexpr std::string_view wrapperPrefix = "kpp_tsan_";

static bool isWrapped(std::string_view name)
{
  for (const std::vector<std::string_view>* list : {&wrappedFunctions, &memoryFunctions})
    if (std::find(list->begin(), list->end(), name) != list->end())
      return true;
  // KPP_TEST_TSAN_WRAP=NAME,NAME (spec kpp/sanitize_thread_on_windows_calls_the_runtime): more, which a stand-in runtime wraps.
  const char* test = getenv("KPP_TEST_TSAN_WRAP");
  return test && ("," + std::string(test) + ",").find("," + std::string(name) + ",") != std::string::npos;
}

static size_t symbolEnd(std::string_view text, size_t at)
{
  while (at < text.size() && (isalnum((unsigned char)text[at]) || text[at] == '_' || text[at] == '.' || text[at] == '$' || text[at] == '-'))
    ++at;
  return at;
}

std::unordered_set<std::string> ownWrappedFunctions(const std::vector<std::unique_ptr<ParsedFile>>& parsed, const SymbolTable& symbols)
{
  std::unordered_set<std::string> own;
  auto collect = [&](auto& self, Span<Decl*> decls) -> void
  {
    for (const Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
        self(self, static_cast<const NamespaceDecl*>(d)->decls);
      else if (d->kind == NodeKind::FunctionDecl && (d->flags & DF_ExternC) && !(d->when && d->whenKnown == 0))
        if (auto* f = static_cast<const FunctionDecl*>(d); f->body && !f->name.empty() && f->name.last().symbol != UINT32_MAX)
          if (std::string_view name = symbols.name(f->name.last().symbol); isWrapped(name))
            own.emplace(name);
  };
  for (const std::unique_ptr<ParsedFile>& file : parsed)
    if (file && !file->isImported)
      collect(collect, file->decls);
  return own;
}

void nameSanitizerWrappers(std::string& text, const std::unordered_set<std::string>& own)
{
  // Only what the module declares: LLVM takes no declaration beside a definition.
  std::unordered_set<std::string_view> declared;
  for (size_t at = text.starts_with("declare ") ? 0 : text.find("\ndeclare "); at != std::string::npos; at = text.find("\ndeclare ", at + 1))
  {
    size_t name = text.find('@', at) + 1;
    if (name == 0)
      break;
    std::string_view symbol = std::string_view(text).substr(name, symbolEnd(text, name) - name);
    if (isWrapped(symbol) && !own.count(std::string(symbol)))
      declared.insert(symbol);
  }
  if (declared.empty())
    return;
  std::string out;
  out.reserve(text.size() + text.size() / 16);
  size_t from = 0, line = 0;
  bool quoted = false; // (a string's bytes or a quoted name; LLVM writes a `"` inside one as `\22`)
  for (size_t i = 0; i < text.size(); ++i)
  {
    if (text[i] == '\n')
      quoted = false, line = i + 1;
    else if (text[i] == '"')
      quoted = !quoted;
    if (text[i] != '@' || quoted)
      continue;
    size_t end = symbolEnd(text, i + 1);
    if (!declared.count(std::string_view(text).substr(i + 1, end - i - 1)))
      continue;
    // A dllimport declaration's uses go through __imp_NAME, which only a DLL's import library has; the runtime is linked in.
    static constexpr std::string_view import = "dllimport ";
    if (text.compare(line, 8, "declare ") == 0)
      if (size_t at = text.find(import, line); at < i)
      {
        out.append(text, from, at - from);
        from = at + import.size();
      }
    out.append(text, from, i + 1 - from);
    out += wrapperPrefix;
    from = i + 1;
    i = end - 1;
  }
  out.append(text, from, std::string::npos);
  text = std::move(out);
}

static bool isRenamed(const Options& options, const std::string& library)
{
  if (!options.sanitizeThread || !options.target.windows() || library.empty() || library[0] == '-')
    return false;
  const std::filesystem::path runtime = windowsThreadRuntime(options), path = library;
  const std::string extension = path.extension().string();
  if (runtime.empty() || path == runtime || (extension != ".lib" && extension != ".a" && extension != ".o" && extension != ".obj"))
    return false;
  // (an import library's sections; one that is not there yet is the project's, built from its sources)
  return readWholeFile(path).find(".idata$") == std::string::npos;
}

std::string linkedLibrary(const Options& options, const std::string& library)
{
  if (!isRenamed(options, library))
    return library;
  const size_t index = size_t(std::find(options.libs.begin(), options.libs.end(), library) - options.libs.begin());
  return options.exe + ".tsan" + std::to_string(index) + "." + std::filesystem::path(library).filename().string();
}

std::string libraryCopiesCommand(const Options& options)
{
  // Each library's arguments are a file of their own, which llvm-objcopy reads as UTF-8, and one loop runs them all: cmd takes
  // no line that names every library of a large program, and reads a script in the console's code page.
  std::vector<std::pair<std::string, std::string>> files; // (path, text)
  std::string tool, numbers;
  for (size_t i = 0; i < options.libs.size(); ++i)
  {
    const std::string& library = options.libs[i];
    if (!isRenamed(options, library) || std::find(options.libs.begin(), options.libs.begin() + i, library) != options.libs.begin() + i)
      continue;
    if (tool.empty() && (tool = llvmTool("llvm-objcopy").string()).empty())
    {
      fprintf(stderr, "error: --sanitize thread for Windows links copies of the program's C libraries, made by llvm-objcopy, which is neither "
                      "beside %s nor on PATH\n", clangPath().c_str());
      codegenExit = 1;
      return "";
    }
    // (without debug information, whose PDB the linker would look for beside the copy)
    const bool isVisualCpp = std::filesystem::path(library).filename() == "libcpmt.lib";
    std::string arguments;
    for (const std::string& argument : {"--redefine-syms=" + options.exe + ".tsan.names", library, linkedLibrary(options, library)})
    {
      const std::u8string text = std::filesystem::path(argument).u8string();
      arguments.append("\"").append(text.begin(), text.end()).append("\"\n");
    }
    files.emplace_back(options.exe + ".tsan" + std::to_string(i) + ".rsp", (isVisualCpp ? "--strip-debug\n" : "") + arguments);
    numbers += (numbers.empty() ? "" : " ") + std::to_string(i);
  }
  if (tool.empty())
    return "";
  std::string names;
  auto rename = [&](std::string_view name, std::string_view wrapper)
  {
    if (options.ownWrapped.count(std::string(name)))
      return;
    for (std::string_view prefix : {"", "__imp_"})
      names.append(prefix).append(name).append(" ").append(prefix).append(wrapperPrefix).append(wrapper).append("\n");
  };
  for (std::string_view name : wrappedFunctions)
    rename(name, name);
  for (std::string_view name : {"_aligned_free", "free", "realloc"})
    rename(name, std::string(name) + "OfC");
  files.emplace_back(options.exe + ".tsan.names", names);
  for (const auto& [path, text] : files)
  {
    FILE* out = host::openFile(path, "wb");
    const bool written = out && fwrite(text.data(), 1, text.size(), out) == text.size();
    if (!out || fclose(out) != 0 || !written)
    {
      fprintf(stderr, "error: cannot write %s\n", path.c_str());
      codegenExit = 1;
      return "";
    }
  }
  // (cmd's variable is `?`, which no path has)
  if (hostTarget().windows())
    return "(for %? in (" + numbers + ") do @\"" + tool + "\" \"@" + options.exe + ".tsan%?.rsp\" || exit 1) && ";
  return "for i in " + numbers + "; do \"" + tool + "\" \"@" + options.exe + ".tsan$i.rsp\" || exit 1; done && ";
}

// Visual C++'s static C++ library, found where clang's link looks for it: it leaves that to LIB where that is set.
static std::string visualCppLibrary(const Options& options)
{
  std::string said;
  if (FILE* pipe = host::openPipe("\"" + clangPath() + "\"" + targetFlags(options) + " -### -Wl,kpp 2>&1", "r"))
  {
    char chunk[4096];
    while (size_t n = fread(chunk, 1, sizeof chunk, pipe))
      said.append(chunk, n);
    host::closePipe(pipe);
  }
  std::vector<std::string> folders;
  static constexpr std::string_view option = "\"-libpath:";
  for (size_t at = said.find(option); at != std::string::npos; at = said.find(option, at))
  {
    std::string& folder = folders.emplace_back();
    for (at += option.size(); at < said.size() && said[at] != '"'; ++at)
      folder += said[at] == '\\' && at + 1 < said.size() ? said[++at] : said[at];
  }
  if (const char* list = getenv("LIB"))
    for (std::string_view rest = list; !rest.empty(); rest.remove_prefix(std::min(rest.find(';'), rest.size() - 1) + 1))
      folders.emplace_back(rest.substr(0, rest.find(';')));
  std::error_code ec;
  for (const std::string& folder : folders)
    if (std::filesystem::path file = std::filesystem::path(folder) / "libcpmt.lib"; !folder.empty() && std::filesystem::is_regular_file(file, ec))
      return file.string();
  return "";
}

void nameCppLibrary(Options& options)
{
  if (options.target.gnu)
  {
    for (std::string& library : options.libs)
      if (library == "-l:libc++.a")
        if (std::filesystem::path file = std::filesystem::path(clangPath()).parent_path().parent_path() / "x86_64-w64-mingw32" / "lib" / "libc++.a";
            std::filesystem::is_regular_file(file))
          library = file.string();
    return;
  }
  // The runtime's operator delete (compiler/tsan/delete.cpp) or a library's own, asked for before anything else: link.exe looks
  // for what the C library's other forms of it name in the C library first.
  for (const char* symbol : {"??3@YAXPEAX@Z", "??3@YAXPEAXW4align_val_t@std@@@Z"})
    options.keepSymbols.push_back(symbol);
  // An object names it for the linker, which takes a function from the first library that has it: the copy.
  // (one that is not there yet may name it)
  auto usesIt = [&](const std::string& library)
  {
    if (!isRenamed(options, library))
      return false;
    const std::string content = readWholeFile(library);
    return content.empty() || content.find("libcpmt.lib") != std::string::npos || content.find("\"libcpmt\"") != std::string::npos;
  };
  if (std::any_of(options.libs.begin(), options.libs.end(), usesIt))
    if (std::string file = visualCppLibrary(options); !file.empty())
      options.libs.push_back(file);
}

// The name at `at` (after its `%`, or a block's label): `"..."` with its quotes, or a plain one.
static std::string_view localName(std::string_view text, size_t at)
{
  if (at < text.size() && text[at] == '"')
    return text.substr(at, text.find('"', at + 1) + 1 - at);
  return text.substr(at, symbolEnd(text, at) - at);
}

static std::string_view nameAfter(std::string_view line, std::string_view word)
{
  size_t at = line.find(word);
  return at == std::string_view::npos ? std::string_view() : localName(line, at + word.size());
}

static bool hasFunclets(std::string_view text)
{
  return text.find(" = cleanuppad within ") != std::string_view::npos || text.find(" = catchpad within ") != std::string_view::npos;
}

struct FunctionBlock
{
  std::string_view label;
  std::vector<std::string_view> successors;
  std::string_view token;       // a cleanuppad's or catchpad's own
  bool isPad = false;           // (a catchswitch too)
  std::string_view leavesCatch; // a catchret's catchpad
  std::vector<size_t> calls;    // where the bundles of its bare calls go
  std::vector<size_t> funclets; // the blocks of the pads it runs in, 0 (the entry) for the function's own code
};

// Where a line's bundle goes when it is a call of ThreadSanitizer's runtime without one: after the arguments and the
// attributes, before the metadata.
static size_t bareSanitizerCall(std::string_view line)
{
  bool quoted = false;
  for (size_t i = 0; i < line.size(); ++i)
  {
    if (line[i] == '"')
      quoted = !quoted;
    if (quoted || line.compare(i, 8, "@__tsan_") != 0)
      continue;
    size_t at = symbolEnd(line, i + 1);
    if (at >= line.size() || line[at] != '(')
      continue;
    for (size_t depth = 0; at < line.size(); ++at)
    {
      if (line[at] == '"')
        quoted = !quoted;
      else if (!quoted && line[at] == '(')
        ++depth;
      else if (!quoted && line[at] == ')' && --depth == 0)
        break;
    }
    ++at;
    while (at + 1 < line.size() && line[at] == ' ' && line[at + 1] == '#')
      at = symbolEnd(line, at + 2);
    return line.substr(std::min(at, line.size())).starts_with(" [") ? std::string_view::npos : at;
  }
  return std::string_view::npos;
}

// A function's `define` line, for an error. (clang's file has CRLF)
static std::string defineLine(std::string_view function)
{
  return std::string(function.substr(0, function.find_first_of("\r\n")));
}

// The bundles of one function's calls, written into out with the function's text.
static bool addFuncletBundles(std::string_view function, std::string& out, std::string& error)
{
  std::vector<FunctionBlock> blocks(1);
  std::unordered_map<std::string_view, std::string_view> parents; // a catchswitch's token to the pad it is in, a catchpad's to its catchswitch
  bool labelled = false; // the entry has its label, or none and its first instruction
  for (size_t begin = function.find('\n') + 1, end; begin < function.size(); begin = end + 1)
  {
    end = std::min(function.find('\n', begin), function.size());
    std::string_view line = function.substr(begin, end - begin);
    if (line.empty() || line[0] == '}' || line[0] == ';' || line[0] == '\r')
      continue;
    if (line[0] != ' ' && line[0] != '\t')
    {
      if (labelled)
        blocks.emplace_back();
      labelled = true;
      blocks.back().label = localName(line, 0);
      continue;
    }
    labelled = true;
    FunctionBlock& block = blocks.back();
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i)
      if (!quoted && line.compare(i, 7, "label %") == 0)
      {
        std::string_view name = localName(line, i + 7);
        block.successors.push_back(name);
        i += 6 + name.size();
      }
      else if (line[i] == '"')
        quoted = !quoted;
    size_t name = line.find('%');
    for (std::string_view pad : {" = cleanuppad within ", " = catchpad within ", " = catchswitch within "})
      if (name != std::string_view::npos)
        if (std::string_view token = localName(line, name + 1); line.compare(name + 1 + token.size(), pad.size(), pad) == 0)
        {
          block.isPad = true;
          if (pad != " = catchswitch within ")
            block.token = token;
          if (line.compare(name + 1 + token.size() + pad.size(), 1, "%") == 0)
            parents[token] = localName(line, name + 1 + token.size() + pad.size() + 1);
        }
    if (line.starts_with("  catchret from %"))
      block.leavesCatch = nameAfter(line, "catchret from %");
    if (size_t at = bareSanitizerCall(line); at != std::string_view::npos)
      block.calls.push_back(begin + at);
  }

  std::unordered_map<std::string_view, size_t> byLabel, byToken;
  for (size_t i = 0; i < blocks.size(); ++i)
  {
    byLabel[blocks[i].label] = i;
    if (!blocks[i].token.empty())
      byToken[blocks[i].token] = i;
  }
  // As LLVM colours them (colorEHFunclets): a pad begins its own funclet, any other block is in its predecessors', and a
  // catchret goes back to the one its catchswitch is in.
  std::vector<std::pair<size_t, size_t>> reached{{0, 0}};
  while (!reached.empty())
  {
    auto [index, funclet] = reached.back();
    reached.pop_back();
    FunctionBlock& block = blocks[index];
    if (block.isPad)
      funclet = index;
    if (std::find(block.funclets.begin(), block.funclets.end(), funclet) != block.funclets.end())
      continue;
    block.funclets.push_back(funclet);
    if (!block.leavesCatch.empty())
    {
      auto outer = parents.find(parents[block.leavesCatch]);
      funclet = outer == parents.end() ? 0 : byToken[outer->second];
    }
    for (std::string_view successor : block.successors)
    {
      auto target = byLabel.find(successor);
      if (target == byLabel.end())
      {
        error = "ThreadSanitizer: no block " + std::string(successor) + " in the instrumented " + defineLine(function);
        return false;
      }
      reached.push_back({target->second, funclet});
    }
  }

  size_t from = 0;
  for (const FunctionBlock& block : blocks)
  {
    if (block.calls.empty() || block.funclets.empty() || (block.funclets.size() == 1 && block.funclets[0] == 0))
      continue;
    if (block.funclets.size() > 1)
    {
      // (LLVM would copy the block for each, which one bundle cannot say)
      error = "ThreadSanitizer: a block with memory accesses is shared by a handler or cleanup and other code: " + defineLine(function) +
              "; build without --sanitize thread, and report this as a bug of kpp";
      return false;
    }
    for (size_t at : block.calls)
    {
      out.append(function, from, at - from);
      out.append(" [ \"funclet\"(token %").append(blocks[block.funclets[0]].token).append(") ]");
      from = at;
    }
  }
  out.append(function, from, std::string_view::npos);
  return true;
}

// The first step's optimizer, using a profile, notes how often functions call each other in a module flag; the second step's
// writes its own, and LLVM takes no module with two.
static void dropCallGraphProfile(std::string& text)
{
  const size_t named = text.find("!\"CG Profile\"");
  size_t flags = text.find("\n!llvm.module.flags = !{");
  if (named == std::string::npos || flags == std::string::npos)
    return;
  const size_t line = text.rfind('\n', named) + 1;
  const std::string node = text.substr(line, text.find(' ', line) - line); // `!34`
  flags = text.find('{', flags) + 1;
  const size_t end = text.find('}', flags);
  std::string kept;
  for (size_t at = flags, next; at < end; at = next + 2)
  {
    next = std::min(text.find(", ", at), end);
    if (text.compare(at, next - at, node) != 0)
      kept.append(kept.empty() ? "" : ", ").append(text, at, next - at);
  }
  text.replace(flags, end - flags, kept);
}

bool instrumentFunclets(const std::string& compile, const std::string& text, std::string& source, std::string& clangFlags, std::string& said, std::string& error)
{
  said.clear();
  const size_t flags = clangFlags.find(windowsThreadFlags);
  if (flags == std::string::npos || !hasFunclets(text))
    return true;
  const std::string path = source + ".tsan.ll", messages = source + ".tsan.txt";
  const int exitCode = host::shell(compile + " " + clangFlags + " -S -emit-llvm \"" + source + "\" -o \"" + path + "\" 2> \"" + messages + "\"");
  said = readWholeFile(messages);
  std::error_code removed;
  std::filesystem::remove(messages, removed);
  if (exitCode != 0)
  {
    error = said.empty() ? "clang did not instrument the module" : said;
    return false;
  }
  const std::string instrumented = readWholeFile(path);
  std::string out;
  out.reserve(instrumented.size() + instrumented.size() / 16);
  size_t from = 0;
  for (size_t at = instrumented.find("\ndefine "); at != std::string::npos; at = instrumented.find("\ndefine ", from))
  {
    size_t end = instrumented.find("\n}", at + 1);
    if (end == std::string::npos)
      break;
    const std::string_view function = std::string_view(instrumented).substr(at + 1, end + 1 - at - 1);
    out.append(instrumented, from, at + 1 - from);
    if (!hasFunclets(function))
      out += function;
    else if (!addFuncletBundles(function, out, error))
      return false;
    from = end + 1;
  }
  out.append(instrumented, from, std::string::npos);
  dropCallGraphProfile(out);
  FILE* file = host::openFile(path, "wb");
  const bool written = file && fwrite(out.data(), 1, out.size(), file) == out.size();
  if (!file || fclose(file) != 0 || !written)
  {
    error = "cannot write " + path;
    return false;
  }
  source = path;
  // (and what follows it, profileOptions' flags: the first step put the counting in, or used the counts. Another time would
  // count twice, or take the instrumented functions for changed ones)
  clangFlags.erase(flags);
  return true;
}
}
