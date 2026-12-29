// The driver: codegen's modules compiled (clang or the back end in kpp, the shared object cache)
// and linked: runCodegen; its declarations in ModuleCompile.hpp (Driver.hpp). A translation unit of
// its own since 2026-11-05 (main.cpp split, stage 2), moved without a change.
#include "Driver.hpp"
#include "NameHash.hpp"
#include "elfinplace.hpp"
#include "elfplaces.hpp"
#include <filesystem>

namespace driver
{
// text with every function definition given unwind information (LLVM's `uwtable` after its
// parameters, where a definition's function attributes go), as clang gives every function on x86-64.
// Without it an optimized build's back end leaves a function the optimizer proves cannot throw
// without its unwind information (Windows x64's .pdata, an ELF's .eh_frame), so a crash in it is
// walked as a leaf's: on Windows the walk ended there, and the process died with no crash report, its
// unhandled-exception filter never reached (E's finding, 2026-11-07). For a module clang compiles (an
// unoptimized build in kpp keeps every function's tables, none proven unable to throw).
// text without its COMDATs, for Mach-O (macOS), which has none: LLVM refuses a module that names one
// there. A shared definition stays linkonce_odr or weak_odr, which the Mach-O linker coalesces by name
// (design.md, "Targets and hosts", the COMDAT row). Each `$NAME = comdat any` line goes, and in a
// definition's or a global's line `comdat` and `comdat($NAME)` outside quotes, with the space or comma
// before it.
std::string withoutComdats(const std::string& text)
{
  std::string out;
  out.reserve(text.size());
  size_t from = 0;
  while (from < text.size())
  {
    size_t end = text.find('\n', from);
    end = end == std::string::npos ? text.size() : end + 1;
    std::string_view line(text.data() + from, end - from);
    from = end;
    std::string_view bare = line.substr(0, line.find_last_not_of("\r\n") + 1);
    if (bare.starts_with("$") && bare.ends_with(" = comdat any"))
      continue;
    if (!bare.starts_with("define ") && !bare.starts_with("@"))
    {
      out += line;
      continue;
    }
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i)
    {
      char c = line[i];
      if (c == '"')
        quoted = !quoted;
      if (!quoted && line.compare(i, 7, " comdat") == 0 && (i + 7 == line.size() || !(isalnum((unsigned char)line[i + 7]) || line[i + 7] == '_' || line[i + 7] == '.')))
      {
        size_t next = i + 7;
        if (next < line.size() && line[next] == '(') // comdat($NAME): to its parenthesis, a quoted name's included
        {
          bool inner = false;
          for (; next < line.size() && (inner || line[next] != ')'); ++next)
            if (line[next] == '"')
              inner = !inner;
          ++next;
        }
        if (!out.empty() && out.back() == ',')
          out.pop_back(); // (`, comdat`)
        i = next - 1;
        continue;
      }
      out += c;
    }
  }
  return out;
}

void withUnwindTables(std::string& text, std::string_view attributes);

namespace objectcache
{
  std::string stamp(const std::filesystem::path& file);
}

// Whether --clang-flags hold a flag for the processor (`-march=x86-64-v3`, `-mavx2`, `-mtune=native`): any `-m` but clang's
// `-mllvm OPTION`. (Not for --via-cpp: clang's own functions, compiled from C++ with these flags, say it.)
static bool namesProcessor(const Options& options)
{
  if (options.viaCpp)
    return false;
  const std::vector<std::string> flags = splitFlags(options.clangFlags);
  return std::any_of(flags.begin(), flags.end(), [](const std::string& flag) { return flag.starts_with("-m") && flag != "-mllvm"; });
}

// The attributes that clang gives a function under --clang-flags to say its processor, its instruction sets and its tuning:
// asked of clang, once. An object is clang's compile of a module with these flags, but the link of an optimized build of
// several modules (ThinLTO, --lto full) generates its code from what the functions say. Until 2026-12-29 kpp's said nothing, so
// there the flags were dropped, silently.
static const std::string& namedProcessor(const Options& options)
{
  static std::mutex mutex;
  static std::map<std::string, std::string> answers; // (by the question: a compile server asks once)
  const std::string question = "\"" + clangPath() + "\"" + targetFlags(options) + " " + options.clangFlags + " -O2 -S -emit-llvm -w -x c";
  std::lock_guard lock(mutex);
  auto [answer, asked] = answers.try_emplace(question);
  if (!asked)
    return answer->second;
  // (clang's stamp in the text: another clang of the same path answers for itself)
  const std::string source = "/* " + objectcache::stamp(clangPath()) + " */\nvoid kpp_processor(void) {}\n";
  const std::string file = madeOnce("kpp_processor", ".ll", source, options, [&](const std::string& in, const std::string& out)
  {
    return question + " \"" + in + "\" -o \"" + out + "\"";
  });
  std::string text;
  if (!file.empty())
    text = readWholeFile(file);
  for (const char* name : {"\"target-cpu\"=\"", "\"target-features\"=\"", "\"tune-cpu\"=\""})
    if (size_t at = text.find(name); at != std::string::npos)
      if (size_t end = text.find('"', at + strlen(name)); end != std::string::npos)
        answer->second += " " + text.substr(at, end + 1 - at);
  return answer->second;
}

// The processor that a function of an optimized build is compiled for, which the function says itself, as clang's own do: the
// link generates its code (ThinLTO, --lto full), and clang's driver names no processor to lld-link, ld64.lld and Apple's
// linker (to lld's ELF and MinGW drivers it does, -plugin-opt=mcpu=). LLVM tunes x86-64 code of no named processor for an
// i586, and compiles arm64 code for the first ARMv8.0. Until 2026-12-28 a release build for Windows copied 64 bytes in eight
// moves of 8, not four of 16, and one for Apple Silicon made an atomic addition a loop, not one instruction. The processors
// are the oldest that these programs run on: any x86-64 one, tuned as clang tunes for it, and those of Apple's oldest
// machines, clang's defaults. A processor that --clang-flags name takes their place (namedProcessor).
static std::string processorAttributes(const Options& options)
{
  const Target& target = options.target;
  if (namesProcessor(options))
    return namedProcessor(options);
  if (!options.optimize || !(target.msvc() || target.mac()))
    return "";
  if (!target.arm64())
    return " \"target-cpu\"=\"x86-64\" \"tune-cpu\"=\"generic\"";
  return target.ios && !target.simulator ? " \"target-cpu\"=\"apple-a7\"" : " \"target-cpu\"=\"apple-m1\"";
}

// A module's text as its target takes it, changed in place: every function with unwind tables (and the sanitizer's
// attribute, without which clang's instrumentation leaves a function out: --sanitize), and no COMDAT
// on Mach-O. On macOS the tables are compact unwind's, as clang makes them there: synchronous
// (`uwtable(sync)`, a call's place alone, which an exception needs) and every function that calls keeping its
// frame record (x29: `-mframe-pointer=non-leaf` on arm64, `all` on x86-64, Apple's ABI), so that a frame, its
// personality and LSDA are compact unwind's encoding. Asynchronous tables describe the epilogues too, which
// compact unwind cannot, and without a frame record an optimized frame is none it can: that unwind information
// was DWARF's, an FDE, which ld64.lld dropped from a ThinLTO build's objects, main's among them, whose handlers no
// exception then reached ("unhandled exception", thread O's macOS release runs, 2026-11-13).
// The attributes forTarget gives every function definition, after its parameter list.
static std::string targetAttributes(const Options& options)
{
  bool mac = options.target.mac();
  std::string attributes = mac ? " uwtable(sync)" : " uwtable";
  attributes += options.sanitizeAddress ? " sanitize_address" : options.sanitizeThread ? " sanitize_thread" : "";
  if (mac)
    attributes += options.target.arm64() ? " \"frame-pointer\"=\"non-leaf\"" : " \"frame-pointer\"=\"all\"";
  return attributes + processorAttributes(options);
}

// --sanitize-callbacks in an optimized build: LLVM's pass declares, beside each function it calls, that function's
// `exp_` variant (its experiments', which no option kpp gives turns on) and calls none. A declaration nothing uses is
// still an undefined symbol of a module that is bitcode, which lld-link and ld64.lld ask the program for. So each
// module defines them, weak: a program's own take their place, and one that were called stops the program there,
// never an access its checker did not see. A name the module has already (a declaration of the program's) is left.
static std::string sanitizeCallbackVariants(const std::string& text, const Options& options)
{
  std::string out;
  for (const char* access : {"load", "store"})
    for (const char* size : {"1", "2", "4", "8", "16", "N"})
    {
      std::string name = "@" + options.sanitizeCallbacks + "exp_" + access + size + "(";
      if (text.find(name) == std::string::npos)
        out += "define weak void " + name + (size[0] == 'N' ? "i64, i64, i32" : "i64, i32") + ") {\n  call void @llvm.trap()\n  unreachable\n}\n";
    }
  if (!out.empty() && text.find("declare void @llvm.trap()") == std::string::npos)
    out += "declare void @llvm.trap()\n";
  return out;
}

// The functions that have instruction sets of their own (a "target-features" that code generation wrote) with those of the
// processor that --clang-flags name before them. forTarget has just put the processor's attributes into every definition, and of
// two "target-features" LLVM takes the last.
static void joinFeatures(std::string& text, std::string_view attributes)
{
  constexpr std::string_view name = "\"target-features\"=\"";
  size_t begin = attributes.find(name);
  if (begin == std::string_view::npos)
    return;
  begin += name.size();
  const std::string_view features = attributes.substr(begin, attributes.find('"', begin) - begin);
  std::string out;
  size_t from = 0;
  for (size_t last = text.find(name), at; last != std::string::npos; last = at)
  {
    at = text.find(name, last + name.size());
    if (at == std::string::npos || text.find('\n', last) < at)
      continue; // (the definition has the processor's alone)
    out.append(text, from, at + name.size() - from);
    out.append(features).append(",");
    from = at + name.size();
  }
  if (from != 0)
    text = out.append(text, from);
}

void forTarget(std::string& text, const Options& options)
{
  bool mac = options.target.mac();
  // (not --via-cpp's text: C++ has no weak definition that a C library's would replace, its `inline` one is a second)
  if (options.optimize && !options.sanitizeCallbacks.empty() && !options.viaCpp)
    text += sanitizeCallbackVariants(text, options);
  const std::string attributes = targetAttributes(options);
  withUnwindTables(text, attributes);
  if (namesProcessor(options))
    joinFeatures(text, attributes);
  if (mac)
    text = withoutComdats(text);
  if (options.sanitizeThread) // (the vtable pointer accesses' TBAA tag, codegen::vptrAccess)
    text += vptrAccessMetadata;
}

// The text of a module handed over as pieces, as its target takes it: what the back end reads where kir's module of the
// pieces is not compiled (backend.cpp's fallbacks) and the report's file of a module it rejects.
static std::string wholeTextOf(const ModulePieces& pieces, const Options& options)
{
  std::string text = pieces.text();
  forTarget(text, options);
  return text;
}

// The attributes go in where each definition's parameter list closes: the text grows by them once, and its parts move
// back from its end inside the block it has, which a module's text reserves past its definitions for its debug
// metadata (codegen::debugMetadataRoom). A text with no room is copied, as every text was until 2026-12-07: a second
// copy of each module, the game's Linux debug build's 1.37 GB copied and as much memory touched anew (driver::forTarget
// took 15% of its page faults, at the end of codegen, on two of four threads).
void withUnwindTables(std::string& text, std::string_view attributes)
{
  std::vector<size_t> places;
  for (size_t at = text.starts_with("define ") ? 0 : text.find("\ndefine "); at != std::string::npos; at = text.find("\ndefine ", at + 1))
  {
    size_t name = text.find('@', at + 1);
    if (name == std::string::npos)
      break;
    size_t open = text[name + 1] == '"' ? text.find('"', name + 2) : name; // (a quoted name's `\22` is no quote)
    open = open == std::string::npos ? open : text.find('(', open);
    size_t close = std::string::npos;
    for (size_t i = open, depth = 0; i != std::string::npos && i < text.size() && text[i] != '\n'; ++i)
      if (text[i] == '(')
        ++depth;
      else if (text[i] == ')' && --depth == 0)
      {
        close = i;
        break;
      }
    if (close != std::string::npos) // (else no definition kpp writes)
      places.push_back(close + 1);
  }
  if (places.empty())
    return;
  size_t end = text.size(), grown = end + places.size() * attributes.size();
  if (grown > text.capacity())
  {
    std::string out;
    out.reserve(grown);
    size_t from = 0;
    for (size_t place : places)
    {
      out.append(text, from, place - from);
      out += attributes;
      from = place;
    }
    out.append(text, from, std::string::npos);
    text = std::move(out);
    return;
  }
  text.resize(grown);
  char* data = text.data();
  for (size_t i = places.size(), to = grown; i-- > 0;)
  {
    to -= end - places[i];
    memmove(data + to, data + places[i], end - places[i]);
    to -= attributes.size();
    memcpy(data + to, attributes.data(), attributes.size());
    end = places[i];
  }
}

size_t reportCheckerErrors(GlobalScope& global, bool laidOut, size_t instancesChecked, std::unordered_set<std::string>* said, const std::vector<std::string>& codegenErrors)
{
  for (const std::string& w : global.checkerWarnings())
    fprintf(stderr, "%s\n", global.withAliasNames(w).c_str()); // (no error: the build goes on)
  size_t errors = 0;
  for (const std::string& e : global.checkerErrors(instancesChecked, codegenErrors))
  {
    fprintf(stderr, "%s\n", global.withAliasNames(e).c_str()); // (`EntityID`, not `ID<EntityPrototype>`: design.md 8.3)
    codegenExit = 1;
    ++errors;
    if (said)
      said->insert(e);
  }
  if (size_t waiting = global.layoutStaticAsserts().size())
    report(laidOut ? "static_assert: %zu on a class's size or alignment, checked with codegen's layouts\n"
                   : "static_assert: %zu on a class's size or alignment, left to the code generator's layout\n",
           waiting);
  if (size_t unused = global.unusedFailedAsserts())
    report("static_assert: %zu failed in template instances' functions never emitted (unused, so not errors, as in C++)\n", unused);
  return errors;
}

void reportPassWarnings(const Options& options)
{
  if (options.zeroNullWarnings)
    for (const std::string& w : takeZeroNullWarnings())
      fprintf(stderr, "%s\n", w.c_str());
  if (options.thisWarnings)
    for (const std::string& w : takeThisWarnings())
      fprintf(stderr, "%s\n", w.c_str());
  if (options.thisReferenceWarnings)
    for (const std::string& w : takeThisReferenceWarnings())
      fprintf(stderr, "%s\n", w.c_str());
  if (options.plainEnumWarnings)
    for (const std::string& w : takePlainEnumWarnings())
      fprintf(stderr, "%s\n", w.c_str());
  if (charSignWarningsOn())
    for (const std::string& w : takeCharSignWarnings())
      fprintf(stderr, "%s\n", w.c_str());
}

void reportReturnCopyWarnings(Build& build)
{
  if (!build.options.returnCopyWarnings || !build.global)
    return;
  std::vector<ParsedFile*> files;
  for (const std::unique_ptr<ParsedFile>& p : build.parsed)
    files.push_back(p.get());
  for (const std::string& w : build.global->returnCopyWarnings(files))
    fprintf(stderr, "%s\n", w.c_str());
}

void reportAccessWarnings(Build& build)
{
  if (!build.options.accessWarnings)
    return;
  std::vector<ParsedFile*> files;
  for (const std::unique_ptr<ParsedFile>& p : build.parsed)
    files.push_back(p.get());
  std::string summary;
  for (const std::string& w : build.global->accessReport(files, summary))
    fprintf(stderr, "%s\n", w.c_str());
  report("%s\n", summary.c_str());
}

  // KPP_OBJECT_CACHE=DIR: module objects shared by every output directory, keyed by the SHA-256 of all
  // an object is made from: the module's text and number, the optimisation level, the compile flags and
  // the compiler (clang's path, size and time, or this kpp's for LLVM's back end in process). The spec
  // suite's snippets share their standard library's modules (run_spec.py sets it): of 38 snippets'
  // module texts (--modules 4), modules 0 to 2 were the same in all and the instance pieces in about
  // half, 74% of the text; its debug run took 97 s with a cache it began empty, 143-149 s without. A
  // writer renames a file of its own into place, so a reader never sees half an object, and several
  // builds may share one directory at once. A hit is written as a new file, with a new time: link.exe's
  // incremental link tells a changed object by its time. Every few uses the directory is trimmed to the
  // most recently used 768 MB once it is past 1 GB (a hit counts as a use): the spec suite's debug run
  // leaves 122 MB.
  namespace objectcache
  {
    std::string stamp(const std::filesystem::path& file)
    {
      std::error_code ec;
      auto size = std::filesystem::file_size(file, ec);
      auto time = std::filesystem::last_write_time(file, ec);
      return file.string() + " " + std::to_string(ec ? 0 : size) + " " + std::to_string(ec ? 0 : int64_t(time.time_since_epoch().count()));
    }

    std::string key(const std::string& text, const std::string& options, const std::string& compiler)
    {
      Sha256 h;
      h.add("kpp object 1\n");
      h.add(compiler);
      h.add("\n");
      h.add(options);
      h.add("\n");
      h.add(text);
      return h.hex();
    }

    // The cached object of key written to dest, a new file; false when there is none (or it went).
    bool fetch(const std::filesystem::path& dir, const std::string& key, const std::string& dest)
    {
      std::filesystem::path cached = dir / (key + ".o");
      std::string bytes;
      if (!readFile(cached, bytes) || bytes.empty())
        return false;
      FILE* out = fopen(dest.c_str(), "wb");
      if (!out)
        return false;
      bool written = fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size();
      written = fclose(out) == 0 && written;
      std::error_code ec;
      if (written)
        std::filesystem::last_write_time(cached, std::filesystem::file_time_type::clock::now(), ec); // (used: trim keeps it)
      return written;
    }

    void store(const std::filesystem::path& dir, const std::string& key, const std::string& object)
    {
      std::error_code ec;
      std::filesystem::create_directories(dir, ec);
      std::ostringstream own;
      own << key << "." << host::processId() << "." << std::this_thread::get_id() << ".part";
      std::filesystem::path part = dir / own.str();
      std::filesystem::copy_file(object, part, std::filesystem::copy_options::overwrite_existing, ec);
      if (!ec)
        std::filesystem::rename(part, dir / (key + ".o"), ec); // (one there already: the same object)
      if (ec)
        std::filesystem::remove(part, ec);
    }

    // The most recently used objects up to `keep` bytes stay; files of builds that died half way
    // (`.part`) go once they are a day old.
    void trim(const std::filesystem::path& dir, uintmax_t limit, uintmax_t keep)
    {
      std::error_code ec;
      struct Entry { std::filesystem::path path; std::filesystem::file_time_type time; uintmax_t size; };
      std::vector<Entry> entries;
      uintmax_t total = 0;
      auto old = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24);
      for (const auto& e : std::filesystem::directory_iterator(dir, ec))
      {
        std::error_code fe;
        auto time = e.last_write_time(fe);
        if (e.path().extension() == ".part")
        {
          if (!fe && time < old)
            std::filesystem::remove(e.path(), fe);
          continue;
        }
        uintmax_t size = e.file_size(fe);
        total += size;
        entries.push_back({e.path(), time, size});
      }
      if (total <= limit)
        return;
      std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.time < b.time; });
      for (const Entry& e : entries)
      {
        if (total <= keep)
          break;
        std::filesystem::remove(e.path, ec);
        total -= e.size;
      }
    }
  }

  // A build's earlier objects (EXE.versions): each object a build replaces is kept there under its text's hash file text and the
  // compiler that made it, as `K.HASH.o` for module K, so that a module whose text is one it had again (an edit taken back, or
  // made again) takes that object instead of compiling it. Each module keeps its few last, and all of them together take no more
  // room than the build's own objects; --clean takes them away.
  namespace objectversions
  {
    std::filesystem::path of(const std::string& exe) { return exe + ".versions"; }

    std::string name(size_t k, const std::string& hashText, const std::string& stamp)
    {
      std::string keyed = hashText + "\n" + stamp;
      char hex[17];
      snprintf(hex, sizeof hex, "%016llx", (unsigned long long)NameHash::hash(keyed.data(), keyed.size()));
      return std::to_string(k) + "." + hex + ".o";
    }

    // The objects kept beyond `perModule` of a module, then beyond `limit` bytes in all, go, the least recently kept or taken
    // first (each one's time is when it was kept); files of builds that died half way (`.part`) too.
    void trim(const std::filesystem::path& dir, size_t perModule, uintmax_t limit)
    {
      struct Entry
      {
        std::filesystem::path path;
        std::filesystem::file_time_type time;
        uintmax_t size;
        std::string module;
      };
      std::vector<Entry> entries;
      std::error_code ec;
      for (const auto& e : std::filesystem::directory_iterator(dir, ec))
      {
        std::error_code fe;
        std::string file = e.path().filename().string();
        if (!e.is_regular_file(fe) || e.path().extension() != ".o" || file.find('.') == std::string::npos)
        {
          std::filesystem::remove(e.path(), fe);
          continue;
        }
        entries.push_back({e.path(), e.last_write_time(fe), e.file_size(fe), file.substr(0, file.find('.'))});
      }
      std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.time > b.time; });
      std::unordered_map<std::string, size_t> kept;
      uintmax_t total = 0;
      for (const Entry& e : entries)
        if (++kept[e.module] > perModule || total + e.size > limit)
          std::filesystem::remove(e.path, ec);
        else
          total += e.size;
    }
  }

// The clang driver's one job for a response file (`clang -###`), as its arguments, the tool first: each as the
// driver quotes it, a backslash or a quote in one escaped with a backslash. None when the driver failed, or
// gave no job, or more than one.
static std::vector<std::string> driverJob(const std::string& clang, const std::string& responsePath)
{
  std::string said;
  if (FILE* pipe = host::openPipe("\"" + clang + "\" -### @\"" + responsePath + "\" 2>&1", "r"))
  {
    char chunk[65536];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, pipe)) > 0)
      said.append(chunk, n);
    if (host::closePipe(pipe) != 0)
      return {};
  }
  std::vector<std::string> args;
  for (size_t at = 0; at < said.size();)
  {
    size_t end = said.find('\n', at);
    std::string_view line(said.data() + at, (end == std::string::npos ? said.size() : end) - at);
    at = end == std::string::npos ? said.size() : end + 1;
    if (line.size() < 2 || line[0] != ' ' || line[1] != '"')
      continue;
    if (!args.empty())
      return {}; // (two jobs: not one link)
    for (size_t i = 1; i < line.size();)
    {
      if (line[i] == ' ' || line[i] == '\r')
      {
        ++i;
        continue;
      }
      if (line[i] != '"')
        return {};
      std::string arg;
      for (++i; i < line.size() && line[i] != '"'; ++i)
        arg += line[i] == '\\' && i + 1 < line.size() ? line[++i] : line[i];
      if (i >= line.size())
        return {};
      ++i;
      args.push_back(std::move(arg));
    }
  }
  return args;
}

// The driver is asked with a linker option where the objects' lines would be: it passes that on as it is, at the place an
// object given there goes to.
static constexpr std::string_view standIn = "kpp-link-objects";

std::string directLinkCommand(const std::string& clang, const std::string& exe, const std::string& objects, const std::string& flags)
{
  Sha256 key;
  // (3: the driver is asked without the objects, and its arguments are kept with the objects' place; 2:
  // the command is kept without cmd's outer quotes, which host::shell adds since 5bf9a63c; a kept one of
  // 1 has them and was run quoted twice, '""C:\Program' is not recognized)
  key.add("kpp direct link 3\n");
  key.add(objectcache::stamp(clang));
  for (const char* name : {"PATH", "LIB", "LIBPATH", "INCLUDE", "VCINSTALLDIR", "VCToolsInstallDir", "VSINSTALLDIR", "VisualStudioVersion",
                           "WindowsSdkDir", "WindowsSDKVersion", "UniversalCRTSdkDir", "UCRTVersion", "Platform"})
  {
    const char* value = getenv(name);
    key.add(std::string("\n") + name + "=" + (value ? value : ""));
  }
  key.add("\n");
  key.add(flags);
  std::string keyText = key.hex();
  std::string cachePath = exe + ".link.direct";
  auto write = [](const std::string& path, const std::string& text) // (one that fails: the link goes through clang)
  {
    FILE* out = fopen(path.c_str(), "wb");
    if (!out)
      return false;
    bool written = fwrite(text.data(), 1, text.size(), out) == text.size();
    return fclose(out) == 0 && written;
  };
  // Where the objects go among the kept arguments: the one line that is no argument (each of those is quoted).
  static constexpr std::string_view place = "<objects>\n";
  auto placeIn = [](const std::string& arguments)
  {
    size_t at = arguments.find(place);
    while (at != std::string::npos && at != 0 && arguments[at - 1] != '\n')
      at = arguments.find(place, at + 1);
    return at;
  };
  // What is kept: the key's line, the command's, then link.exe's arguments.
  std::string command, arguments;
  std::string cached = readWholeFile(cachePath);
  if (size_t end = cached.find('\n'); end != std::string::npos && cached.compare(0, end, keyText) == 0)
    if (size_t next = cached.find('\n', end + 1); next != std::string::npos)
    {
      command = cached.substr(end + 1, next - end - 1);
      arguments = cached.substr(next + 1);
    }
  if (command.empty() || placeIn(arguments) == std::string::npos)
  {
    std::string askPath = exe + ".link.ask.rsp";
    if (!write(askPath, "-Wl," + std::string(standIn) + "\n" + flags))
      return "";
    std::vector<std::string> args = driverJob(clang, askPath);
    std::error_code ec;
    std::filesystem::remove(askPath, ec);
    if (args.size() < 2)
      return "";
    std::string tool = std::filesystem::path(args[0]).filename().string();
    for (char& c : tool)
      c = char(tolower((unsigned char)c));
    if (tool != "link.exe")
      return "";
    arguments.clear();
    bool placed = false;
    for (size_t i = 1; i < args.size(); ++i)
    {
      if (args[i] == standIn && !placed)
      {
        placed = true;
        arguments += place;
        continue;
      }
      if (args[i] == standIn || args[i].find('"') != std::string::npos || (!args[i].empty() && args[i].back() == '\\'))
        return ""; // (the stand-in twice: not this one's alone)
      arguments += "\"" + args[i] + "\"\n";
    }
    if (!placed)
      return "";
    command = "\"" + args[0] + "\" @\"" + exe + ".link.exe.rsp\"";
    if (!write(cachePath, keyText + "\n" + command + "\n" + arguments))
      return "";
  }
  // link.exe's arguments with this build's objects, written unless the file holds them already.
  size_t at = placeIn(arguments);
  std::string linkArguments = arguments.substr(0, at) + objects + arguments.substr(at + place.size());
  std::string linkResponse = exe + ".link.exe.rsp";
  if (readWholeFile(linkResponse) != linkArguments && !write(linkResponse, linkArguments))
    return "";
  return command;
}

std::vector<std::string> askElfLink(const std::string& clang, const std::string& exe, const std::string& flags)
{
  std::string askPath = exe + ".link.ask.rsp";
  FILE* out = fopen(askPath.c_str(), "wb");
  if (!out)
    return {};
  std::string asked = "-Wl," + std::string(standIn) + "\n";
  // A file (a library) is asked for as a linker option too: the driver refuses one that is not there, and a project's C
  // libraries are still being built when a build from nothing asks.
  for (size_t at = 0; at < flags.size();)
  {
    const size_t end = std::min(flags.find('\n', at), flags.size() - 1) + 1;
    if (flags[flags[at] == '"' ? at + 1 : at] != '-')
      asked += "-Xlinker\n";
    asked.append(flags, at, end - at);
    at = end;
  }
  bool written = fwrite(asked.data(), 1, asked.size(), out) == asked.size();
  written = fclose(out) == 0 && written;
  std::vector<std::string> args = written ? driverJob(clang, askPath) : std::vector<std::string>();
  std::error_code ec;
  std::filesystem::remove(askPath, ec);
  if (args.size() < 2 || std::filesystem::path(args[0]).filename() != "ld.lld" || std::count(args.begin() + 1, args.end(), standIn) != 1)
    return {};
  return args;
}

std::string elfLinkCommand(const std::vector<std::string>& args, const std::string& exe, const std::string& objects)
{
  std::string response;
  for (size_t i = 1; i < args.size(); ++i)
  {
    if (args[i] == standIn)
    {
      response += objects;
      continue;
    }
    response += '"';
    for (char c : args[i])
    {
      if (c == '"' || c == '\\')
        response += '\\';
      response += c;
    }
    response += "\"\n";
  }
  std::string path = exe + ".link.lld.rsp";
  FILE* out = fopen(path.c_str(), "wb");
  if (!out)
    return "";
  bool written = fwrite(response.data(), 1, response.size(), out) == response.size();
  return fclose(out) == 0 && written ? "\"" + args[0] + "\" @\"" + path + "\"" : "";
}

// A compile server's edit pieces (CodegenOptions::editPieces): the files its builds edited, in the order they were first
// edited, each of which a debug build in pieces gives an object of its own; at most maxEditPieces (the files edited later
// stay in their modules' program pieces).
static std::vector<std::string>& serverEditPieces()
{
  static std::vector<std::string> paths;
  return paths;
}
constexpr size_t maxEditPieces = 64;

// A compile server's division of the program's files into modules (FileModules), as its last build in full made it and the files
// that joined the program since.
static FileModules& serverFileModules()
{
  static FileModules division;
  return division;
}

#ifdef KPP_WITH_TPDE
// The module of an empty edit piece, whose object is room in the executable for a file that will be edited (runCodegen's rooms):
// one function that nothing calls, with a handler and debug information, as an edit piece has them.
static std::string roomText(const Options& options, size_t k)
{
  const std::string name = "@\"kpp.room." + std::to_string(k) + "()\"", at = options.debugInfo ? ", !dbg !6\n" : "\n";
  std::string text = "; kpp v0: generated by kpp\ntarget datalayout = \"" + std::string(options.target.dataLayout) + "\"\ntarget triple = \"" + options.target.triple + "\"\n\n";
  text += "declare i32 @__kpp_personality_v0(...)\n";
  text += "define void " + name + "() uwtable personality ptr @__kpp_personality_v0" + (options.debugInfo ? " !dbg !5" : "") + " {\nentry:\n";
  text += "  invoke void " + name + "() to label %done unwind label %pad" + at + "done:\n  ret void" + at;
  text += "pad:\n  %t0 = landingpad { ptr, i32 } cleanup" + at + "  resume { ptr, i32 } %t0" + at + "}\n";
  if (options.debugInfo)
    text += "!llvm.dbg.cu = !{!0}\n!llvm.module.flags = !{!3, !4}\n"
            "!0 = distinct !DICompileUnit(language: DW_LANG_C_plus_plus, file: !1, producer: \"kpp\", isOptimized: false, runtimeVersion: 0, emissionKind: FullDebug)\n"
            "!1 = !DIFile(filename: \"kpp\", directory: \"\")\n!2 = !DISubroutineType(types: !{})\n!3 = !{i32 7, !\"Dwarf Version\", i32 5}\n"
            "!4 = !{i32 2, !\"Debug Info Version\", i32 3}\n"
            "!5 = distinct !DISubprogram(name: \"kpp.room\", scope: !1, file: !1, line: 1, type: !2, scopeLine: 1, flags: DIFlagArtificial, spFlags: DISPFlagDefinition, unit: !0)\n"
            "!6 = !DILocation(line: 1, scope: !5)\n";
  return text;
}
#endif

// How codegen hands a build's modules to the back end (ModuleForm): as pieces where TPDE compiles them from kir (tpde: a
// debug build for x86-64 Linux, or Windows where KPP_BACKEND=tpde asks, in a kpp with TPDE, below), whose reader reads
// them where they are; both under
// KPP_KIR=check, which compiles each way and compares (backend.cpp); as texts everywhere else (KPP_KIR=off, --emit-asm,
// which compiles each module's text again, a check that writes nothing).
static ModuleForm moduleFormFor(const Options& options, bool tpde)
{
  const char* kir = getenv("KPP_KIR");
  std::string_view choice = kir ? kir : "";
  if (!tpde || choice == "off" || !options.emitAsm.empty() || !options.emitLLVM.empty() || options.check)
    return ModuleForm::Text;
  return choice == "check" ? ModuleForm::Both : ModuleForm::Pieces;
}

// Whether TPDE takes a build of this kind (runCodegen's tpde): KPP_BACKEND's choice (tpde, llvm, clang or none) and the
// build's target, in a kpp with TPDE and LLVM's back end in this process (inProcess: a debug build that back end takes).
// Linux x86-64: unless KPP_BACKEND=llvm or clang. Windows x86-64 (windows, windows-gnu): where KPP_BACKEND=tpde asks for
// it, and kir reads the modules (KPP_KIR=off or check: LLVM's, a note says; tpde-llvm writes no COFF).
static bool tpdeTakes(const Options& options, std::string_view choice, bool inProcess)
{
  if (!tpdeBackend() || !inProcess || choice == "llvm" || choice == "clang" || options.target.arm64())
    return false;
  if (options.target.os == Target::Os::Linux)
    return true;
  const char* kir = getenv("KPP_KIR");
  std::string_view kirChoice = kir ? kir : "";
  return options.target.windows() && choice == "tpde" && kirChoice != "off" && kirChoice != "check";
}

// Whether TPDE compiles the build's modules (runCodegen's tpde, for a server's rebuild before that is known): KPP_BACKEND's
// choice and the build's kind, as there.
static bool tpdeCompiles(const Options& options)
{
  const char* backendChoice = getenv("KPP_BACKEND");
  std::string choice = backendChoice ? backendChoice : "";
  bool inProcess = inProcessBackend() && !options.optimize && (options.target.windows() || options.target.os == Target::Os::Linux) &&
                   options.clangFlags.empty() && !options.viaCpp && choice != "clang";
  return tpdeTakes(options, choice, inProcess);
}

void runCodegen(Build& build)
{
  std::vector<std::unique_ptr<ParsedFile>>& parsed = build.parsed;
  GlobalScope& global = *build.global;
  SymbolTable& symbols = *build.symbols;
  const Options& options = build.options;
  using Clock = std::chrono::steady_clock;
  if (!options.target.windows() && definesWideEntryOnly(parsed, symbols))
  {
    fprintf(stderr, "error: the program's entry is wmain, which is Windows'; for --target %s it defines main\n", options.target.name.c_str());
    codegenExit = 1;
    return;
  }
  // --emit-llvm wants the whole program in one file; an executable is built from several modules
  // compiled in parallel (one per group of files), unless --modules 1. A debug build has four per
  // thread: an edit compiles its module again, and the game's leaf edit through the server took
  // 1.60 to 1.91 s with 64 modules, 1.39 to 1.51 with 128, 1.28 to 1.41 with 256 (its clean build
  // 11.6, 11.4 and 14.5 s). A release build has two
  // (more made its ThinLTO link slower).
  // (A compile server's build that goes on from codegen's kept session has as many as that, and its files in the modules they had;
  // --verify-incremental's build from scratch, which replayDisabled tells, has the division of the build it is compared with.)
  FileModules& division = serverFileModules();
  const bool goesOn = build.rebuildCodegen && build.codegen, divided = servingBuild() && (goesOn || replayDisabled());
  if (!divided)
    division = {};
  unsigned perThread = options.optimize ? 2 : 4;
  unsigned modules = options.modules ? options.modules : unsigned(std::min<size_t>(parsed.size(), perThread * std::max(1u, options.threads)));
  if (division.modules)
    modules = division.modules;
  if (!options.emitLLVM.empty())
    modules = 1;
  division.modules = modules;
  auto slashes = [](std::string path) // clang reads a backslash in a response file as an escape
  {
    for (char& c : path)
      if (c == '\\')
        c = '/';
    return path;
  };
  // The link's lines for the program's own flags and libraries (linkFlags).
  auto linkFlagLines = [&]
  {
    std::string lines;
    for (const std::string& flag : splitFlags(linkFlags(options, wideEntry(parsed, symbols, options.target))))
    {
      // A library under "C:\Program Files (x86)\..." (the Windows SDK's) stays one argument.
      std::string one = slashes(flag);
      lines += (one.find(' ') != std::string::npos ? "\"" + one + "\"" : one) + "\n";
    }
    return lines;
  };
  // An unoptimized program's link on Linux runs ld.lld directly (askElfLink). clang's driver is asked for ld.lld's arguments
  // now, on a thread of its own beside codegen and the back end, with the lines the link will have after its objects' (it
  // goes through clang where they are others then).
  struct ElfLinkAsk
  {
    ~ElfLinkAsk() { wait(); }
    void wait()
    {
      if (thread.joinable())
        thread.join();
    }
    std::thread thread;
    std::string flags;
    std::vector<std::string> arguments; // (the thread's, read once it is joined)
  } elfLinkAsk;
  if (options.target.os == Target::Os::Linux && std::string_view(host::platformName()) == "linux" && !options.optimize && !options.viaCpp &&
      !options.check && !options.exe.empty() && modules > 1)
  {
    elfLinkAsk.flags = "-o \"" + slashes(options.exe) + "\"\n" + linkFlagLines();
    elfLinkAsk.thread = std::thread([&elfLinkAsk, clang = platformClangPath(), exe = options.exe] { elfLinkAsk.arguments = askElfLink(clang, exe, elfLinkAsk.flags); });
  }
  auto start = Clock::now();
  // A compile server's incremental build: codegen's kept session emits again only what changed
  // (rebuildLLVM); it declines (an error, a change to the shared declarations) and the program is
  // generated in full, as when nothing is kept.
  CodegenResult cg;
  bool rebuilt = false;
  global.setCodeGenerated(true);
  build.codegenBehind = false;
  const unsigned pieceModules = codegenOutputModules(modules, options.debug, options.optimize); // (a debug build's modules in two pieces each)
  // A compile server's debug build in pieces: the files it edited have a program piece each (serverEditPieces), and a file edited
  // now gets one (its module assembled again without it). One that left the program keeps its place, its piece empty, until another
  // takes it: a build in full has the program's files alone. (Until 2026-12-30 its place went at once, those after it moved, and
  // codegen ran in full.)
  const bool editPieces = pieceModules != modules && servingBuild() && !options.exe.empty() && !options.check && options.emitLLVM.empty();
  std::vector<std::string>& edits = serverEditPieces();
  auto hasFile = [&](const std::string& path) { return std::any_of(parsed.begin(), parsed.end(), [&](const std::unique_ptr<ParsedFile>& p) { return p->path == path; }); };
  auto leaveOutGone = [&] { std::erase_if(edits, [&](const std::string& path) { return !hasFile(path); }); };
  if (!editPieces)
    edits.clear();
  else if (!divided)
    leaveOutGone();
  const unsigned keptEdits = build.codegen ? codegenEditPieces(*build.codegen) : 0;
  build.firstEditPiece = editPieces ? pieceModules : size_t(-1);
  bool filesKnown = true; // (by the kept session, which hears of the ones that joined the program or left it)
  if (goesOn && build.filesMoved)
  {
    filesKnown = fileModulesNow(*build.codegen, parsed, division);
    if (!filesKnown)
      logBuildNote("codegen in full: so many files joined the program that it is divided into modules anew");
    for (std::string& path : edits)
      if (!hasFile(path))
        path.clear(); // (its place is free)
  }
  build.filesMoved = false;
  if (goesOn && filesKnown && build.moduleBytes.size() == pieceModules + keptEdits && keptEdits == (editPieces ? edits.size() : 0))
  {
    if (editPieces)
    {
      std::vector<std::string> wanted;
      const size_t have = edits.size() - size_t(std::count(edits.begin(), edits.end(), std::string()));
      for (const std::string& path : build.editedFiles)
        if (have + wanted.size() < maxEditPieces && std::find(edits.begin(), edits.end(), path) == edits.end() &&
            std::find(wanted.begin(), wanted.end(), path) == wanted.end())
          wanted.push_back(path);
      if (size_t added = addEditPieces(*build.codegen, wanted, edits))
        logBuildNote("codegen: " + std::to_string(added) + " file(s) given a program piece of their own, " + std::to_string(have + added) + " in all");
    }
    cg = rebuildLLVM(*build.codegen, build.changedBodies, build.movedLines, build.movedPositions, build.replacedBodies, build.replacedLambdas,
                     build.addedFunctions, build.removedFunctions, build.changedLayouts, build.readingLayouts, build.instancesOf, build.changedGlobals, build.removedGlobals, build.addedGlobals,
                     build.changedEnums, build.droppedClasses, rebuilt, !options.check, moduleFormFor(options, tpdeCompiles(options)));
    if (!rebuilt)
      global.forgetMeasuredAnswers();
    logBuildNote(!rebuilt              ? "codegen: rebuildLLVM declined (" + cg.declined + "), the program generated in full"
                 : cg.failed()        ? "codegen: the session kept across " + std::to_string(cg.errors.size() + cg.hiddenErrors) + " error(s), " +
                                            std::to_string(cg.emittedAgain) + " function(s) emitted again"
                                      : "codegen: " + std::to_string(std::count(cg.changedModules.begin(), cg.changedModules.end(), true)) +
                                            " module(s) assembled again, " + std::to_string(cg.emittedAgain) + " function(s) emitted again" +
                                            " (" + std::to_string(cg.modulesTaken) + " of " + std::to_string(cg.modulesInAll) + " looked at)" +
                                            (cg.droppedUnreached ? ", " + std::to_string(cg.droppedUnreached) + " made on demand that nothing names now dropped" : std::string()) +
                                            (cg.unreachedAsked > 0 ? ", the texts asked for those in " + std::to_string(cg.unreachedAsked).substr(0, 5) + " s" : std::string()));
  }
  build.rebuildCodegen = false;
  build.editedFiles.clear();
  if (goesOn && !rebuilt) // (a build in full: divided anew, into as many modules)
  {
    division.moduleOf.clear();
    leaveOutGone();
  }
  const unsigned outputModules = pieceModules + unsigned(editPieces ? edits.size() : 0);
  // The objects, EXE.k.o for output module k, and what compiles them: declared before codegen, as
  // step 4's P2 compiles a debug build's program pieces while codegen emits the instances.
  // A release build of several modules is a ThinLTO build: the modules become bitcode, and the
  // link optimises them in parallel with what each needs from the others imported, so that calls
  // into another module's instantiations inline as they do in one module (optimised separately,
  // the library benchmarks in compiler/bench/stdlib ran up to 20 times slower). --lto full makes
  // them (one module too) bitcode for one optimization over the whole program in the link, with
  // the C libraries' bitcode (build.kpp's final configuration builds them with -flto).
  bool fullLTO = options.optimize && options.fullLTO;
  bool thinLTO = options.optimize && modules > 1 && !fullLTO;
  const std::string optLevel = "-O" + std::to_string(options.optLevel);
  const std::string levelText = !options.optimize ? "-O0" : fullLTO ? optLevel + " -flto" : thinLTO ? optLevel + " -flto=thin" : optLevel;
  const char* level = levelText.c_str();
  // Every function and global in its own section (compileFlags, the back end in kpp alike), but where the link keeps
  // every function (linkKeepsEverySection), so that the sections drop nothing and cost every edit's link: an
  // --incremental-link build's (link.exe /INCREMENTAL, /OPT:NOREF: the game's 650,000 section contributions in its PDB,
  // half its .ilk, about a fifth of the link; docs/debugging.md) and an unoptimized ELF build's (no --gc-sections: the
  // game's debug link 0.61 -> 0.54 s, about 4,400 function sections a module fewer, 2026-12-12).
  const bool functionSections = !linkKeepsEverySection(options);
  // Every function in its own section, so that the linker drops the ones nobody calls (and
  // the libraries they would need): a program pays only for what it uses. (Not where the link
  // keeps them all: functionSections above.)
  // (-ffp-contract=off: no multiply-add fused, every operation rounded as written; the game's
  // /fp:strict, design.md section 2)
  // -fverify-intermediate-code: LLVM's verifier checks the module, as the back end in kpp does
  // (src/backend.cpp). A release clang passes -disable-llvm-verifier by default, which took an IR
  // bug of kpp's in silently: at -O0 the module compiled (exit 0), at -O2 clang hung on it
  // (KPP_TEST_BROKEN_MODULE's use its definition does not dominate, tests\verifier.ps1).
  // macOS: compact unwind for the functions whose personality is kpp's, which LLVM gives only Darwin's own
  // personalities by itself, the others DWARF's FDEs (forTarget; ltoLinkFlags for a ThinLTO link's back end).
  // (with a profile, clang says which functions changed since it was made: reportProfile)
  std::string compileFlags = options.profileUse.empty() ? "-w" : "-Wno-everything -Wbackend-plugin";
  if (functionSections)
    compileFlags += " -ffunction-sections -fdata-sections";
  compileFlags += " -ffp-contract=off -fverify-intermediate-code";
  // (LLVM's reader would run the verifier once more, for debug information of older versions than kpp writes: UpgradeDebugInfo,
  // as the back end in kpp leaves it out, backend.cpp)
  if (!xcodeToolchain())
    compileFlags += " -mllvm -disable-auto-upgrade-debug-info";
  if (options.target.mac())
    compileFlags += " -femit-compact-unwind-non-canonical";
  // An unoptimized module's jumps in their long form at once (-mrelax-all), as the back end in kpp
  // assembles them (backend.cpp): no relaxation in the assembler's layout.
  if (!options.optimize)
    compileFlags += " -mrelax-all";
  auto writeFile = [&](const std::string& path, const std::string& text)
  {
    FILE* out = fopen(path.c_str(), "wb");
    if (!out)
    {
      fprintf(stderr, "cannot write %s\n", path.c_str());
      codegenExit = 1;
      return false;
    }
    fwrite(text.data(), 1, text.size(), out);
    fclose(out);
    return true;
  };
  std::vector<std::string> objects;
  for (unsigned k = 0; k < outputModules; ++k)
    objects.push_back(options.exe + "." + std::to_string(k) + ".o");
  std::atomic<int> failures{0}, cached{0}, patchedObjects{0}; // (patched: counted unchanged too, their code is)
  std::atomic<uint64_t> cppMicroseconds{0}, cppBytes{0};      // --via-cpp: the modules' writing as C++, summed over the threads
  struct ModuleFailure
  {
    unsigned module;
    int rc; // clang's exit code; 0: LLVM's back end in this process; -1: kpp's C++ back end (--via-cpp); -2: --verify-incremental's
            // check of a module's identity (unchangedObject)
    std::string path, output;
  };
  std::vector<ModuleFailure> moduleFailures;
  std::mutex moduleFailuresMutex;
  // LLVM's back end in this process when kpp has it (src/backend.cpp, docs/compile-speed.md, "The back end"): a
  // debug build's module for Windows (windows or windows-gnu, with --debug-info too) or Linux compiled from its text
  // in memory, no IR file written, no clang started. Its objects are clang's, Windows' apart from what names the
  // compiler (CodeView's S_COMPILE3 back-end version and LF_BUILDINFO's tool and command line, which kpp leaves
  // empty). A release build (ThinLTO, lld), the other targets and --clang-flags (their objects not compared with
  // clang's) stay clang's; so does any build with KPP_BACKEND=clang (the comparison).
  const char* backendChoice = getenv("KPP_BACKEND");
  if (backendChoice && *backendChoice && std::string(backendChoice) != "clang" && std::string(backendChoice) != "llvm" &&
      std::string(backendChoice) != "tpde")
  {
    fprintf(stderr, "error: KPP_BACKEND=%s: the back ends are tpde, llvm and clang (docs/compile-speed.md, \"The back end\")\n",
            backendChoice);
    codegenExit = 1;
    return;
  }
  bool inProcess = inProcessBackend() && !options.optimize && (options.target.windows() || options.target.os == Target::Os::Linux) &&
                   options.clangFlags.empty() && !options.viaCpp && !(backendChoice && std::string(backendChoice) == "clang");
  // A module's text as its target takes it (forTarget), before its hash: what clang compiles, and what the back end
  // in this process compiles for Linux. (Windows' functions have their unwind tables without the attribute.)
  const bool textForTarget = !inProcess || !options.target.windows();
  // TPDE compiles the modules LLVM's back end in this process would for Linux x86-64 (a debug build: backend.cpp,
  // third_party/tpde) in a kpp that has it, LLVM the functions TPDE does not take; KPP_BACKEND=llvm leaves them all to
  // LLVM (the comparison). KPP_BACKEND=tpde asks for TPDE: an error in a kpp without it, and a note in a build TPDE does
  // not compile. For Windows x86-64 TPDE compiles them only where KPP_BACKEND=tpde asks (its functions have no CodeView:
  // docs/compile-speed.md, "The back end"). Its objects are not LLVM's, so their hash says which made them.
  const bool tpdeAsked = backendChoice && std::string(backendChoice) == "tpde";
  if (tpdeAsked && !tpdeBackend())
  {
    fprintf(stderr, "error: KPP_BACKEND=tpde: this kpp was built without TPDE (CMake's KPP_LLVM_DIR builds it in on x86-64)\n");
    codegenExit = 1;
    return;
  }
  const bool tpde = tpdeTakes(options, backendChoice ? backendChoice : "", inProcess);
  if (tpdeAsked && !tpde)
  {
    const char* kir = getenv("KPP_KIR");
    if (inProcess && options.target.windows() && !options.target.arm64() && kir && (std::string(kir) == "off" || std::string(kir) == "check"))
      report("note: KPP_BACKEND=tpde: TPDE compiles a windows build from kir alone; with KPP_KIR=%s this one is LLVM's\n", kir);
    else
      report("note: KPP_BACKEND=tpde: TPDE compiles a debug build for linux or windows x86-64 without --clang-flags; this one is %s\n",
             inProcess ? "LLVM's" : "clang's");
  }
  TpdeCounts tpdeCounts;
  // The objects of an --incremental-link build for Linux are laid out so that their next versions can be written over them in the
  // executable (elfplaces.hpp), each function in a section of its own until then. Such an object is not the plain build's, so its hash says so.
  const bool placesObjects = tpde && options.incrementalLink && linksInPlace(options.target);
  // KPP_TEST_SPLIT_COFF=1 (spec kpp/coff_halves_merged): a Windows target's module that LLVM compiles in this process is
  // two objects of its functions merged into one (BackendOptions::splitCoff), as TPDE's and LLVM's will be; =whole, the
  // module prepared so and compiled as one object, the split's comparison. Such an object is not the plain build's, so its
  // hash says so.
  const char* splitChoice = getenv("KPP_TEST_SPLIT_COFF");
  using SplitCoff = BackendOptions::SplitCoff;
  const SplitCoff splitCoff = !splitChoice || !*splitChoice || !inProcess || !options.target.windows() || tpde ? SplitCoff::Off
                              : std::string_view(splitChoice) == "whole"                                         ? SplitCoff::Whole
                                                                                                                  : SplitCoff::Split;
  // KPP_TEST_FUNCLET_LAYOUT=1 (spec kpp/tpde_windows_funclet_layout): with TPDE on a Windows target, each module's functions
  // with Windows' exception-handling pads are analyzed as TPDE analyzes a function and checked, before TPDE compiles
  // (BackendOptions::funcletLayoutCheck). Its notes are no plain build's, so its hash says so.
  const char* funcletChoice = getenv("KPP_TEST_FUNCLET_LAYOUT");
  const bool funcletLayoutCheck = tpde && options.target.windows() && funcletChoice && *funcletChoice;
  // KPP_TEST_UNPLACED_VARIABLES=1 (spec kpp/tpde_debug_info_places_declared_addresses): with TPDE and --debug-info, a warning
  // names each variable of TPDE's functions its debug information gives no place (BackendOptions::unplacedVariables). Its
  // warnings are no plain build's, so its hash says so.
  const char* unplacedChoice = getenv("KPP_TEST_UNPLACED_VARIABLES");
  const bool unplacedVariables = tpde && unplacedChoice && *unplacedChoice;
  // KPP_TEST_BROKEN_MODULE=K (run_tests' "rejected module"): module K gets a function LLVM's verifier
  // rejects (a use its definition does not dominate), as an IR bug of kpp's would be.
  // KPP_TEST_BROKEN_ASM=K: module K gets an instruction the assembler rejects, which the verifier
  // passes and only the back end finds (LLVM's diagnostics, not its verifier).
  const char* brokenModule = getenv("KPP_TEST_BROKEN_MODULE");
  const char* brokenAsm = getenv("KPP_TEST_BROKEN_ASM");
  const std::string attributes = textForTarget ? targetAttributes(options) : std::string(); // (forTarget's, which pieces have not)
  // KPP_TEST_STOP_AFTER_OBJECT=1 (linux_host's "an interrupted build" in CI): the process ends at once when a module's new
  // object is written, before its hash file, as a build cut short there (Ctrl+C, a crash, a killed server) ends.
  const char* stopAfterObject = getenv("KPP_TEST_STOP_AFTER_OBJECT");
  // Whether module k keeps the last build's object (counted unchanged): its hash file has the hash of
  // its text (a KPP_TEST_BROKEN_* function added first), the optimisation level, --clang-flags and
  // whether its functions have sections of their own.
  // Otherwise hashText is what the hash file gets once the module is compiled.
  // The shared object cache (objectcache, KPP_OBJECT_CACHE): its directory, and what keys an object
  // besides its text: the compiler and the flags, compileFlags among them (the compile line's own: until
  // 2026-11-25 only what follows functionSections, so an object an older kpp's clang line made without
  // -mrelax-all was taken for one made with it, and a compile server's --verify-incremental reported a
  // patched kept object "not what its compile gives", spec kpp/server_moved_positions_of_sanitizer_checks
  // in a full gate's spec run whose cache an earlier kpp had filled).
  std::filesystem::path objectCacheDir;
  if (const char* dir = getenv("KPP_OBJECT_CACHE"); dir && *dir)
    objectCacheDir = dir;
  std::string objectCacheCompiler, objectCacheFlags;
  if (!objectCacheDir.empty())
  {
    objectCacheCompiler = inProcess ? "kpp " + objectcache::stamp(compilerPath()) : "clang " + objectcache::stamp(clangPath());
    if (options.viaCpp) // (the C++ is this kpp's writing of the module: another kpp writes another)
      objectCacheCompiler += " kpp " + objectcache::stamp(compilerPath());
    // (and the directory it is compiled in, which clang writes into the object's debug information as its compilation
    // directory: a snippet's object made from another directory differed from its compile there, and a compile server's
    // --verify-incremental reported the patched kept object "not what its compile gives", 2026-11-21)
    std::error_code cwdError;
    objectCacheFlags = targetFlags(options) + " " + compileFlags + " " + options.clangFlags + options.profileKey + (functionSections ? " sections" : " no-sections") + (options.viaCpp ? " via-cpp" : "") +
                       (options.target.mac() ? " compact-unwind-non-canonical" : "") + (tpde ? " tpde" : "") + (splitCoff == SplitCoff::Split ? " split-coff" : splitCoff == SplitCoff::Whole ? " split-coff-whole" : "") + (funcletLayoutCheck ? " funclet-layout-check" : "") + (unplacedVariables ? " unplaced-variables" : "") + (placesObjects ? " placed" : "") + " in " + std::filesystem::current_path(cwdError).string();
  }
  std::vector<std::string> objectCacheKeys(outputModules);
  std::atomic<int> sharedHits{0};
  // The build's earlier objects (objectversions): what keys one besides its hash file's text, the compiler that made it and
  // the directory it was compiled in (its debug information names it).
  const std::filesystem::path versionsDir = objectversions::of(options.exe);
  std::string versionsStamp;
  {
    std::error_code cwdError;
    versionsStamp = (inProcess ? "kpp " + objectcache::stamp(compilerPath()) : "clang " + objectcache::stamp(clangPath())) + " " + targetFlags(options) + " " +
                    compileFlags + " in " + std::filesystem::current_path(cwdError).string();
  }
  std::atomic<int> versionHits{0}, versionsKept{0};
  // Where the object that a module's new one replaces is now, for placeElfObject.
  std::vector<std::string> replacedObjects(outputModules);
  // keepOld: the object being replaced goes to the versions (not one whose line tables a build patches in place).
  // pieces: a module handed over as pieces (its text empty), whose identity stands for its text's hash, with the attributes
  // forTarget would have written into it (ModulePieces::identity: its definitions' hashes were taken when they were made).
  auto unchangedObject = [&](size_t k, std::string& text, ModulePieces* pieces, const char* level, std::string& hashText, bool keepOld)
  {
    std::string& tail = pieces ? pieces->tail : text;
    if (brokenModule && std::to_string(k) == brokenModule)
      tail += "\ndefine void @kpp.test.broken() {\n  %a = add i32 %b, 1\n  %b = add i32 %a, 1\n  ret void\n}\n";
    if (brokenAsm && std::to_string(k) == brokenAsm)
      tail += "\nmodule asm \"kpp_no_such_instruction\"\n";
    // A module whose text (and optimisation level) did not change keeps its object file. The text is hashed sixteen
    // bytes a step (NameHash): FNV-1a a byte at a time took 1.37 s of CPU over the game's 32 Linux debug modules
    // (1,324 MB, one thread), NameHash 0.32 s (2026-11-29). What follows it is a few bytes: FNV.
    uint64_t h = pieces ? pieces->identity() : NameHash::hash(text.data(), text.size());
    if (pieces)
      for (unsigned char c : attributes)
        h = (h ^ c) * 1099511628211ull;
    for (const char* c = level; *c; ++c)
      h = (h ^ (unsigned char)*c) * 1099511628211ull;
    for (unsigned char c : options.clangFlags + options.profileKey)
      h = (h ^ c) * 1099511628211ull;
    if (!functionSections)
      h = (h ^ 0xff) * 1099511628211ull;
    if (options.viaCpp) // (an object made through C++ is not the one made from the IR, nor one another kpp wrote)
      for (unsigned char c : "via-cpp " + objectcache::stamp(compilerPath()))
        h = (h ^ c) * 1099511628211ull;
    if (tpde) // (TPDE is this kpp's own copy, patched with it: another kpp may compile the same text otherwise)
      for (unsigned char c : "tpde " + objectcache::stamp(compilerPath()))
        h = (h ^ c) * 1099511628211ull;
    if (splitCoff != SplitCoff::Off)
      for (unsigned char c : std::string_view(splitCoff == SplitCoff::Split ? "split-coff" : "split-coff-whole"))
        h = (h ^ c) * 1099511628211ull;
    if (funcletLayoutCheck)
      for (unsigned char c : std::string_view("funclet-layout-check"))
        h = (h ^ c) * 1099511628211ull;
    if (unplacedVariables)
      for (unsigned char c : std::string_view("unplaced-variables"))
        h = (h ^ c) * 1099511628211ull;
    if (placesObjects)
      for (unsigned char c : std::string_view("placed"))
        h = (h ^ c) * 1099511628211ull;
    hashText = std::to_string(h);
    std::error_code ec;
    std::string hashPath = options.exe + "." + std::to_string(k) + ".hash";
    // --verify-incremental (a compile server's build checked against one from scratch, which compares their hash files) of
    // a module handed over as its pieces: its hash file has its text's hash too, written out of the pieces, so that the
    // check compares the texts, and a module whose identity is the last build's while its text is not fails the build
    // (its object would have been kept, silently).
    if (pieces && options.verifyIncremental)
    {
      std::string rendered = wholeTextOf(*pieces, options);
      std::string withText = hashText + " text " + std::to_string(NameHash::hash(rendered.data(), rendered.size()));
      std::string stored = readWholeFile(hashPath);
      if (stored != withText && stored.starts_with(hashText + " text "))
      {
        ++failures;
        std::lock_guard lock(moduleFailuresMutex);
        moduleFailures.push_back({unsigned(k), -2, hashPath, "the object of its last text would have been kept"});
      }
      hashText = withText;
    }
    if (readWholeFile(hashPath) == hashText && std::filesystem::exists(objects[k], ec))
    {
      ++cached;
      return true;
    }
    build.objectsChanged = true; // (until a link takes them: a build that stops at an error leaves them to the next one's)
    // Its object is replaced now (fetched from the shared cache or compiled): its hash file goes first, and the new one is
    // written once the new object is whole, so that a build cut short in between (Ctrl+C, a crash, a compile server that
    // died) leaves no object under another text's hash. Until 2026-12-02 the old hash stayed beside the new object, and
    // the next build of the old text linked the new text's object: a program printed what an edit since undone printed,
    // silently (CI's "an interrupted build", KPP_TEST_STOP_AFTER_OBJECT; seen when ASan killed a compile server).
    std::string oldHash = readWholeFile(hashPath);
    std::filesystem::remove(hashPath, ec);
    // The object it replaces kept with the build's earlier ones (objectversions), and the new text's taken from there when it
    // has one: an edit taken back (or made again) compiled the modules it changes again, the game's instance pieces of 50 MB
    // of text 4 s on Linux (2026-12-07). Each one's time the time it was kept, or taken (an incremental link, link.exe's,
    // takes an object no newer than its last link for one it has).
    std::filesystem::path earlier = versionsDir / objectversions::name(k, hashText, versionsStamp);
    bool hasEarlier = std::filesystem::exists(earlier, ec);
    if ((keepOld || hasEarlier) && !oldHash.empty() && std::filesystem::exists(objects[k], ec))
    {
      std::filesystem::create_directories(versionsDir, ec);
      std::filesystem::path kept = versionsDir / objectversions::name(k, oldHash, versionsStamp);
      std::filesystem::rename(objects[k], kept, ec);
      if (!ec)
      {
        replacedObjects[k] = kept.string();
        std::filesystem::last_write_time(kept, std::filesystem::file_time_type::clock::now(), ec);
        ++versionsKept;
      }
    }
    if (hasEarlier)
    {
      std::filesystem::rename(earlier, objects[k], ec);
      if (!ec)
      {
        std::filesystem::last_write_time(objects[k], std::filesystem::file_time_type::clock::now(), ec);
        if (!ec && writeFile(hashPath, hashText))
        {
          ++cached;
          ++versionHits;
          return true;
        }
      }
    }
    // Another output's object of the same text, flags and compiler (the shared cache), and of the
    // same module number: an object holds its IR file's name (its .file symbol; a release build's
    // bitcode its source file name, which ThinLTO's names of internal functions are made from), so
    // that two modules of one link never share an object, nor one name (their texts alike: modules
    // with nothing in them).
    if (!objectCacheDir.empty())
    {
      std::string rendered = pieces ? wholeTextOf(*pieces, options) : std::string(); // (the cache is keyed by the text: KPP_OBJECT_CACHE alone)
      objectCacheKeys[k] = objectcache::key(pieces ? rendered : text, std::string(level) + " " + objectCacheFlags + " module " + std::to_string(k),
                                            objectCacheCompiler);
      if (objectcache::fetch(objectCacheDir, objectCacheKeys[k], objects[k]) && writeFile(hashPath, hashText))
      {
        ++cached;
        ++sharedHits;
        return true;
      }
    }
    return false;
  };
  // The end of module k's compile, whichever compiler made its object (LLVM's back end in this process
  // or clang), written once for both (J's refactoring list, item 4): a module compiled gets its hash
  // file, so that the next build keeps its object, and goes into the shared cache; one that failed
  // leaves no object (none of an earlier build linked in its place) and is reported with what its
  // compiler said (code: clang's exit code, 0 for the back end's).
  auto moduleCompiled = [&](size_t k, const std::string& hashText)
  {
    if (stopAfterObject && std::string(stopAfterObject) == "1")
    {
      fprintf(stderr, "kpp: KPP_TEST_STOP_AFTER_OBJECT: the build ends after module %zu's object, before its hash file\n", k);
      fflush(stderr);
      std::_Exit(1);
    }
    writeFile(options.exe + "." + std::to_string(k) + ".hash", hashText);
    if (!objectCacheKeys[k].empty())
      objectcache::store(objectCacheDir, objectCacheKeys[k], objects[k]);
  };
  auto moduleFailed = [&](size_t k, int code, const std::string& llPath, std::string said)
  {
    ++failures;
    std::error_code removed;
    std::filesystem::remove(objects[k], removed);
    std::lock_guard lock(moduleFailuresMutex);
    moduleFailures.push_back({unsigned(k), code, llPath, std::move(said)});
  };
  // Module k compiled by LLVM's back end in this process; its text is written next to the executable
  // only when LLVM rejects it, for the report.
  // Module k's text, compiled from pieces alone (its text empty), or both (KPP_KIR=check), by LLVM's back end in this process
  // (backend.cpp: TPDE's from kir where it compiles them); its text, written out of its pieces where it had none, is written
  // next to the executable only when the back end rejects it, for the report.
  auto compileInProcess = [&](size_t k, const std::string& text, const std::string& hashText, const ModulePieces* pieces)
  {
    std::string llPath = options.exe + "." + std::to_string(k) + ".ll";
    std::string object, error;
    BackendOptions backend;
    backend.path = llPath;
    backend.module = unsigned(k);
    backend.functionSections = functionSections || placesObjects;
    backend.tpde = tpde;
    backend.counts = &tpdeCounts;
    backend.splitCoff = splitCoff;
    backend.funcletLayoutCheck = funcletLayoutCheck;
    backend.unplacedVariables = unplacedVariables;
    backend.pieces = pieces && !pieces->head.empty() ? pieces : nullptr;
    backend.attributes = attributes;
    if (backend.pieces)
      backend.wholeText = [&options, pieces] { return wholeTextOf(*pieces, options); };
    bool compiled = compileModule(text, backend, object, error);
    const std::string* written = &object;
#ifdef KPP_WITH_TPDE
    if (std::string why; compiled && placesObjects)
    {
      // (the thread's own memory, which its next object is laid out in too: some megabytes, new to the process each time otherwise)
      static thread_local std::string laidOut;
      nameElfSymbolsWhole(object);
      bool kept = false;
      const ElfRoom room = rebuilt || k >= build.firstEditPiece ? ElfRoom::Edits : k < modules ? ElfRoom::None : ElfRoom::Some;
      if (placeElfObject(object, replacedObjects[k].empty() ? std::string() : readWholeFile(replacedObjects[k]), unsigned(k), room, laidOut, kept, why))
      {
        written = &laidOut;
        objectCacheKeys[k].clear(); // (laid out after this program's edits: no object for another build's)
      }
      else
        kept = false;
      if (!kept && (rebuilt || !why.empty()))
        logBuildNote("module " + std::to_string(k) + "'s functions have new places" + (why.empty() ? "" : ": " + why));
    }
#endif
    if (compiled && !writeFile(objects[k], *written))
      error = "cannot write " + objects[k];
    if (!compiled || !error.empty())
    {
      writeFile(llPath, text.empty() && backend.pieces ? wholeTextOf(*pieces, options) : text); // (the text LLVM rejected, for the report)
      moduleFailed(k, 0, llPath, error);
    }
    else
      moduleCompiled(k, hashText);
  };
  // Streaming (docs/compile-speed.md, "Codegen"): a debug build of several modules whose objects LLVM's back end
  // in this process makes has its program pieces compiled while codegen emits the instances, on
  // backEnd's threads (at normal priority, BackEndPool): codegen hands each over at level 0's barrier
  // (PieceStream). The other modules are compiled once codegen ends, on the same threads.
  std::unique_ptr<BackEndPool> backEnd;
  std::vector<char> handedOver(outputModules);
  // What each program piece handed over found, its hash file's text and its object, for a build that fails: it leaves the
  // objects as it found them (below, at `stop`).
  struct Found
  {
    std::string hash;
    bool object = false;
    std::filesystem::file_time_type time;
  };
  std::vector<Found> streamedFound(outputModules);
  if (!rebuilt)
  {
    build.retiredCodegen = std::move(build.codegen);
    // (--check writes nothing: no IR assembled despite errors, so that a server keeps its session across them)
    bool despiteErrors = options.keepGoing && !options.check;
    PieceStream stream;
    // (Not in a build the checker's errors fail already, --keep-going aside: it compiles no object, as a
    // server's build that follows its kept session compiles none; a streamed piece's object was written
    // and --verify-incremental found the two builds' outputs different.)
    // (Nor with --emit-asm, which compiles each module's text again once the build has.)
    if (inProcess && outputModules != modules && !options.exe.empty() && options.emitLLVM.empty() && options.emitAsm.empty() && !options.check &&
        (options.keepGoing || !global.hasCheckerErrors()))
    {
      backEnd = std::make_unique<BackEndPool>(options.threads, std::max(1u, options.threads / 2)); // (half of them while codegen runs: BackEndPool)
      stream.piece = [&](unsigned k, std::string&& text, ModulePieces* pieces)
      {
        if (!handedOver[k])
        {
          Found& found = streamedFound[k];
          found.hash = readWholeFile(options.exe + "." + std::to_string(k) + ".hash");
          std::error_code ec;
          found.time = std::filesystem::last_write_time(objects[k], ec);
          found.object = !ec;
        }
        handedOver[k] = 1;
        size_t weight = pieces ? pieces->size() : text.size(); // (the largest first: BackEndPool)
        std::shared_ptr<ModulePieces> kept = pieces ? std::make_shared<ModulePieces>(std::move(*pieces)) : nullptr;
        backEnd->push([&, k, text = std::move(text), kept]() mutable
        {
          std::string hashText;
          if (textForTarget && !text.empty())
            forTarget(text, options);
          if (!unchangedObject(k, text, text.empty() ? kept.get() : nullptr, level, hashText, true))
            compileInProcess(k, text, hashText, kept.get());
        }, true, weight);
      };
    }
    // --debug-info: the sources the driver generated (the test runner's `<tests>.kpp`, not `<config>`) written beside the
    // executable, in kpp-generated\NAME (not NAME.something, which a script's `Remove-Item NAME.*` would meet), so that
    // the debug information names files that exist: a stack trace showed `C:\Factorio\<tests>.kpp(787): __kppRunWhole`
    // (kovarex, 2026-11-22). A file already holding the text is left as it is.
    std::string generatedSources;
    if (options.debugInfo && !options.exe.empty() && !options.check)
    {
      std::filesystem::path exe(options.exe);
      std::string directory = std::filesystem::absolute(exe.parent_path() / "kpp-generated" / exe.stem()).string();
      for (const std::unique_ptr<ParsedFile>& p : parsed)
        if (isGeneratedSource(p->path))
        {
          std::error_code ec;
          if (generatedSources.empty())
            std::filesystem::create_directories(directory, ec);
          generatedSources = directory;
          std::string file = generatedSourceFile(directory, p->path);
          if (readWholeFile(file) != p->text && !writeFile(file, std::string(p->text)))
            fprintf(stderr, "warning: cannot write %s, which the debug information names\n", file.c_str());
        }
    }
    CodegenOptions codegenOptions{.debug = options.debug,
                                  .moduleCount = modules,
                                  .despiteErrors = despiteErrors,
                                  .threads = options.codegenThreads ? options.codegenThreads : options.threads,
                                  .stubMissing = despiteErrors && options.stubMissing,
                                  .inlineTrivial = !options.noInline && !options.coverage, // (an inlined body would be counted as its caller's)
                                  .sanitizeUndefined = options.sanitizeUndefined,
                                  .sanitizeOverflow = options.sanitizeOverflow,
                                  .sanitizeThread = options.sanitizeThread,
                                  .sanitizeAddress = options.sanitizeAddress,
                                  .coverage = options.coverage,
                                  .debugInfo = options.debugInfo,
                                  .generatedSources = generatedSources,
                                  .target = &options.target,
                                  .optimize = options.optimize != 0, // (resolved to 0 or 1 by now)
                                  .assemble = !options.check, // (a check writes nothing: no module text, CodegenOptions::assemble)
                                  .editPieces = editPieces ? edits : std::vector<std::string>(),
                                  .fileModules = servingBuild() ? &division : nullptr,
                                  .foldInstances = !options.noFold && !options.viaCpp, // (C++'s compiler gets each instance)
                                  .form = moduleFormFor(options, tpde)};
    global.forgetUsedCopies(); // (a compile server's earlier builds': what this generation uses counts)
    // qualifiednameof's alias table, made beside the emission's start, where its first asker made it while the other emitters
    // that asked waited. Not where the emitters record what each function read (a compile server's: the first asker's).
    struct AliasNames
    {
      std::thread thread;
      ~AliasNames()
      {
        if (thread.joinable())
          thread.join();
      }
    } aliasNames;
    if (!GlobalScope::recordsDependencies())
      aliasNames.thread = std::thread([&global] { global.prepareAliasNames(); });
    cg = generateLLVM(parsed, global, symbols, codegenOptions, servingBuild() ? &build.codegen : nullptr, backEnd ? &stream : nullptr);
    cg.changedModules.clear();
    if (backEnd)
      backEnd->codegenEnded();
  }
  double t = seconds(Clock::now() - start);
  // Errors assemble no module, nor does a check; a session kept across them keeps the sizes of the modules the last
  // build without errors assembled (it assembles the others once the errors are gone: all of them after a build in full).
  if (cg.modules.empty() && (cg.failed() || options.check) && build.codegen)
  {
    if (!rebuilt)
      build.moduleBytes.assign(outputModules, 0);
    else if (build.moduleBytes.size() < outputModules)
      build.moduleBytes.resize(outputModules, 0); // (an edit piece added)
  }
  else if (rebuilt && build.moduleBytes.size() < cg.modules.size())
    build.moduleBytes.resize(cg.modules.size(), 0); // (an edit piece added: the others keep their sizes)
  else if (build.moduleBytes.size() != cg.modules.size())
    build.moduleBytes.assign(cg.modules.size(), 0);
  size_t irBytes = cg.ir.size();
  // (a module handed over as pieces: theirs, the size of its text)
  auto handedBytes = [&](size_t k) { return k < cg.pieces.size() && !cg.pieces[k].head.empty() ? cg.pieces[k].size() : cg.modules[k].size(); };
  for (size_t k = 0; k < cg.modules.size(); ++k)
  {
    if (cg.changedModules.empty() || cg.changedModules[k])
      build.moduleBytes[k] = handedBytes(k);
    irBytes += build.moduleBytes[k];
  }
  report("codegen: %.3f s, %zu functions, %zu structs, %zu bytes of IR in %zu module(s)\n", t, cg.functions, cg.structs, irBytes,
         std::max<size_t>(1, cg.modules.size()));
  if (cg.folded)
    report("fold:    %zu instances are aliases of another whose code is theirs (%.3f s; --no-fold compiles each)\n", cg.folded, cg.foldSeconds);
  if (options.keepGoing && options.stubMissing && !options.check)
    printf("stubs: %zu functions left out are stubs that abort when called (--stub-missing)\n", cg.stubs);
  // The checker's errors first, then codegen's: a failure of codegen that follows from one of them (one it
  // could not tell from its own) reads after its cause (2026-11-17, kovarex: "codegen does not support a member
  // access on a non-class object" came before "E has no member 'str'").
  std::unordered_set<std::string> said;
  size_t checkerErrors = reportCheckerErrors(global, true, cg.instanceAssertsChecked, &said, cg.errors);
  // (a compile server's rebuild: the class instances it checked, those made since the last build unless an edit could change what
  // the others' checks say, GlobalScope::forgetInstanceChecks)
  if (rebuilt)
    logBuildNote("checks: " + std::to_string(global.instancesChecked() - build.instancesCheckedBefore) + " class instance(s) checked");
  // A failure in the test runner's own text (`<tests>.kpp`) beside the checker's errors follows from one of them: its
  // __kppEqual given a check's operands that no operator compares, which the checker reported at the check
  // (2026-11-21, kovarex: "the <tests>.kpp is weird").
  std::string runner = std::string(testRunnerPath) + ":";
  // One that says again, of the function it is in (`... (in main())`), what the checker said of that place: an ambiguous
  // construction in whatever words.
  auto lineOf = [](const std::string& e) { return e.substr(0, e.find(": error: ")); };
  std::unordered_set<std::string> saidLines;
  for (const std::string& e : said)
    saidLines.insert(lineOf(e));
  auto repeats = [&](const std::string& e)
  {
    const size_t function = e.rfind(" (in ");
    return (function != std::string::npos && said.count(e.substr(0, function)) != 0) ||
           (e.find(ambiguousConstruction) != std::string::npos && saidLines.count(lineOf(e)) != 0);
  };
  for (const std::string& e : cg.errors)
    if (!checkerErrors || (e.compare(0, runner.size(), runner) != 0 && !repeats(e)))
      fprintf(stderr, "%s\n", global.withAliasNames(e).c_str());
  if (!cg.errors.empty())
    codegenExit = 1;
  // A debugValue() the debugger cannot compute is the build's error, in every build and the language
  // server's check (docs/debugging.md, "debugValue").
  for (const std::string& error : debugValueErrors(global, symbols, cg.debugValueClasses, options.threads))
  {
    fprintf(stderr, "%s\n", global.withAliasNames(error).c_str());
    codegenExit = 1;
  }
  reportAccessWarnings(build);
  reportReturnCopyWarnings(build);
  reportPassWarnings(options);
  if (!options.implicitUses.empty())
  {
    std::vector<ParsedFile*> files;
    for (const std::unique_ptr<ParsedFile>& p : build.parsed)
      files.push_back(p.get());
    std::string text;
    for (const std::string& line : global.implicitUses(files))
      text += line + "\n";
    if (options.implicitUses == "-")
      fputs(text.c_str(), stderr); // (`-`: with the warnings, as a snippet reads them)
    else if (FILE* out = fopen(options.implicitUses.c_str(), "wb"))
    {
      fwrite(text.data(), 1, text.size(), out);
      fclose(out);
    }
    else
      fprintf(stderr, "error: cannot write %s (--implicit-uses)\n", options.implicitUses.c_str());
  }
  if (options.check)
    return; // the errors are all it is for
  std::string clang = clangPath();
  // --toolchain xcode (design.md, "Xcode's tools for what is not kpp code"): a Mac's, for a macOS target.
  // Its link is Apple's linker's. A release build's ThinLTO is then finished by that linker's own LLVM,
  // which reads the bitcode kpp's clang wrote as long as it is no older than kpp's (Xcode 16.4's read LLVM
  // 19.1.7's, CI's Mac, 2026-11-25); one that cannot says so at the link. --lto full and --via-cpp are not
  // tried with it yet: errors, said before anything compiles.
  if (xcodeToolchain())
  {
    const char* problem = !options.target.mac() ? "builds for macOS (--target macos, macos-x64), not for"
                          : fullLTO            ? "does not build with --lto full yet (--lto thin, the default, does): not"
                          : options.viaCpp     ? "does not build through C++ yet (--via-cpp): not"
                                               : nullptr;
    if (problem)
    {
      fprintf(stderr, "error: --toolchain xcode %s %s\n", problem, options.target.name.c_str());
      codegenExit = 1;
      return;
    }
  }
  // --emit-asm FILE (docs/build.md, "The assembly of a build"): the assembly of the code this build links, beside the
  // build. A build whose modules are compiled to objects compiles each module's text once more, to assembly, with the
  // flags of its object. One whose code the link generates (ThinLTO, --lto full) links once more, lld writing each
  // LTO module's assembly in place of the executable, without ThinLTO's cache (whose entries are objects). The pieces
  // (EXE.emit-asm.s...) are then made the one file. Nothing of it runs without the option.
  const bool emitAsm = !options.emitAsm.empty();
  const bool asmFromLink = emitAsm && (fullLTO || (thinLTO && !cg.modules.empty()));
  const std::string asmPiece = options.exe + ".emit-asm.s", asmCommandPath = options.exe + ".emit-asm.command";
  if (asmFromLink && (options.target.mac() || xcodeToolchain()))
  {
    fprintf(stderr, "error: --emit-asm: an optimized build for %s generates its code in the link, and neither ld64.lld nor Apple's "
                    "linker writes assembly; --no-optimize builds have it\n",
            options.target.name.c_str());
    codegenExit = 1;
    return;
  }
  auto asmDone = [&]
  {
    std::string error;
    if (joinEmittedAssembly(options.exe, options.emitAsm, error))
      return true;
    fprintf(stderr, "error: --emit-asm %s: %s\n", options.emitAsm.c_str(), error.c_str());
    codegenExit = 1;
    return false;
  };
  // The link that writes assembly: run once the build's own link has (its inputs are that link's), by kpp's project
  // build under --defer-link.
  auto asmLink = [&](const std::string& command)
  {
    if (options.deferLink)
    {
      if (!writeFile(asmCommandPath, command))
        codegenExit = 1;
      return;
    }
    if (codegenExit)
      return;
    if (int rc = host::shell(command); rc != 0)
    {
      fprintf(stderr, "error: --emit-asm %s: the link that writes the assembly failed (exit %d); its messages are above\n", options.emitAsm.c_str(), rc);
      codegenExit = 1;
      return;
    }
    asmDone();
  };
  if (emitAsm)
  {
    std::error_code ec;
    std::filesystem::remove(asmCommandPath, ec);
    clearEmittedAssembly(options.exe);
  }
  const std::string asmLinkFlag = options.target.msvc() ? "-Wl,/lldemit:asm" : "-Wl,--lto-emit-asm";
  report("toolchain: %s (%s, %s: links with %s)\n", clang.c_str(),
         bundledToolchain()        ? "bundled"
         : getenv("KPP_CLANG")     ? "KPP_CLANG"
         : hostTarget().windows()  ? "Visual Studio's"
                                   : "the system's", // (the clang on PATH off Windows: selectToolchain's systemClang)
         options.target.name.c_str(),
         xcodeToolchain() ? ("Apple's linker through " + platformClangPath()).c_str()
         : !options.target.msvc() ? "lld" : bundledToolchain() || options.optimize ? "lld-link" : "link.exe");
  // --keep-going: the errors stay reported (and the exit code), but what was emitted is compiled and
  // linked; the functions errors left out are listed next to the executable for the link's report.
  bool stop = codegenExit && !options.keepGoing;
  // A build that fails leaves the objects as it found them: a program piece compiled at the barrier (or taken from the
  // versions or the shared cache) has its object kept with the build's earlier ones, where the next build of its text
  // takes it, and the object and hash file it replaced put back. A compile server's build that keeps its session across
  // the errors compiles nothing, and so a build from scratch is the same. (Until 2026-12-13 one from scratch left the
  // pieces it had compiled when codegen failed, and on Windows, where kpp's own back end compiles them at the barrier,
  // --verify-incremental said "what it wrote differs" of a server's first edit that typed an error into an instance:
  // the edited file's program piece of its own made a new text of the piece that had held its functions. Spec
  // kpp/server_instance_error_notes_after_an_edit_above_their_requesters.)
  if (stop && backEnd)
  {
    backEnd.reset(); // (what it had not started dropped, the rest ended)
    for (size_t k = 0; k < outputModules; ++k)
    {
      if (!handedOver[k])
        continue;
      const Found& found = streamedFound[k];
      const std::string hashPath = options.exe + "." + std::to_string(k) + ".hash";
      const std::string now = readWholeFile(hashPath);
      if (now == found.hash)
        continue; // (not started, its object kept, or one of its text taken where it had none)
      std::error_code ec;
      std::filesystem::remove(hashPath, ec);
      if (!now.empty() && std::filesystem::exists(objects[k], ec))
      {
        std::filesystem::create_directories(versionsDir, ec);
        std::filesystem::rename(objects[k], versionsDir / objectversions::name(k, now, versionsStamp), ec);
      }
      std::filesystem::remove(objects[k], ec);
      if (found.hash.empty())
        continue;
      std::filesystem::path replaced = versionsDir / objectversions::name(k, found.hash, versionsStamp);
      if (found.object && std::filesystem::exists(replaced, ec))
      {
        std::filesystem::rename(replaced, objects[k], ec);
        if (!ec)
          std::filesystem::last_write_time(objects[k], found.time, ec);
      }
      writeFile(hashPath, found.hash);
    }
  }
  if (options.keepGoing && !cg.failedFunctions.empty() && !options.exe.empty())
  {
    std::string list;
    for (const std::string& name : cg.failedFunctions)
      list += name + "\n";
    writeFile(options.exe + ".failed-functions.txt", list);
  }
  // --debug-info for Visual Studio: the .natvis that shows the library's values (a String's text, a
  // Vector's elements), linked into the PDB by linkFlags' /NATVIS (docs/debugging.md, "Values in
  // Visual Studio"), for the MSVC target and windows-gnu alike (both write a PDB). A rule a library
  // change broke is left out with a warning. It is made once the modules are with the back end (below), not
  // before: that was 0.08 to 0.12 s of the game's build on one thread while LLVM's threads waited for the modules.
  auto writeNatvis = [&]
  {
    if (!options.debugInfo || !options.target.windows() || options.exe.empty())
      return;
    std::vector<ParsedFile*> files;
    for (const std::unique_ptr<ParsedFile>& p : parsed)
      files.push_back(p.get());
    std::vector<std::string> problems;
    std::string natvis = makeNatvis(files, global, symbols, cg.debugClasses ? *cg.debugClasses : std::vector<DebugClass>(), problems);
    for (const std::string& problem : problems)
      fprintf(stderr, "warning: natvis: %s\n", problem.c_str());
    if (readWholeFile(natvisPath(options)) != natvis)
      build.objectsChanged = true; // (the link takes it as it does an object)
    if (!writeFile(natvisPath(options), natvis))
      fprintf(stderr, "error: cannot write %s\n", natvisPath(options).c_str());
    // The program's own .natvis files, one path a line, for what cannot read them out of the PDB: Visual
    // Studio's kpp evaluator (docs/debugging.md, "this in the watch window").
    std::string list;
    for (const std::string& file : options.natvisFiles)
      list += std::filesystem::absolute(file).string() + "\n";
    if (!writeFile(natvisPath(options) + "-files", list))
      fprintf(stderr, "error: cannot write %s-files\n", natvisPath(options).c_str());
  };
  if (cg.modules.empty())
  {
    writeNatvis();
    std::string llPath = options.emitLLVM.empty() ? options.exe + ".ll" : options.emitLLVM;
    forTarget(cg.ir, options);
    if (!writeFile(llPath, cg.ir) || options.exe.empty() || stop)
      return;
    placeSanitizerRuntime(options);
    // --via-cpp: the program as one C++ translation unit (EXE.cpp), compiled and linked with the C++ runtime.
    std::string source = "\"" + llPath + "\"";
    if (options.viaCpp)
    {
      std::string cppPath = options.exe + ".cpp", cpp, error;
      if (!writeCppModule(cg.ir, CppWriterOptions{llPath, 0}, cpp, error) || !writeFile(cppPath, cpp))
      {
        fprintf(stderr, "%s: error: %s\n", llPath.c_str(), error.empty() ? ("cannot write " + cppPath).c_str() : error.c_str());
        codegenExit = 1;
        return;
      }
      source = cppCompileFlags() + (options.debugInfo ? cppDebugFlags(options) : std::string()) + " \"" + cppPath + "\" -x none" + cppLinkFlags(options);
    }
    // (with a profile, what clang says of the functions that changed since, as a module's compile below says it)
    const std::string said = options.profileUse.empty() || options.deferLink ? std::string() : options.exe + ".clang.txt";
    const std::string saying = said.empty() ? std::string() : " 2> \"" + said + "\"";
    std::string command = "\"" + clang + "\" " + level + targetFlags(options) + " " + compileFlags + " " + options.clangFlags + " " + source + " -o \"" + options.exe + "\" " +
                          (fullLTO ? "-fuse-ld=lld " + ltoLinkFlags(options) + " " : std::string()) + linkFlags(options, wideEntry(parsed, symbols, options.target)) +
                          saying + splitDebugInfoCommand(options);
    // --toolchain xcode: the module compiled by kpp's clang into an object, which Xcode's clang links (two
    // commands: the one above would link through kpp's clang).
    if (xcodeToolchain())
      command = "\"" + clang + "\" " + level + targetFlags(options) + " " + compileFlags + " " + options.clangFlags + " -c " + source + " -o \"" + options.exe + ".o\"" + saying + " && \"" +
                platformClangPath() + "\" \"" + options.exe + ".o\" -o \"" + options.exe + "\" " + linkFlags(options, wideEntry(parsed, symbols, options.target));
    // --emit-asm: the module compiled to assembly as the command above compiles it, or, when the link generates its
    // code (--lto full), that link writing assembly.
    std::string asmCommand = "\"" + clang + "\" " + level + targetFlags(options) + " " + compileFlags + " " + options.clangFlags + " " + source;
    if (asmFromLink)
      asmCommand += " -o \"" + asmPiece + "\" -fuse-ld=lld " + ltoLinkFlags(options) + " " + asmLinkFlag + " " + linkFlags(options, wideEntry(parsed, symbols, options.target));
    else
      asmCommand += " -S -o \"" + asmPiece + "\"";
    if (emitAsm && !asmFromLink && (host::shell(asmCommand) != 0 || !asmDone()))
    {
      fprintf(stderr, "%s: error: --emit-asm: clang wrote no assembly; its messages are above\n", llPath.c_str());
      codegenExit = 1;
      return;
    }
    if (options.deferLink) // (one module: its compile goes with the link)
    {
      deferLinkCommand(options, linkTemporaryFolder(options) + command);
      if (asmFromLink)
        asmLink(asmCommand);
      report("clang:   deferred with the link\n");
      return;
    }
    start = Clock::now();
    int rc = host::shell(linkTemporaryFolder(options) + command);
    report("clang:   %.3f s (%s, exit %d)\n", seconds(Clock::now() - start), level, rc);
    if (!said.empty())
    {
      std::error_code removed;
      fputs(withoutProfileChanges(readWholeFile(said)).c_str(), stderr);
      reportProfile(options, {{llPath, said}});
      std::filesystem::remove(said, removed);
    }
    if (rc != 0)
    {
      fprintf(stderr, "%s: error: clang failed (exit %d); its messages are above\n", llPath.c_str(), rc); // (whatever --quiet says)
      codegenExit = 1;
    }
    if (asmFromLink)
      asmLink(asmCommand);
    return;
  }
  if (stop)
  {
    writeNatvis();
    // What this build assembled is assembled again by the next, its objects compiled then (codegen's own
    // errors assembled nothing: the session has them; a build in full's modules are all new).
    if (build.codegen && (!rebuilt || std::count(cg.changedModules.begin(), cg.changedModules.end(), true)))
    {
      unassembledAgain(*build.codegen, rebuilt ? cg.changedModules : std::vector<bool>{});
      // One among them without an object (an edit piece that this build added; every one after a server's first build) is one that no build
      // assembled yet, as a piece a build with codegen's own errors added: the next build assembles and compiles it, where its missing
      // object made codegen run in full (BodyGraft; specs kpp/server_file_first_edited_by_a_build_with_an_error_is_incremental_once_fixed,
      // kpp/server_first_build_with_an_error_of_the_checker_keeps_its_code).
      for (size_t k = 0; k < build.moduleBytes.size() && k < objects.size(); ++k)
      {
        std::error_code ec;
        if (!rebuilt || (k < cg.changedModules.size() && cg.changedModules[k] &&
                         (!std::filesystem::exists(objects[k], ec) || !std::filesystem::exists(options.exe + "." + std::to_string(k) + ".hash", ec))))
          build.moduleBytes[k] = 0;
      }
    }
    return; // (backEnd drops what it has not started)
  }
  start = Clock::now();
  // Room in the executable for the functions of the files that the next builds edit, so that a link in place has a place for each
  // file's first ones too: beside the edit pieces there are, empty ones, 8 or a multiple of it with them, no more than there are files.
  std::vector<std::string> rooms;
#ifdef KPP_WITH_TPDE
  if (placesObjects && pieceModules != modules && !options.exe.empty() && options.emitLLVM.empty())
  {
    const std::string library = options.libraryRoot.string();
    const size_t files = size_t(std::count_if(parsed.begin(), parsed.end(), [&](const std::unique_ptr<ParsedFile>& file)
    {
      return !file->isImported && (library.empty() || !file->path.starts_with(library));
    }));
    rooms.resize(std::max(edits.size(), std::min(files, std::max<size_t>(8, (edits.size() + 7) / 8 * 8))) - edits.size());
    parallelFor(rooms.size(), options.threads, [&](size_t i)
    {
      const size_t k = outputModules + i;
      rooms[i] = options.exe + "." + std::to_string(k) + ".o";
      const std::string text = roomText(options, k), hashPath = options.exe + "." + std::to_string(k) + ".hash";
      const std::string hashText = "room " + std::to_string(NameHash::hash(text.data(), text.size())) + " " + objectcache::stamp(compilerPath());
      std::error_code ec;
      if (readWholeFile(hashPath) == hashText && std::filesystem::exists(rooms[i], ec))
        return;
      std::filesystem::remove(hashPath, ec);
      BackendOptions backend;
      backend.path = options.exe + "." + std::to_string(k) + ".ll";
      backend.module = unsigned(k);
      backend.tpde = true;
      std::string object, laidOut, error;
      bool kept = false;
      if (!compileModule(text, backend, object, error) || !placeElfObject(object, {}, unsigned(k), ElfRoom::File, laidOut, kept, error) || !writeFile(rooms[i], laidOut) ||
          !writeFile(hashPath, hashText))
        moduleFailed(k, 0, backend.path, error);
    });
  }
#endif
  // The link's arguments, which go through a response file (64 objects' paths do not fit a command line):
  // the objects' lines, and the lines after them.
  struct LinkLines
  {
    std::string objects, flags;
  };
  // (asmOnly: --emit-asm's link, which writes the LTO modules' assembly as output's pieces; inParts: the lines of a ThinLTO link
  // that kpp runs in parts, without lld's own cache)
  auto linkLines = [&](const std::string& output = std::string(), bool asmOnly = false, bool inParts = false)
  {
    LinkLines lines;
    for (const std::string& o : objects)
    {
      std::error_code ec;
      if (options.keepGoing && !std::filesystem::exists(o, ec))
        continue; // a module clang rejected (--keep-going): the link reports what it would have defined
      lines.objects += "\"" + slashes(o) + "\"\n";
    }
    for (const std::string& room : rooms)
      lines.objects += "\"" + slashes(room) + "\"\n";
    std::string& response = lines.flags;
    if (options.viaCpp)
      for (const std::string& flag : splitFlags(cppLinkFlags(options)))
        response += "\"" + slashes(flag) + "\"\n";
    response += "-o \"" + slashes(output.empty() ? options.exe : output) + "\"\n";
    if (asmOnly)
      response += asmLinkFlag + "\n-fuse-ld=lld\n" + (thinLTO ? "-flto=thin\n" : "-flto\n") + optLevel + "\n" +
                  (thinLTO ? (options.target.msvc() ? "-Wl,/opt:lldltojobs=" : "-Wl,--thinlto-jobs=") + std::to_string(std::max(1u, options.threads)) + "\n" : std::string());
    else if (thinLTO)
    {
      // lld runs the ThinLTO back ends on the compiler's threads, and keeps their results for the
      // modules that did not change (the cache next to the executable), where kpp does not (BackEnds.cpp).
      // (--toolchain xcode: Apple's linker finishes it, with its own cache option and its own count of threads)
      response += std::string(xcodeToolchain() ? "" : "-fuse-ld=lld\n") + "-flto=thin\n" + optLevel + "\n";
      if (inParts)
        ;
      else if (xcodeToolchain())
        response += "\"-Wl,-cache_path_lto," + slashes(options.exe) + ".ltocache\"\n";
      else if (options.target.msvc())
      {
        response += "-Wl,/opt:lldltojobs=" + std::to_string(std::max(1u, options.threads)) + "\n";
        response += "\"-Wl,/lldltocache:" + slashes(options.exe) + ".ltocache\"\n";
      }
      else
      {
        // (ld64.lld names its cache -cache_path_lto)
        response += "-Wl,--thinlto-jobs=" + std::to_string(std::max(1u, options.threads)) + "\n";
        response += options.target.mac() ? "\"-Wl,-cache_path_lto," + slashes(options.exe) + ".ltocache\"\n"
                                         : "\"-Wl,--thinlto-cache-dir=" + slashes(options.exe) + ".ltocache\"\n";
      }
    }
    else if (fullLTO)
      response += "-fuse-ld=lld\n-flto\n" + optLevel + "\n";
    for (const std::string& flag : splitFlags(ltoLinkFlags(options)))
      response += flag + "\n";
    placeSanitizerRuntime(options);
    response += linkFlagLines();
    return lines;
  };
  // An MSVC link that is no LTO's runs link.exe directly (directLinkCommand). Its command is asked for now, on
  // a thread of its own beside the back end: the answer kept beside the executable is gone in a clean build, and
  // clang's driver took 0.07 to 0.09 s of the game's after the back end to give it again, with nothing else
  // running. (Not under --keep-going, whose link leaves out the object of a module clang rejects: asked then.)
  const bool directLink = options.target.msvc() && !thinLTO && !fullLTO && !bundledToolchain();
  struct LinkAsk
  {
    ~LinkAsk() { wait(); }
    void wait()
    {
      if (thread.joinable())
        thread.join();
    }
    std::thread thread;
    bool asked = false;
    LinkLines lines;
    std::string command; // (the thread's, read once it is joined)
  } linkAsk;
  if (directLink && !options.keepGoing)
  {
    linkAsk.lines = linkLines();
    linkAsk.asked = true;
    linkAsk.thread = std::thread([&linkAsk, clang, exe = options.exe] { linkAsk.command = directLinkCommand(clang, exe, linkAsk.lines.objects, linkAsk.lines.flags); });
  }
  // Output module k's object: the last build's when rebuildLLVM did not assemble it again or its hash
  // file has its text, else compiled (by LLVM's back end in this process, or by clang).
  // --verify-incremental: module k's object, its line tables patched, against its compile from the same .ll (whose name the
  // object holds), all but the COFF header's time stamp: one that differs is an error of the build (the server's check reports
  // the difference in what it printed), and the compiled object is taken.
  auto verifyPatched = [&](size_t k)
  {
    std::string llPath = options.exe + "." + std::to_string(k) + ".ll", patched, compiled, error;
    if (inProcess)
    {
      BackendOptions backend;
      backend.path = llPath;
      backend.module = unsigned(k);
      backend.functionSections = functionSections;
      if (!compileModule(cg.modules[k], backend, compiled, error))
        return;
    }
    else
    {
      std::string checkPath = objects[k] + ".verify.o";
      if (!writeFile(llPath, cg.modules[k]))
        return;
      std::string command = "\"" + clang + "\" " + level + targetFlags(options) + " " + compileFlags + " " + options.clangFlags + " -c \"" + llPath + "\" -o \"" +
                            checkPath + "\"";
      bool made = host::shell(command) == 0 && readFile(checkPath, compiled);
      std::error_code ec;
      std::filesystem::remove(checkPath, ec);
      if (!made)
        return;
    }
    if (!readFile(objects[k], patched))
      return;
    std::string written = compiled;
    if (patched.size() >= 8 && compiled.size() >= 8)
    {
      memset(patched.data() + 4, 0, 4);
      memset(compiled.data() + 4, 0, 4);
    }
    if (patched != compiled)
    {
      fprintf(stderr, "kpp: --verify-incremental: module %zu's object, its line tables patched, is not what its compile gives\n", k);
      writeFile(objects[k], written);
    }
  };
  // A module handed over as its pieces lets them go once its object is done, on the thread that did it: they hold the last
  // reference to most definitions' texts (codegen's own went at assembly), which the build's end would otherwise free one
  // after another, before the link.
  struct ReleasePieces
  {
    std::vector<ModulePieces>& pieces;
    size_t k;
    ~ReleasePieces()
    {
      if (k < pieces.size())
        pieces[k] = ModulePieces();
    }
  };
  auto compileEnd = [&](size_t k)
  {
    ReleasePieces release{cg.pieces, k};
    if (!cg.changedModules.empty() && !cg.changedModules[k])
    {
      ++cached; // not assembled again: its text and object are the last build's (checked before rebuildLLVM ran)
      return;
    }
    std::string hashText;
    ModulePieces* pieces = k < cg.pieces.size() && !cg.pieces[k].head.empty() ? &cg.pieces[k] : nullptr;
    if (textForTarget && !cg.modules[k].empty())
      forTarget(cg.modules[k], options); // (before its hash: an object made without them is made again)
    // A text that changed only in its lines (an edit moved them: debug lines, assert lines): the kept object's line tables and
    // assert lines patched, as the edit's line maps say (kovarex, 2026-11-10), its hash file written once it is.
    const bool patchable = k < cg.linesOnlyModules.size() && cg.linesOnlyModules[k] && !build.lineMaps.empty() && options.target.windows() && !options.viaCpp;
    if (unchangedObject(k, cg.modules[k], cg.modules[k].empty() ? pieces : nullptr, level, hashText, !patchable))
      return;
    if (patchable)
    {
      std::string hashPath = options.exe + "." + std::to_string(k) + ".hash", why;
      std::error_code ec;
      std::filesystem::remove(hashPath, ec); // (patched halfway, the object is never taken for the old text's)
      if (patchLineTables(objects[k], build.lineMaps, why) && writeFile(hashPath, hashText))
      {
        if (options.verifyIncremental)
          verifyPatched(k);
        ++patchedObjects;
        ++cached;
        return;
      }
      logBuildNote("module " + std::to_string(k) + "'s line tables not patched (" + why + "): compiled");
    }
    if (inProcess)
    {
      compileInProcess(k, cg.modules[k], hashText, pieces);
      return;
    }
    std::string llPath = options.exe + "." + std::to_string(k) + ".ll";
    if (!writeFile(llPath, cg.modules[k]))
    {
      ++failures;
      return;
    }
    // clang's messages go to a file of the module's, printed with the failure below (32 clangs
    // writing to one stderr at once interleave).
    std::string errPath = options.exe + "." + std::to_string(k) + ".clang.txt";
    // --via-cpp: the module written as C++ beside its IR (EXE.k.cpp), and that compiled; what the writer does not
    // translate fails the module with its name, as a module clang rejects does.
    std::string source = llPath;
    if (options.viaCpp)
    {
      source = options.exe + "." + std::to_string(k) + ".cpp";
      std::string cpp, error;
      auto writing = Clock::now();
      bool written = writeCppModule(cg.modules[k], CppWriterOptions{llPath, unsigned(k)}, cpp, error);
      cppMicroseconds += uint64_t(seconds(Clock::now() - writing) * 1e6);
      cppBytes += cpp.size();
      if (!written || !writeFile(source, cpp))
      {
        moduleFailed(k, -1, llPath, error.empty() ? "cannot write " + source : error);
        return;
      }
    }
    std::string command = "\"" + clang + "\" " + level + targetFlags(options) + " " + compileFlags + " " + options.clangFlags + (options.viaCpp ? " " + cppCompileFlags() + (options.debugInfo ? cppDebugFlags(options) : std::string()) : std::string()) +
                          " -c \"" + source + "\" -o \"" + objects[k] + "\" 2> \"" + errPath + "\"";
    if (int rc = host::shell(command); rc != 0)
      moduleFailed(k, rc, source, readWholeFile(errPath));
    else
    {
      std::error_code removed;
      if (options.profileUse.empty()) // (with a profile kept for reportProfile, which reads an unchanged module's too)
        std::filesystem::remove(errPath, removed); // (-w: nothing else in it)
      moduleCompiled(k, hashText);
    }
  };
  if (backEnd)
  {
    // Step 4's P2: the modules the stream did not compile, on its threads. A program piece it was
    // handed that the end assembled otherwise (CodegenResult::streamed) is compiled after the stream's
    // compile of it: both write its object.
    std::vector<size_t> again;
    for (size_t k = 0; k < cg.modules.size(); ++k)
      if (k < cg.streamed.size() && cg.streamed[k])
      {
        if (k < cg.pieces.size())
          backEnd->push([&, k] { cg.pieces[k] = ModulePieces(); }, false, 0); // (the end's pieces of the one compiled: ReleasePieces)
        continue;
      }
      else if (handedOver[k])
        again.push_back(k);
      else
        backEnd->push([&, k] { compileEnd(k); }, false, handedBytes(k));
    writeNatvis(); // (while they compile)
    if (!again.empty())
    {
      backEnd->waitStreamed();
      {
        // (Its streamed compile's failure is not the build's: the end's text is compiled now.)
        std::lock_guard lock(moduleFailuresMutex);
        for (size_t k : again)
          for (auto f = moduleFailures.begin(); f != moduleFailures.end();)
            if (f->module == k)
            {
              f = moduleFailures.erase(f);
              --failures;
            }
            else
              ++f;
      }
      for (size_t k : again)
        backEnd->push([&, k] { compileEnd(k); }, false, handedBytes(k));
    }
    backEnd->wait();
  }
  else
  {
    writeNatvis();
    parallelFor(cg.modules.size(), options.threads, compileEnd);
  }
  double compileTime = seconds(Clock::now() - start);
  // --via-cpp: what the writing itself took, apart from the C++ compiler (both are in the clang line's time).
  if (options.viaCpp)
    report("cpp:     %.3f s of thread time writing %.1f MB of C++ (%u threads)\n", double(cppMicroseconds.load()) / 1e6, double(cppBytes.load()) / 1048576.0, options.threads);
  if (int patched = patchedObjects.load())
    logBuildNote(std::to_string(patched) + " object(s) of modules whose lines alone changed patched, not compiled");
  std::string during = backEnd ? ", " + std::to_string(backEnd->duringCodegen()) + " during codegen" : ""; // (step 4's P2)
  if (tpde) // (what TPDE and LLVM compiled: KPP_BACKEND=tpde)
  {
    during += "; TPDE " + std::to_string(tpdeCounts.tpdeFunctions.load()) + " functions, LLVM " + std::to_string(tpdeCounts.llvmFunctions.load());
    if (size_t again = tpdeCounts.again.load())
      during += ", " + std::to_string(again) + " module(s) compiled again for functions TPDE failed on";
    if (size_t whole = tpdeCounts.wholeModules.load())
      during += ", " + std::to_string(whole) + " module(s) whole by LLVM";
  }
  if (!options.profileUse.empty() && !failures)
  {
    std::vector<ProfiledModule> profiled;
    for (size_t k = 0; k < cg.modules.size(); ++k)
      profiled.push_back({options.exe + "." + std::to_string(k) + ".ll", options.exe + "." + std::to_string(k) + ".clang.txt"});
    reportProfile(options, profiled);
  }
  // A module clang or LLVM rejected is an error of the build whatever --quiet says, with what it said
  // (its first lines): with --keep-going the link goes on without its object and reports what it
  // would have defined, which names no cause.
  std::sort(moduleFailures.begin(), moduleFailures.end(), [](const ModuleFailure& a, const ModuleFailure& b) { return a.module < b.module; });
  for (const ModuleFailure& f : moduleFailures)
  {
    std::string said;
    size_t lines = 0;
    for (size_t at = 0; at < f.output.size() && lines < 6;)
    {
      size_t end = f.output.find('\n', at);
      if (end == std::string::npos)
        end = f.output.size();
      std::string line = f.output.substr(at, end - at);
      at = end + 1;
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      if (line.empty() || line.starts_with(" #") || line.starts_with("Stack dump") || line.starts_with("PLEASE submit") || line.starts_with("Exception Code"))
        continue;
      said += "\n  " + line;
      ++lines;
    }
    std::string who = f.rc == -2 ? "module " + std::to_string(f.module) + "'s identity is the last build's and its text is not (ModulePieces::identity; "
                                   "--verify-incremental)"
                      : f.rc < 0 ? "module " + std::to_string(f.module) + " was not written as C++ (--via-cpp)"
                      : f.rc ? "clang rejected module " + std::to_string(f.module) + " (exit " + std::to_string(f.rc) + ")"
                           : "LLVM's back end rejected module " + std::to_string(f.module);
    fprintf(stderr, "%s: error: %s%s\n", f.path.c_str(), who.c_str(), said.empty() ? " and said nothing" : said.c_str());
  }
  if (failures)
  {
    report("clang:   %.3f s (%s, %zu modules, %d failed)\n", compileTime, level, cg.modules.size(), failures.load());
    codegenExit = 1;
    if (!options.keepGoing)
      return;
  }
  // --emit-asm of a build whose modules are objects: each module's text to assembly, as its object was compiled.
  if (emitAsm && !asmFromLink && !failures)
  {
    std::atomic<int> asmFailures{0};
    parallelFor(cg.modules.size(), options.threads, [&](size_t k)
    {
      char number[16];
      snprintf(number, sizeof number, ".%06zu", k);
      std::string llPath = asmPiece + number + ".ll", text;
      if (!textForTarget) // (its object's text was the back end's in this process: clang's is the target's)
      {
        text = cg.modules[k];
        forTarget(text, options);
      }
      std::string command = "\"" + clang + "\" " + level + targetFlags(options) + " " + compileFlags + " " + options.clangFlags + " -S \"" + llPath +
                            "\" -o \"" + asmPiece + number + "\"";
      if (!writeFile(llPath, textForTarget ? cg.modules[k] : text) || host::shell(command) != 0)
        ++asmFailures;
      std::error_code ec;
      std::filesystem::remove(llPath, ec);
    });
    if (asmFailures)
    {
      fprintf(stderr, "error: --emit-asm %s: clang wrote no assembly for %d module(s); its messages are above\n", options.emitAsm.c_str(), asmFailures.load());
      codegenExit = 1;
    }
    else
      asmDone();
  }
  start = Clock::now();
  linkAsk.wait();
  LinkLines lines = linkLines();
  std::string responsePath = options.exe + ".link.rsp";
  if (!writeFile(responsePath, lines.objects + lines.flags))
    return;
  // (an MSVC link that is no LTO's: link.exe directly, directLinkCommand: asked above for these lines, or now)
  std::string linkCommand = !directLink ? std::string()
                            : linkAsk.asked && linkAsk.lines.objects == lines.objects && linkAsk.lines.flags == lines.flags
                              ? linkAsk.command
                              : directLinkCommand(clang, options.exe, lines.objects, lines.flags);
  elfLinkAsk.wait();
  if (!elfLinkAsk.arguments.empty() && elfLinkAsk.flags == lines.flags)
    linkCommand = elfLinkCommand(elfLinkAsk.arguments, options.exe, lines.objects);
  if (thinLTO && !options.target.mac() && !options.target.gnu)
  {
    // kpp runs the modules' back ends itself, and keeps the objects of those that an edit does not reach: `kpp --thin-link`.
    ThinLink parts;
    parts.clang = platformClangPath();
    parts.state = slashes(std::filesystem::absolute(options.exe).string()) + ".backends";
    parts.threads = std::max(1u, options.threads);
    parts.indexOption = options.target.msvc() ? "/thinlto-index-only:" : "--thinlto-index-only=";
    parts.whole = responsePath;
    parts.cache = slashes(std::filesystem::absolute(options.exe).string()) + ".ltocache";
    parts.lines = linkLines(std::string(), false, true).flags;
    // (as the modules were compiled, and what lld's own back ends do besides; the modules are verified, and --clang-flags are for
    // their compiles alone: no link tells them to its back ends)
    for (const std::string& flag : splitFlags(optLevel + targetFlags(options) + " " + compileFlags + " -faddrsig"))
      if (flag != "-fverify-intermediate-code")
        parts.backEnd.push_back(flag);
    if (options.target.msvc()) // (lld's objects hold neither the time nor, for the debugger, the command)
      parts.backEnd.insert(parts.backEnd.end(), {"-mno-incremental-linker-compatible", "-Xclang", "-gno-codeview-command-line"});
    for (const std::string& o : objects)
      if (std::error_code ec; !options.keepGoing || std::filesystem::exists(o, ec))
        parts.modules.push_back(slashes(o));
    const std::string file = options.exe + ".link.thin";
    if (!writeFile(file, parts.text()))
      return;
    linkCommand = "\"" + compilerPath().string() + "\" --thin-link \"" + file + "\"";
  }
  if (linkCommand.empty()) // (--toolchain xcode: Xcode's clang, which runs Apple's linker)
    linkCommand = "\"" + platformClangPath() + "\" @\"" + responsePath + "\"";
  std::string link = linkTemporaryFolder(options) + linkCommand;
  if (options.keepGoing) // the link's complaints (unresolved externals) go to a file next to the executable
    link += " > \"" + options.exe + ".link.txt\" 2>&1";
  link += splitDebugInfoCommand(options); // (an optimized ELF build's DWARF into NAME.debug)
  if (int shared = sharedHits.load())
    during = ", " + std::to_string(shared) + " of them from KPP_OBJECT_CACHE" + during;
  if (int earlier = versionHits.load())
  {
    during = ", " + std::to_string(earlier) + " of them an earlier build's (" + objectversions::of(options.exe).filename().string() + ")" + during;
    logBuildNote(std::to_string(earlier) + " object(s) of texts an earlier build had taken from its objects kept, not compiled");
  }
  // (the earlier objects past each module's last four, or past the room the build's own objects take, go)
  if (versionsKept.load())
  {
    std::error_code ec;
    uintmax_t room = 0;
    for (const std::string& object : objects)
      if (uintmax_t size = std::filesystem::file_size(object, ec); !ec)
        room += size;
    objectversions::trim(versionsDir, 4, room);
  }
  // One build in 16 trims the shared cache to the most recently used 768 MB once it is past 1 GB.
  if (!objectCacheDir.empty() && (uint64_t(host::processId()) * 2654435761u + uint64_t(Clock::now().time_since_epoch().count())) % 16 == 0)
    objectcache::trim(objectCacheDir, uintmax_t(1) << 30, uintmax_t(3) << 28);
  // --emit-asm of a build whose link generates its code: that link once more, writing assembly.
  std::string asmLinkCommand;
  if (asmFromLink)
  {
    LinkLines asmLines = linkLines(asmPiece, true);
    std::string asmResponse = options.exe + ".emit-asm.rsp";
    if (!writeFile(asmResponse, asmLines.objects + asmLines.flags))
      return;
    asmLinkCommand = "\"" + platformClangPath() + "\" @\"" + asmResponse + "\"";
  }
  if (options.deferLink)
  {
    if (asmFromLink)
      asmLink(asmLinkCommand);
    // A program whose objects and link are the last link's (a comment, a type that nothing uses yet) is as that link left it.
    std::string asked = link + "\n" + lines.objects + lines.flags + environmentBlock();
    for (const std::string& argument : elfLinkAsk.arguments)
      asked += argument + "\n";
    std::error_code ec;
    auto written = [&] { return std::filesystem::last_write_time(options.exe + ".link.command", ec); };
    if (build.objectsChanged || build.lastLink != asked || build.lastLinkWritten != written() || options.keepGoing)
    {
      deferLinkCommand(options, link);
      build.objectsChanged = false;
      build.lastLink = std::move(asked);
      build.lastLinkWritten = written();
    }
    else
      logBuildNote("the link's objects and arguments are the last link's: none to do");
    report("clang:   %.3f s (%s, %zu modules on %u threads, %d unchanged%s) + link deferred\n", compileTime, level, cg.modules.size(),
           options.threads, cached.load(), during.c_str());
    return;
  }
  int rc = -1;
  if (const std::string response = options.exe + ".link.lld.rsp", named = " @\"" + response + "\""; placesObjects && link.ends_with(named))
  {
    std::string why;
    rc = ElfLinks(options.exe, link.substr(0, link.size() - named.size()), readWholeFile(response)).link([&] { return host::shell(link); }, why);
    logBuildNote(why.empty() ? "linked in place" : "linked in full: " + why);
  }
  else
    rc = host::shell(link);
  report("clang:   %.3f s (%s, %zu modules on %u threads, %d unchanged%s) + link %.3f s (exit %d)\n", compileTime, level, cg.modules.size(),
         options.threads, cached.load(), during.c_str(), seconds(Clock::now() - start), rc);
  if (rc != 0)
  {
    // (the linker's words, sent to a file under --keep-going: where they are; a project build shows them)
    if (options.keepGoing)
      fprintf(stderr, "error: the link failed (exit %d); the linker's output is in %s.link.txt\n", rc, options.exe.c_str());
    codegenExit = 1;
  }
  if (asmFromLink)
    asmLink(asmLinkCommand);
}
}
