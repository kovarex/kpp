// build.kpp's description and the libraries it uses: describe() (build.kpp run once, its description
// cached), the uses and their options, the config declarations of a library's sources.
// (Moved out of project.cpp on 2026-11-05 without a change.)
#include "Project/Internal.hpp"

namespace projects
{
  fs::path findProject(fs::path directory)
  {
    std::error_code ec;
    for (directory = fs::absolute(directory, ec); !directory.empty(); directory = directory.parent_path())
    {
      if (fs::is_regular_file(directory / "build.kpp", ec))
        return directory;
      if (directory == directory.parent_path())
        break;
    }
    return {};
  }

  std::string kppString(const std::string& text)
  {
    std::string out = "\"";
    for (char c : text)
      if (c == '\\' || c == '"') out += '\\', out += c;
      else out += c;
    return out + "\"";
  }

  uint64_t hashText(uint64_t h, const std::string& text)
  {
    for (unsigned char c : text)
      h = (h ^ c) * 1099511628211ull;
    return (h ^ 0xff) * 1099511628211ull;
  }

  std::string readText(const fs::path& path)
  {
    std::string text;
    readFile(path, text);
    return text;
  }

  // text into path, its directory made first; false, having said which file and why, when it cannot be
  // written (an installed kpp's libraries are under C:\Program Files\kpp, read-only for most users:
  // describe() wrote their cache there and failed with no word, 2026-11-05).
  bool writeText(const fs::path& path, const std::string& text, const char* what)
  {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
      fprintf(stderr, "error: kpp cannot make %s for %s: %s\n", path.parent_path().string().c_str(), what, ec.message().c_str());
      return false;
    }
    FILE* file = host::openFile(path, "wb");
    if (!file)
    {
      fprintf(stderr, "error: kpp cannot write %s (%s): %s\n", path.string().c_str(), what, strerror(errno));
      return false;
    }
    bool written = fwrite(text.data(), 1, text.size(), file) == text.size();
    if (fclose(file) != 0 || !written)
    {
      fprintf(stderr, "error: kpp could not write all of %s (%s)\n", path.string().c_str(), what);
      return false;
    }
    return true;
  }

  // text into path, which another kpp at work in the same project may read at the same time: written to a name of this
  // process's and moved into place, so that nobody reads half of it.
  static bool replaceText(const fs::path& path, const std::string& text, const char* what)
  {
    fs::path temporary = path;
    temporary += "." + std::to_string(host::processId()) + ".tmp";
    if (!writeText(temporary, text, what))
      return false;
    std::error_code ec;
    for (int attempt = 0; attempt < 20; ++attempt) // (Windows moves no file over one that another process has open)
    {
      fs::rename(temporary, path, ec);
      if (!ec)
        return true;
      if (readText(path) == text) // (another kpp's, the same)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    fs::remove(temporary, ec);
    return readText(path) == text || writeText(path, text, what);
  }

  std::vector<FileDeclarations> configDeclarationsOf(const std::vector<fs::path>& files, const std::vector<FileStamp>& stamps,
                                                     const fs::path& cache)
  {
    auto split = [](const std::string& line)
    {
      std::vector<std::string> fields;
      for (size_t from = 0;;)
      {
        size_t tab = line.find('\t', from);
        fields.push_back(line.substr(from, tab == std::string::npos ? std::string::npos : tab - from));
        if (tab == std::string::npos)
          return fields;
        from = tab + 1;
      }
    };
    // The cache: `file PATH TIME SIZE`, then its `declaration NAME TYPE KIND VALUE REQUIRED LINE COLUMN
    // DESCRIPTION` and `error LINE COLUMN MESSAGE` lines, tab-separated.
    std::map<std::string, std::pair<FileStamp, FileDeclarations>> kept;
    {
      std::string text = readText(cache), line;
      std::pair<FileStamp, FileDeclarations>* current = nullptr;
      for (size_t from = 0; from < text.size();)
      {
        size_t end = text.find('\n', from);
        line = text.substr(from, end == std::string::npos ? std::string::npos : end - from);
        from = end == std::string::npos ? text.size() : end + 1;
        std::vector<std::string> f = split(line);
        if (f[0] == "file" && f.size() == 4)
          current = &kept[f[1]], current->first = {strtoll(f[2].c_str(), nullptr, 10), strtoull(f[3].c_str(), nullptr, 10)};
        else if (current && f[0] == "declaration" && f.size() == 9)
          current->second.declared.push_back({f[1], f[2], f[3], f[4], f[5] == "1", f[8], uint32_t(atoi(f[6].c_str())), uint32_t(atoi(f[7].c_str()))});
        else if (current && f[0] == "error" && f.size() == 4)
          current->second.errors.push_back({uint32_t(atoi(f[1].c_str())), uint32_t(atoi(f[2].c_str())), f[3]});
      }
    }
    std::vector<FileDeclarations> out(files.size());
    bool changed = kept.size() != files.size();
    std::string written;
    for (size_t i = 0; i < files.size(); ++i)
    {
      auto k = kept.find(files[i].string());
      if (k != kept.end() && i < stamps.size() && k->second.first == stamps[i])
        out[i] = k->second.second;
      else
      {
        findConfigDeclarations(readText(files[i]), out[i].declared, out[i].errors);
        changed = true;
      }
      bool keepable = i < stamps.size();
      std::string entry = "file\t" + files[i].string() + "\t" + (keepable ? std::to_string(stamps[i].time) + "\t" + std::to_string(stamps[i].size) : "") + "\n";
      for (const ConfigDeclaration& d : out[i].declared)
      {
        for (const std::string* field : {&d.name, &d.type, &d.kind, &d.value, &d.description})
          keepable = keepable && field->find_first_of("\t\r\n") == std::string::npos;
        entry += "declaration\t" + d.name + "\t" + d.type + "\t" + d.kind + "\t" + d.value + "\t" + (d.required ? "1" : "0") + "\t" +
                 std::to_string(d.line) + "\t" + std::to_string(d.column) + "\t" + d.description + "\n";
      }
      for (const ConfigError& e : out[i].errors)
      {
        keepable = keepable && e.message.find_first_of("\t\r\n") == std::string::npos;
        entry += "error\t" + std::to_string(e.line) + "\t" + std::to_string(e.column) + "\t" + e.message + "\n";
      }
      if (keepable)
        written += entry;
      else
        changed = true;
    }
    // A cache: one not written is read again next time, and the declarations are right either way, so
    // a failure is a warning (writeText's line says which file), not a failed build.
    if (changed && !replaceText(cache, written, "a cache of the config:: declarations"))
      fprintf(stderr, "warning: the config:: declarations are read from the sources again next time\n");
    return out;
  }

  // The file compiled with build.kpp and projectlib: the command line's settings and the project's
  // name, which Project::setting and describe() read. (Without a setting given, kppSetting's name is never read:
  // [[maybe_unused]], as unused names are errors.)
  std::string settingsSource(const fs::path& root, const Request& request)
  {
    std::string s = "// Generated by kpp from the command line's settings: compiled with build.kpp and projectlib.\n"
                    "std::StringView kppSetting([[maybe_unused]] std::StringView name, std::StringView otherwise)\n{\n";
    for (const auto& [name, value] : request.settings)
      s += "  if (name == " + kppString(name) + ")\n    return " + kppString(value) + ";\n";
    // The command line's --target, its last one (Cell::platform, where it overrides build.kpp's own
    // --target arguments): "" without one.
    std::string target;
    for (size_t i = 0; i + 1 < request.passed.size(); ++i)
      if (request.passed[i] == "--target")
        target = request.passed[i + 1];
    s += "  return otherwise;\n}\n"
         "std::StringView kppProjectName() { return " + kppString(root.filename().string()) + "; }\n"
         "std::StringView kppCommandLineTarget() { return " + kppString(target) + "; }\n"
         // (the default target, kpp's hostTarget: Cell::platform without any --target)
         "std::StringView kppHostTarget() { return " + kppString(host::platformName()) + "; }\n";
    return s;
  }

  const Configuration* findConfiguration(const Description& d, const std::string& name)
  {
    for (const Configuration& c : d.configurations)
      if (c.name == name)
        return &c;
    return nullptr;
  }

  const Program* findCell(const Description& d, const std::string& target, const std::string& configuration)
  {
    for (const Program& p : d.programs)
      if (p.name == target && p.configuration == configuration)
        return &p;
    return nullptr;
  }

  const Program* findUnavailableCell(const Description& d, const std::string& target, const std::string& configuration)
  {
    for (const Program& p : d.unavailable)
      if (p.name == target && p.configuration == configuration)
        return &p;
    return nullptr;
  }

  // The targets, in build.kpp's order.
  std::vector<std::string> targetNames(const Description& d)
  {
    std::vector<std::string> names;
    for (const Program& p : d.programs)
      if (std::find(names.begin(), names.end(), p.name) == names.end())
        names.push_back(p.name);
    return names;
  }

  // What command prints on stdout, and its exit code; its stderr goes where this process's does.
  int runAndRead(const std::string& command, std::string& out)
  {
    FILE* pipe = host::openPipe(command, "rb");
    if (!pipe)
      return -1;
    char buffer[4096];
    for (size_t n; (n = fread(buffer, 1, sizeof(buffer), pipe)) > 0;)
      out.append(buffer, n);
    return host::closePipe(pipe);
  }

  // kpp on build.kpp, projectlib and the settings: the interpreter runs build() once and
  // describe(), which runs configure() for every cell (--run-build; projectlib's Project has no
  // configuration, so the name `matrix` is not used), and prints the description. Through the
  // compile server unless --no-server, so that the standard library is not checked again for every
  // build.
  std::vector<std::string> describeArguments(const fs::path& root, const Request& request, const fs::path& cache, unsigned threads)
  {
    fs::path self = compilerPath();
    std::vector<std::string> args = {self.string(), "--quiet", "--run-build", "matrix"};
    if (threads)
      args.insert(args.end(), {"-j", std::to_string(threads)});
    if (request.msvc)
      args.push_back("--msvc-diagnostics");
    for (size_t i = 0; i + 1 < request.passed.size(); ++i) // (its server stays as long as the builds' do)
      if (request.passed[i] == "--server-idle")
        args.insert(args.end(), {request.passed[i], request.passed[i + 1]});
    for (const fs::path& a : {defaultStdlib(self).parent_path() / "projectlib", root / "build.kpp", descriptionCache(root, cache) / "settings.kpp"})
      args.push_back(a.string());
    return args;
  }

  fs::path descriptionCache(const fs::path& root, const fs::path& cache) { return cache.empty() ? root / "build" / "kpp" : cache; }

  // Whether path is directory or under it, after the links and junctions of both are followed (a
  // root that is a junction to elsewhere is elsewhere) and with Windows' letter case.
  bool isInside(const fs::path& directory, const fs::path& path)
  {
    std::error_code ec, ec2;
    fs::path d = fs::weakly_canonical(fs::absolute(directory, ec), ec);
    fs::path p = fs::weakly_canonical(fs::absolute(path, ec2), ec2);
    if (ec || ec2)
      return false;
    fs::path relative = p.lexically_relative(d);
    if (relative.empty())
      return false;
    for (const fs::path& part : relative)
      if (part == "..")
        return false;
    return true;
  }

  // What a build.kpp may give kpp and clang (design.md, "What build.kpp can run"): no option that names a
  // program, a directory programs are found in, a file to write, or text another program reads as its
  // own arguments. An allowlist, as Go's of cgo's flags: clang has flags that load a plugin into it
  // (-fplugin=, -fpass-plugin=, -Xclang -load), and kpp has options that pass text to clang or name the
  // standard library, a sysroot or an output.
  bool allowedKppOption(const std::string& option)
  {
    static const char* const allowed[] = {
      "-j", "--ext", "--errors", "--unresolved", "--why", "--why-at", "--access-warnings", "--return-copy-warnings",
      "--zero-null-warnings", "--indentation-warnings", "--unused-checks", "--slip-checks", "--unused-field-checks", "--this-warnings", "--this-pointer",
      "--this-reference-warnings", "--this-reference", "--plain-enum-warnings", "--char-sign-warnings", "--explicit-by-default", "--no-implicit-fallthrough",
      "--struct-rule", "--c-type-warnings", "--quiet", "--msvc-diagnostics", "--diagnostic-columns", "--check", "--incremental-link",
      "--subsystem", "--defer-link", "--toolchain", "--debug-info", "--optimize", "--no-optimize", "--target", "--keep-going",
      "--stub-missing", "--no-inline", "--no-fold", "--sanitize", "--sanitize-callbacks", "--lto", "--lto-partitions", "--opt-level", "--profile-use", "--codegen-threads", "--keep-symbol",
      "--config", "--release", "--tests", "--coverage", "--verify-incremental"};
    return std::find_if(std::begin(allowed), std::end(allowed), [&](const char* a) { return option == a; }) != std::end(allowed);
  }

  // A clang or clang-cl flag a build.kpp may give (clangFlag, cFlag): one word of letters, digits and _ = : , . + / -,
  // in a form that only changes how code is compiled: optimization, definitions, warnings, debug information,
  // code generation (-f and -m flags, but -fplugin=, -fpass-plugin= and -mllvm), the language standard.
  bool allowedClangFlag(const std::string& flag)
  {
    if (flag.size() < 2 || (flag[0] != '-' && flag[0] != '/'))
      return false;
    for (char c : flag)
      if (!isalnum((unsigned char)c) && !strchr("_=:,.+/-", c))
        return false;
    auto starts = [&](const char* prefix) { return flag.rfind(prefix, 0) == 0; };
    std::string body = flag.substr(1);
    if (flag[0] == '/') // clang-cl's own spelling
      return body == "O1" || body == "O2" || body == "Od" || body == "Ox" || body == "Oy-" || body == "Oi" || body == "Gy" || body == "GR-" ||
             body == "utf-8" || body == "bigobj" || body == "permissive-" || body == "w" || starts("/D") || starts("/U") ||
             starts("/W") || starts("/wd") || starts("/we") || starts("/EH") || starts("/Zc:") || starts("/arch:") || starts("/std:") ||
             starts("/fp:") || starts("/Z7") || starts("/Zi");
    if (starts("-fplugin") || starts("-fpass-plugin") || starts("-mllvm") || starts("-Wl,") || starts("-Wa,") || starts("-Wp,"))
      return false;
    return starts("-O") || starts("-D") || starts("-U") || starts("-W") || starts("-w") || starts("-g") || starts("-f") ||
           starts("-m") || starts("-std=") || flag == "-pthread" || flag == "-pedantic";
  }

  // A system library's name as Library::systemLibrary and Executable::systemLibrary give it: kpp
  // passes it as -lNAME, so it is a name the linker searches for (ssl, gdi32, libssl.a after a ':'),
  // never a path (/, \, ..) nor something an option could be read from (a leading -, a blank, a quote).
  bool isSystemLibraryName(const std::string& name)
  {
    size_t start = !name.empty() && name[0] == ':' ? 1 : 0;
    if (name.size() == start || name[start] == '-' || name.find("..") != std::string::npos)
      return false;
    return std::all_of(name.begin() + start, name.end(),
                       [](char c) { return isalnum((unsigned char)c) || c == '_' || c == '.' || c == '+' || c == '-'; });
  }

  // The libraries a build.kpp's text names, as far as text tells: each identifier in quotes, a use() of which would be
  // the library of that name (describeUsesAhead looks whether there is one).
  static std::vector<Use> usesNamed(const std::string& text)
  {
    std::vector<Use> uses;
    std::set<std::string> seen;
    for (size_t at = text.find('"'); at != std::string::npos; at = text.find('"', at + 1))
    {
      size_t end = at + 1;
      while (end < text.size() && (isalnum((unsigned char)text[end]) || text[end] == '_'))
        ++end;
      if (end == at + 1 || end == text.size() || text[end] != '"' || isdigit((unsigned char)text[at + 1]))
        continue;
      if (Use use; seen.insert(use.name = text.substr(at + 1, end - at - 1)).second)
        uses.push_back(use);
    }
    return uses;
  }

  static void describeUsesAhead(const fs::path& project, const Request& request, std::vector<std::pair<fs::path, const std::vector<Use>*>> level,
                                std::map<std::string, Description>& descriptions);

  // The description kept in directory with this key. A kpp that changes it takes the old key away before and writes the new
  // one after (freshDescription), so the key read before and after the text is the text's.
  static bool keptDescription(const fs::path& directory, const std::string& key, std::string& text)
  {
    std::error_code ec;
    if (readText(directory / "describe.key") != key || !fs::exists(directory / "describe.txt", ec))
      return false;
    text = readText(directory / "describe.txt");
    return readText(directory / "describe.key") == key;
  }

  // One kpp at a time describes a project: it holds describe.lock alone, and one that starts meanwhile (a second query, a
  // build beside an editor's language server) waits here and mostly finds the description made. Until 2026-12-30 each wrote
  // settings.kpp and describe.txt over the others': of 40 `kpp query` started together in a project not described yet half
  // said "build.kpp did not describe the build", and a kpp could read the description that another's --set made. Not held
  // where no file can be written (writeText says so), nor after a minute.
  static host::FileLock lockDescription(const fs::path& directory)
  {
    host::FileLock lock;
    fs::path path = directory / "describe.lock";
    std::error_code ec;
    fs::create_directories(directory, ec);
    for (int attempt = 0, missing = 0; attempt < 6000 && missing < 20 && !lock.alone(path); ++attempt)
    {
      missing = fs::exists(path, ec) ? 0 : missing + 1; // (gone when let go: another may have it by now)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return lock;
  }

  // build.kpp's description, every cell (describeArguments). Kept in build\kpp\describe.txt with a key
  // of everything it depends on, so that a build after no change of them compiles nothing. False,
  // with the errors printed, when it has an error line or names a target and a configuration alike.
  // The cache (describe.txt, its key, settings.kpp, the config:: declarations) is in cache, else in
  // root's build\kpp: a used library's is in the using project's build\kpp\uses\NAME (resolveUses),
  // never in the library's directory, which may be read-only (an installed kpp's libraries).
  // build.kpp's description in its cache (descriptionCache: describe.txt, its key, settings.kpp) made again when the
  // key of what it depends on changed (describeArguments, threads its -j). With quietly, nothing is said: a description
  // that fails or says anything on stderr (an error, a warning) is not kept, and false is returned, so that describe()
  // makes it again and says it in its place (describeUsesAhead). text is the description.
  bool freshDescription(const fs::path& root, const Request& request, const fs::path& cache, std::string& text, bool quietly,
                        unsigned threads = 0)
  {
    fs::path self = compilerPath();
    fs::path library = defaultStdlib(self).parent_path() / "projectlib";
    fs::path directory = descriptionCache(root, cache);
    std::error_code ec;
    std::string buildKpp = readText(root / "build.kpp");
    std::string source = settingsSource(root, request);
    uint64_t key = hashText(1469598103934665603ull, source);
    key = hashText(key, buildKpp);
    for (const fs::path& file : collectFiles(library, {".kpp"}))
      key = hashText(key, readText(file));
    key = hashText(key, self.string() + std::to_string(fs::file_size(self, ec)) +
                            std::to_string(int64_t(fs::last_write_time(self, ec).time_since_epoch().count())));
    std::string keyText = std::to_string(key);
    if (keptDescription(directory, keyText, text))
      return true;
    host::FileLock lock = lockDescription(directory);
    if (keptDescription(directory, keyText, text)) // (another kpp made it meanwhile)
      return true;
    std::string what = "the description of " + (root / "build.kpp").string();
    if (!replaceText(directory / "settings.kpp", source, what.c_str()))
      return false;
    std::vector<std::string> command = describeArguments(root, request, cache, threads);
    // (by a compile server where build.kpp was described here before, or where one runs already. The first description of a build/,
    // a clean build's, is made by a process of its own: starting a server for it took 0.07 s of the game's clean build until
    // 2026-12-30, and most builds never describe build.kpp again.)
    if (request.server)
    {
      command.insert(command.begin() + 1, "--server");
      if (!fs::exists(directory / "describe.key", ec) && !serverRuns(command))
        command.erase(command.begin() + 1);
    }
    text.clear();
    fs::path said = directory / "describe.said"; // (what a quiet description said on stderr, removed after)
    // (a project's own takes longer than any library's: those its text names are described beside it)
    std::vector<Use> named;
    std::thread beside;
    if (cache.empty() && !(named = usesNamed(buildKpp)).empty())
      beside = std::thread([&]
      {
        std::map<std::string, Description> made; // (their caches are what is wanted: resolveUses reads them)
        describeUsesAhead(root, request, {{root, &named}}, made);
      });
    bool made = host::readUntilDone(command, quietly ? said : fs::path(), text) == 0 && text.find("configuration ") != std::string::npos;
    if (beside.joinable())
      beside.join();
    if (quietly)
    {
      made = made && fs::file_size(said, ec) == 0 && !ec;
      fs::remove(said, ec);
      if (!made)
        return false;
    }
    if (!made)
    {
      fprintf(stderr, "%s: error: build.kpp did not describe the build (above)\n", (root / "build.kpp").string().c_str());
      return false;
    }
    // The old key first, then describe.txt, its key last: a key never stands beside a description it is not the key of.
    fs::path keyFile = directory / "describe.key";
    return replaceText(keyFile, "", what.c_str()) && replaceText(directory / "describe.txt", text, what.c_str()) &&
           replaceText(keyFile, keyText, what.c_str());
  }

  // With quietly, a description that has an error is only false, with nothing said (freshDescription): describeUsesAhead's, on threads.
  bool describe(const fs::path& root, const Request& request, Description& out, const fs::path& cache, bool quietly, unsigned threads)
  {
    fs::path directory = descriptionCache(root, cache);
    std::error_code ec;
    // The project's minimumKpp, as build.kpp's text gives it, before anything is compiled (a used library's,
    // described with a cache of its own, resolveUses checks naming the library).
    if (cache.empty())
      for (const std::string& minimum : literalMinimums(readText(root / "build.kpp")))
        if (!kppNewEnough(minimum, (root / "build.kpp").string(), "this project"))
          return false;
    std::string text;
    if (!freshDescription(root, request, cache, text, quietly, threads))
      return false;
    out = parse(text);
    std::string file = (root / "build.kpp").string();
    if (cache.empty() && !kppNewEnough(out.minimumKpp, file, "this project"))
      return false;
    if (quietly && !out.errors.empty())
      return false;
    for (const std::string& error : out.errors)
      fprintf(stderr, "%s: error: %s\n", file.c_str(), error.c_str());
    for (const std::string& target : targetNames(out))
      if (findConfiguration(out, target))
      {
        if (quietly)
          return false;
        fprintf(stderr, "%s: error: %s is a target and a configuration; `kpp %s` would not say which\n", file.c_str(),
                target.c_str(), target.c_str());
        out.errors.push_back(target);
      }
    // A library's name is the qualifier of its names (zlib::compress, design.md 16): an identifier.
    for (const KppLibrary& l : out.libraries)
      if (l.name.empty() || isdigit((unsigned char)l.name[0]) ||
          !std::all_of(l.name.begin(), l.name.end(), [](char c) { return isalnum((unsigned char)c) || c == '_'; }))
      {
        if (quietly)
          return false;
        fprintf(stderr, "%s: error: the library \"%s\" needs a name that is an identifier: its users write %s::NAME\n",
                file.c_str(), l.name.c_str(), l.name.c_str());
        out.errors.push_back(l.name);
      }
    // What a build.kpp may point kpp at (docs/design.md, "What a library's build.kpp can do"): a
    // library's roots and test roots are inside its directory, and a system library is a name the
    // linker searches for, never a path or an option. Checked before any file of a root is read.
    for (const KppLibrary& l : out.libraries)
      for (const std::vector<std::string>* list : {&l.roots, &l.testRoots})
        for (const std::string& r : *list)
          if (!isInside(root, rooted(root, r)))
          {
            if (quietly)
              return false;
            fprintf(stderr, "%s: error: the library %s's root %s is outside its directory %s: a library's roots and test roots are inside it\n",
                    file.c_str(), l.name.c_str(), r.c_str(), fs::absolute(root, ec).lexically_normal().string().c_str());
            out.errors.push_back(r);
          }
    // Its C include directories too (Library::cInclude), whose headers the C import reads for every program using it.
    for (const KppLibrary& l : out.libraries)
      for (const std::string& c : l.cIncludes)
        if (!isInside(root, rooted(root, entryPath(c))))
        {
          if (quietly)
            return false;
          fprintf(stderr, "%s: error: the library %s's C include directory %s is outside its directory %s: a library's C include "
                          "directories are inside it\n",
                  file.c_str(), l.name.c_str(), entryPath(c).c_str(), fs::absolute(root, ec).lexically_normal().string().c_str());
          out.errors.push_back(c);
        }
    // kpp's options and clang's flags a configuration or a cell gives: an allowlist (allowedKppOption, allowedClangFlag).
    std::vector<const Configuration*> withOptions;
    for (const Configuration& c : out.configurations)
      withOptions.push_back(&c);
    for (const Program& p : out.programs)
      withOptions.push_back(&p);
    for (const Configuration* c : withOptions)
    {
      for (size_t i = 0; i < c->arguments.size(); ++i)
      {
        const std::string& a = c->arguments[i];
        int values = compileOptionValues(a);
        if (!allowedKppOption(a))
        {
          if (quietly)
            return false;
          fprintf(stderr, "%s: error: %s: build.kpp may give kpp its own options that change no program it runs and no file it "
                          "writes, and \"%s\" is not one (docs/design.md, \"What build.kpp can run\")%s\n",
                  file.c_str(), c->name.c_str(), a.c_str(),
                  a == "--clang-flags" ? ": clangFlag(...) gives clang a flag" : a == "--cinclude" ? ": cInclude(...)" : a == "--lib" ? ": linkFile(...)"
                  : a == "--exclude" ? ": exclude(...)" : "");
          out.errors.push_back(a);
          continue;
        }
        i += size_t(std::max(values, 0)); // (--coverage, which no compile option table lists, has none)
      }
      // (the prefix goes into clang's command line: a name's characters alone, as kpp's own option takes it)
      if (const std::string& prefix = c->sanitizeCallbacks;
          !prefix.empty() && (isdigit((unsigned char)prefix[0]) ||
                              !std::all_of(prefix.begin(), prefix.end(), [](unsigned char ch) { return isalnum(ch) || ch == '_'; })))
      {
        if (quietly)
          return false;
        fprintf(stderr, "%s: error: %s: sanitizeCallbacks(\"%s\"): the prefix of the functions' names is an identifier (letters, digits "
                        "and _, no digit first)\n",
                file.c_str(), c->name.c_str(), prefix.c_str());
        out.errors.push_back(prefix);
      }
      for (const std::vector<std::string>* list : {&c->clangFlags, &c->cFlags})
        for (const std::string& entry : *list)
          for (size_t at = 0; at < entry.size();)
          {
            size_t end = std::min(entry.find(' ', at), entry.size());
            std::string flag = entry.substr(at, end - at);
            at = end + 1;
            if (!flag.empty() && !allowedClangFlag(flag))
            {
              if (quietly)
                return false;
              fprintf(stderr, "%s: error: %s: the clang flag \"%s\" is not one build.kpp may give: optimization, definitions, warnings, "
                              "debug information, -f and -m code generation flags (not -fplugin=, -fpass-plugin= or -mllvm), the standard "
                              "(docs/design.md, \"What build.kpp can run\")\n",
                      file.c_str(), c->name.c_str(), flag.c_str());
              out.errors.push_back(flag);
            }
          }
    }
    std::vector<const std::vector<std::string>*> systemLists;
    for (const Program& p : out.programs)
      systemLists.push_back(&p.systemLibraries);
    for (const KppLibrary& l : out.libraries)
      systemLists.push_back(&l.systemLibraries);
    for (const std::vector<std::string>* list : systemLists)
      for (const std::string& s : *list)
      {
        std::string name = s.find(' ') == std::string::npos ? s : s.substr(s.find(' ') + 1);
        if (!isSystemLibraryName(name))
        {
          if (quietly)
            return false;
          fprintf(stderr, "%s: error: the system library \"%s\" is not a library's name (letters, digits, _ . + -, not starting with -, "
                          "optionally after one :), which the linker would take as a path or an option\n",
                  file.c_str(), name.c_str());
          out.errors.push_back(name);
        }
      }
    if (!out.errors.empty())
      return false;
    // A library's config:: constants declared in its source (`config i32 level = 6;`, config.cpp;
    // design.md, "config:: defaults in source") are its options as option()'s are: set by its users,
    // checked, listed by `kpp options` with the default. One name declared both ways is an error.
    for (KppLibrary& l : out.libraries)
    {
      std::vector<fs::path> files;
      std::vector<FileStamp> stamps;
      for (const std::string& r : l.roots)
      {
        std::vector<FileStamp> rootStamps;
        std::vector<fs::path> rootFiles = collectFiles((fs::path(r).is_absolute() ? fs::path(r) : root / r).lexically_normal(), {".kpp"}, &rootStamps);
        for (size_t i = 0; i < rootFiles.size(); ++i)
          if (rootFiles[i].lexically_normal() != (root / "build.kpp").lexically_normal())
            files.push_back(rootFiles[i]), stamps.push_back(i < rootStamps.size() ? rootStamps[i] : FileStamp{});
      }
      std::vector<FileDeclarations> found = configDeclarationsOf(files, stamps, directory / ("config-" + l.name + ".txt"));
      for (size_t f = 0; f < files.size(); ++f)
        {
          const fs::path& path = files[f];
          const std::vector<ConfigDeclaration>& declared = found[f].declared;
          const std::vector<ConfigError>& errors = found[f].errors;
          if (quietly && !errors.empty())
            return false;
          for (const ConfigError& e : errors)
          {
            fprintf(stderr, "%s: error: %s\n", sourceLocation(path.string(), e.line, e.column).c_str(), e.message.c_str());
            out.errors.push_back(e.message);
          }
          for (const ConfigDeclaration& d : declared)
          {
            std::string at = sourceLocation(path.string(), d.line);
            auto same = std::find_if(l.options.begin(), l.options.end(), [&](const Option& o) { return o.name == d.name; });
            if (same != l.options.end() && !same->declaredAt.empty())
            {
              if (same->defaultValue != d.value || same->required != d.required || same->declaredType != d.type)
              {
                if (quietly)
                  return false;
                fprintf(stderr, "%s: error: config::%s::%s is declared again, differently, at %s\n", at.c_str(), l.name.c_str(),
                        d.name.c_str(), same->declaredAt.c_str());
                out.errors.push_back(d.name);
              }
              continue;
            }
            if (same != l.options.end())
            {
              if (quietly)
                return false;
              fprintf(stderr, "%s: error: config::%s::%s is declared here and by build.kpp's option(\"%s\"): one declaration per name\n",
                      at.c_str(), l.name.c_str(), d.name.c_str(), d.name.c_str());
              out.errors.push_back(d.name);
              continue;
            }
            Option o;
            o.name = d.name;
            o.type = d.kind == "enum" ? "string" : d.kind; // kpp checks the value against its type (an enumerator's name, an integer's range)
            o.declaredType = d.type;
            o.declaredAt = at;
            o.defaultValue = d.value;
            o.required = d.required;
            o.description = (d.description.empty() ? "config " + d.type : d.description) + " (" + at + ")";
            l.options.push_back(o);
          }
        }
    }
    return out.errors.empty() && !out.configurations.empty();
  }

  fs::path rooted(const fs::path& root, const std::string& path)
  {
    fs::path p(path);
    return (p.is_absolute() ? p : root / p).lexically_normal();
  }

  // A version's numbers, major.minor.patch; a missing one is 0. False when it is not of that form.
  bool versionNumbers(const std::string& text, std::vector<unsigned long>& numbers)
  {
    numbers.clear();
    for (size_t start = 0;; )
    {
      size_t dot = std::min(text.find('.', start), text.size());
      if (dot == start || dot - start > 9 || numbers.size() == 3 || text.find_first_not_of("0123456789", start) < dot)
        return false;
      numbers.push_back(std::stoul(text.substr(start, dot - start)));
      if (dot == text.size())
        break;
      start = dot + 1;
    }
    numbers.resize(3, 0);
    return true;
  }

  // The versions a build.kpp's text gives a minimumKpp as a string literal (`project.minimumKpp = "0.2.2199";`,
  // `json.minimumKpp = "0.1.0";`), outside // comments: read before build.kpp is compiled, so that a kpp too old
  // for it says so first and alone, also when build.kpp uses what that kpp's projectlib lacks (docs/build.md, "The
  // lowest kpp a project builds with"). A value build() computes is checked after it runs (describe, resolveUses).
  std::vector<std::string> literalMinimums(const std::string& text)
  {
    static const std::string name = "minimumKpp";
    std::vector<std::string> found;
    auto identifier = [](char c) { return isalnum((unsigned char)c) || c == '_'; };
    for (size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + name.size()))
    {
      size_t lineStart = text.rfind('\n', at);
      lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
      if (text.substr(lineStart, at - lineStart).find("//") != std::string::npos)
        continue;
      size_t p = at + name.size();
      if ((at > 0 && identifier(text[at - 1])) || (p < text.size() && identifier(text[p])))
        continue;
      while (p < text.size() && (text[p] == ' ' || text[p] == '\t'))
        ++p;
      if (p + 1 >= text.size() || text[p] != '=' || text[p + 1] == '=')
        continue;
      for (++p; p < text.size() && (text[p] == ' ' || text[p] == '\t');)
        ++p;
      size_t close = p < text.size() && text[p] == '"' ? text.find_first_of("\"\n", p + 1) : std::string::npos;
      if (close != std::string::npos && text[close] == '"')
        found.push_back(text.substr(p + 1, close - p - 1));
    }
    return found;
  }

  // Whether this kpp builds what needs kpp minimum ("": any), its own version against it ("Versions" in
  // docs/build.md: 0.2.N+dirty, a build with changes, counts as 0.2.N); else the error, for file, naming what
  // needs it ("this project", "the library json"). It was a constant, 0.1.0, which refused every library needing
  // 0.2 (2026-11-03). A kpp built outside a git checkout has no version, and the check is an error, not a guess.
  bool kppNewEnough(const std::string& minimum, const std::string& file, const std::string& what)
  {
    if (minimum.empty())
      return true;
    std::string own = ::kppVersion();
    own = own.substr(0, own.find('+'));
    std::vector<unsigned long> need, kpp;
    if (!versionNumbers(minimum, need))
    {
      fprintf(stderr, "%s: error: %s's minimumKpp is \"%s\", not a version (major.minor.patch)\n", file.c_str(), what.c_str(),
              minimum.c_str());
      return false;
    }
    if (!versionNumbers(own, kpp))
    {
      fprintf(stderr, "%s: error: %s needs kpp %s or later, and this kpp's version is unknown (built outside a git checkout)\n",
              file.c_str(), what.c_str(), minimum.c_str());
      return false;
    }
    if (kpp < need)
    {
      fprintf(stderr, "%s: error: %s needs kpp %s or later, and this is kpp %s (the releases: "
                      "https://github.com/kovarex/kpp/releases)\n",
              file.c_str(), what.c_str(), minimum.c_str(), ::kppVersion());
      return false;
    }
    return true;
  }

  // (a key of Registry::descriptions)
  static std::string descriptionKey(const fs::path& directory, const fs::path& cache) { return directory.string() + "\n" + cache.string(); }

  // The libraries uses names (by's build.kpp says use()), each found at its path, or else in the
  // project's libraries/NAME, or else next to by when by is in a directory named libraries (the
  // libraries of one libraries/ directory use each other), or else among kpp's own (defaultLibraries:
  // the release's libraries/, a checkout's for a build of kpp), or else in the registry (the release
  // registry chooses, in kpp's cache), then described (the same settings), checked (its version, its
  // minimum kpp), and then the libraries it uses, depth first. Each library is added to libraries
  // once, with its roots, absolute, and its scope. A name found in two directories is an error: a
  // program has one copy of each library.
  bool resolveUses(const fs::path& project, const fs::path& by, const std::vector<Use>& uses, const Request& request, Registry& registry,
                   std::vector<Found>& found, std::vector<ProjectLibrary>& libraries)
  {
    std::error_code ec;
    for (const Use& use : uses)
    {
      fs::path directory = use.path.empty() ? project / "libraries" / use.name : rooted(by, use.path);
      fs::path looked = directory;
      std::string user = (by / "build.kpp").string();
      if (use.path.empty() && fs::is_regular_file(directory / "build.kpp", ec))
        registry.ownUsed(use.name);
      bool released = registry.inCache(by); // (by is a registry library's release)
      if (use.path.empty() && !fs::is_regular_file(directory / "build.kpp", ec) && by.parent_path().filename() == "libraries" && !released)
        directory = by.parent_path() / use.name;
      fs::path official = defaultLibraries(compilerPath()) / use.name;
      if (use.path.empty() && !fs::is_regular_file(directory / "build.kpp", ec) && fs::is_regular_file(official / "build.kpp", ec))
        directory = official;
      bool fromRegistry = use.path.empty() && !fs::is_regular_file(directory / "build.kpp", ec);
      if (fromRegistry && !registry.find(use, user, looked, directory))
        return false;
      directory = fs::absolute(directory, ec).lexically_normal();
      if (!use.path.empty() && released)
      {
        fprintf(stderr, "%s: error: the release uses %s by local(\"%s\"): a registry library's release names the libraries it uses by "
                        "their registry names\n", user.c_str(), use.name.c_str(), use.path.c_str());
        return false;
      }
      // A used library's use(NAME, local(PATH)) names a library inside the directory that holds it,
      // its own or a sibling's (minizip's "../zlib"); the project's own build.kpp may name any
      // (docs/design.md, "What a library's build.kpp can do").
      if (!use.path.empty() && !fs::equivalent(by, project, ec) && !isInside(by.parent_path(), directory))
      {
        fprintf(stderr, "%s: error: the library %s is used from %s, outside %s: a used library's use() paths stay in the directory that holds it\n",
                user.c_str(), use.name.c_str(), directory.string().c_str(), fs::absolute(by.parent_path(), ec).lexically_normal().string().c_str());
        return false;
      }
      auto same = std::find_if(found.begin(), found.end(), [&](const Found& f) { return f.name == use.name; });
      if (same != found.end() && same->directory != directory)
      {
        fprintf(stderr, "%s: error: the library %s is used from %s, and from %s by %s; a program has one copy of each library\n",
                user.c_str(), use.name.c_str(), directory.string().c_str(), same->directory.string().c_str(), same->by.c_str());
        return false;
      }
      if (!fs::is_regular_file(directory / "build.kpp", ec))
      {
        fprintf(stderr, "%s: error: the library %s: %s has no build.kpp\n", user.c_str(), use.name.c_str(), directory.string().c_str());
        return false;
      }
      // Its description kept in the using project's build (an installed kpp's libraries, under
      // C:\Program Files\kpp, are read-only; one name is one directory, as checked above), made once in a
      // resolution, its minimum kpp checked once (Registry::descriptions).
      fs::path cache = project / "build" / "kpp" / "uses" / use.name;
      auto [described, fresh] = registry.descriptions.try_emplace(descriptionKey(directory, cache));
      if (fresh)
      {
        bool newEnough = true;
        for (const std::string& minimum : literalMinimums(readText(directory / "build.kpp")))
          newEnough = newEnough && kppNewEnough(minimum, (directory / "build.kpp").string(), "the library " + use.name);
        Request serverless = request; // no compile server left running in a library for its description
        serverless.server = false;
        if (!newEnough || !describe(directory, serverless, described->second, cache))
        {
          registry.descriptions.erase(described); // (described again in a later pass, which says so again)
          return false;
        }
      }
      const Description& d = described->second;
      const KppLibrary* library = nullptr;
      for (const KppLibrary& l : d.libraries)
        if (l.name == use.name)
          library = &l;
      if (!library)
      {
        fprintf(stderr, "%s: error: it declares no library %s (project.library(\"%s\")), which %s uses\n",
                (directory / "build.kpp").string().c_str(), use.name.c_str(), use.name.c_str(), user.c_str());
        return false;
      }
      if (!d.cLibraries.empty())
      {
        fprintf(stderr, "%s: error: the library %s declares C libraries, which a used library cannot have yet\n",
                (directory / "build.kpp").string().c_str(), use.name.c_str());
        return false;
      }
      std::vector<unsigned long> have, need;
      if (!versionNumbers(library->version, have))
      {
        fprintf(stderr, "%s: error: the library %s has version \"%s\", not major.minor.patch\n",
                (directory / "build.kpp").string().c_str(), use.name.c_str(), library->version.c_str());
        return false;
      }
      // A release is what its store's index says: its build.kpp's version and revision are the index's.
      if (const Locked* chosen = fromRegistry ? registry.chosen(use.name) : nullptr;
          chosen && (library->version != chosen->version || library->revision != (chosen->revision ? std::to_string(chosen->revision) : "")))
      {
        fprintf(stderr, "%s: error: the release of %s %s#%ld declares %s#%s: the store's index and the release disagree\n",
                (directory / "build.kpp").string().c_str(), use.name.c_str(), chosen->version.c_str(), chosen->revision, library->version.c_str(),
                library->revision.empty() ? "0" : library->revision.c_str());
        return false;
      }
      if (!use.minimum.empty() && (!versionNumbers(use.minimum, need) || have < need))
      {
        fprintf(stderr, "%s: error: it uses the library %s %s or later, and %s has %s\n", user.c_str(), use.name.c_str(),
                use.minimum.c_str(), directory.string().c_str(), library->version.c_str());
        return false;
      }
      // minimum-kpp against kpp's own version (kppNewEnough).
      if (!kppNewEnough(library->minimumKpp, (directory / "build.kpp").string(), "the library " + use.name))
        return false;
      std::vector<std::pair<std::string, std::string>> configs;
      for (const std::string& c : use.configs)
        configs.push_back({c, "use(\"" + use.name + "\") in " + user});
      if (same != found.end())
      {
        same->configs.insert(same->configs.end(), configs.begin(), configs.end());
        continue;
      }
      found.push_back({use.name, directory, user, library->options, configs, library->uses});
      ProjectLibrary& used = libraries.emplace_back(ProjectLibrary{use.name, {}, library->unscoped});
      used.systemLibraries = library->systemLibraries;
      used.thisReference = library->thisReference;
      used.platforms = library->platforms;
      used.directory = directory.string();
      used.version = library->version + (library->revision.empty() || library->revision == "0" ? "" : "#" + library->revision);
      used.license = library->license;
      for (const std::string& c : library->cIncludes) // (absolute, a platform's kept before it)
      {
        std::string path = entryPath(c);
        used.cIncludes.push_back(c.substr(0, c.size() - path.size()) + rooted(directory, path).lexically_normal().string());
      }
      fs::path buildFile = directory / "build.kpp";
      for (const std::string& r : library->roots)
      {
        fs::path at = rooted(directory, r).lexically_normal();
        used.roots.push_back(at.string());
        // A root that holds the library's directory (`root(".")`, a converted library's) would take
        // its build.kpp for a source.
        fs::path inside = buildFile.lexically_relative(at);
        if (!inside.empty() && *inside.begin() != ".." &&
            std::find(used.excluded.begin(), used.excluded.end(), buildFile.string()) == used.excluded.end())
          used.excluded.push_back(buildFile.string());
      }
      if (!resolveUses(project, directory, library->uses, request, registry, found, libraries))
        return false;
    }
    return true;
  }

  // Every executable's and library's uses (resolveUses), their roots added to its own.
  // Who set a config:: constant, for messages and `kpp options`.
  std::string setBy(const std::string& from, const Program& p)
  {
    if (from == "project") return "the project (project.config)";
    if (from == "configuration") return "the configuration " + p.configuration;
    if (from == "target") return "the target " + p.name;
    if (from == "cell") return "configure() for " + p.name + " " + p.configuration;
    return from;
  }

  // The options of the libraries a cell uses (used, from resolveUses), each with its value: its
  // default, then what use() gave, the project, the configuration, the target, configure(), and the
  // command line (`--config LIB::NAME=VALUE`), the later one winning. Each value is added to the
  // cell's constants as LIB::NAME, which the library reads as config::LIB::NAME. False with error
  // for an option nothing sets that has no default, a value of the wrong type or not among the
  // allowed ones, and a LIB::NAME no used library declares (allUsed: every library some cell
  // uses, whose options the project's constants may set for the other cells too).
  bool applyOptions(Program& p, const std::vector<Found>& used, const std::vector<std::string>& allUsed, const Request& request,
                    std::string& error)
  {
    std::vector<std::pair<std::string, std::string>> set; // LIB::NAME=VALUE, who set it; in order
    for (size_t i = 0; i < p.configs.size(); ++i)
      if (p.configs[i].find("::") != std::string::npos)
        set.push_back({p.configs[i], setBy(i < p.configFrom.size() ? p.configFrom[i] : "", p)});
    for (size_t i = 0; i + 1 < request.passed.size(); ++i)
      if (request.passed[i] == "--config" && request.passed[i + 1].find("::") != std::string::npos)
        set.push_back({request.passed[i + 1], "the command line (--config)"});
    std::string cell = p.name + " " + p.configuration;
    auto split = [](const std::string& item, std::string& name, std::string& value)
    {
      size_t equals = item.find('=');
      name = item.substr(0, equals);
      value = equals == std::string::npos ? "" : item.substr(equals + 1);
    };
    for (const auto& [item, by] : set)
    {
      std::string name, value;
      split(item, name, value);
      std::string library = name.substr(0, name.find("::")), option = name.substr(name.find("::") + 2);
      const Found* f = nullptr;
      for (const Found& candidate : used)
        if (candidate.name == library)
          f = &candidate;
      if (!f && std::find(allUsed.begin(), allUsed.end(), library) == allUsed.end())
      {
        error = name + " is set by " + by + ", and no library " + library + " is used";
        return false;
      }
      if (f && std::none_of(f->options.begin(), f->options.end(), [&](const Option& o) { return o.name == option; }))
      {
        std::string known;
        for (const Option& o : f->options)
          known += (known.empty() ? "" : ", ") + o.name;
        error = name + " is set by " + by + ", and the library " + library + " has no option " + option + " (its options: " +
                (known.empty() ? "none" : known) + ")";
        return false;
      }
    }
    for (const Found& f : used)
    {
      for (const auto& [item, by] : f.configs)
      {
        std::string name, value;
        split(item, name, value);
        if (std::none_of(f.options.begin(), f.options.end(), [&](const Option& o) { return o.name == name; }))
        {
          error = by + " sets " + name + ", and the library " + f.name + " has no option " + name;
          return false;
        }
      }
      for (const Option& o : f.options)
      {
        ProjectOption result{f.name, o.name, o.declaredType.empty() ? o.type : o.declaredType, o.defaultValue, o.defaultValue, o.required ? "" : "the default", o.description, o.required, o.allowed};
        for (const auto& [item, by] : f.configs)
        {
          std::string name, value;
          split(item, name, value);
          if (name == o.name)
            result.value = value, result.setBy = by;
        }
        for (const auto& [item, by] : set)
        {
          std::string name, value;
          split(item, name, value);
          if (name == f.name + "::" + o.name)
            result.value = value, result.setBy = by;
        }
        std::string qualified = f.name + "::" + o.name;
        if (result.setBy.empty())
        {
          error = "the library " + f.name + " needs its option " + o.name + " (" + o.type + ": " + o.description + "), which nothing sets for " +
                  cell + "; set it with use(\"" + f.name + "\").config(\"" + o.name + "\", VALUE), config(\"" + qualified +
                  "\", VALUE) of the project, a configuration or a target, or kpp --config " + qualified + "=VALUE";
          return false;
        }
        char* end = nullptr;
        bool ok = o.type == "bool" ? result.value == "true" || result.value == "false"
                  : o.type == "int" ? (strtoll(result.value.c_str(), &end, 0), !result.value.empty() && end && *end == 0)
                                    : o.allowed.empty() || std::find(o.allowed.begin(), o.allowed.end(), result.value) != o.allowed.end();
        if (!ok)
        {
          std::string allowed;
          for (const std::string& a : o.allowed)
            allowed += (allowed.empty() ? "" : ", ") + a;
          error = qualified + " is " + result.value + " (set by " + result.setBy + "), which is not " +
                  (o.type == "bool" ? "true or false" : o.type == "int" ? "an int" : "one of its values: " + allowed);
          return false;
        }
        p.configs.push_back(qualified + "=" + result.value);
        p.configFrom.push_back("option");
        p.options.push_back(result);
      }
    }
    return true;
  }

  // The libraries of found (resolveUses') that a build for platform has: those that uses reach by uses of every
  // platform or of that one (use(NAME, Platform)), and by the libraries' own uses so. Every use is resolved whatever
  // the platform, so that build.lock is the same whichever platform a build is for.
  static std::set<std::string> usedFor(const std::string& platform, const std::vector<Use>& uses,
                                       const std::vector<Found>& found)
  {
    std::set<std::string> reached;
    std::vector<const std::vector<Use>*> pending = {&uses};
    while (!pending.empty())
    {
      const std::vector<Use>* next = pending.back();
      pending.pop_back();
      for (const Use& u : *next)
        if ((u.platforms.empty() || std::find(u.platforms.begin(), u.platforms.end(), platform) != u.platforms.end()) &&
            reached.insert(u.name).second)
          for (const Found& f : found)
            if (f.name == u.name)
              pending.push_back(&f.uses);
    }
    return reached;
  }

  // A build's libraries and their options for its platform (usedFor): the others are left out. self, a library
  // whose tests are built, stays.
  static void keepUsedFor(const std::string& platform, const std::vector<Use>& uses, std::vector<Found>& found,
                          std::vector<ProjectLibrary>& libraries, const std::string& self = "")
  {
    std::set<std::string> kept = usedFor(platform, uses, found);
    std::erase_if(libraries, [&](const ProjectLibrary& l) { return !kept.count(l.name); });
    std::erase_if(found, [&](const Found& f) { return f.name != self && !kept.count(f.name); });
  }

  // The descriptions of the libraries that uses reach, made at once before resolveUses asks for each in turn, each in
  // a kpp process of its own (the game's 14 took 0.51 s one after another), the machine's threads shared out among
  // them, and put into descriptions, where resolveUses looks (Registry::descriptions): where all are made already, to
  // look at each (its key, its sources' config:: declarations) is a millisecond too, 14 of the 130 that a small edit of
  // the game took until 2026-12-30. A level at a time, given the first (each user's directory with its uses): the libraries it uses, then those
  // they use. Only where resolveUses looks first (a use's local() path, the project's libraries/NAME, a
  // sibling in a libraries directory, kpp's own); a library of the registry, one whose build.kpp asks for a later
  // kpp, and a description that fails or says anything are left to resolveUses, which describes them as before and
  // says what they say. A guess that resolveUses does not take costs time, never an answer: a description is
  // kept with the key of all it depends on.
  static void describeUsesAhead(const fs::path& project, const Request& request, std::vector<std::pair<fs::path, const std::vector<Use>*>> level,
                                std::map<std::string, Description>& descriptions)
  {
    Request serverless = request; // (as resolveUses describes them)
    serverless.server = false;
    std::error_code ec;
    auto hasBuild = [&](const fs::path& directory) { return fs::is_regular_file(directory / "build.kpp", ec); };
    std::set<std::string> seen;
    while (!level.empty())
    {
      std::vector<std::pair<fs::path, std::string>> jobs; // (a library's directory, its name)
      for (const auto& [by, uses] : level)
        for (const Use& use : *uses)
        {
          fs::path directory = use.path.empty() ? project / "libraries" / use.name : rooted(by, use.path);
          if (use.path.empty() && !hasBuild(directory) && by.parent_path().filename() == "libraries")
            directory = by.parent_path() / use.name;
          if (use.path.empty() && !hasBuild(directory))
            directory = defaultLibraries(compilerPath()) / use.name;
          if (!hasBuild(directory))
            continue;
          directory = fs::absolute(directory, ec).lexically_normal();
          if (!seen.insert(use.name).second) // (one cache per name: a name in two directories, an error, is resolveUses')
            continue;
          bool newEnough = true;
          std::string own = ::kppVersion();
          std::vector<unsigned long> have, need;
          for (const std::string& minimum : literalMinimums(readText(directory / "build.kpp")))
            newEnough = newEnough && versionNumbers(own.substr(0, own.find('+')), have) && versionNumbers(minimum, need) &&
                        !(have < need);
          if (newEnough)
            jobs.push_back({directory, use.name});
        }
      std::vector<uint8_t> made(jobs.size(), 0);
      std::vector<Description> described(jobs.size());
      auto cacheOf = [&](const std::string& name) { return project / "build" / "kpp" / "uses" / name; };
      // (a small build.kpp's description gains nothing from more threads than two: the game's 14 at once took 0.20 s with
      // the machine's 32 each, 0.13 s with two)
      const unsigned machine = std::max(1u, std::thread::hardware_concurrency()), threads = std::max(2u, machine / std::max(1u, unsigned(jobs.size())));
      std::atomic<size_t> next{0};
      auto worker = [&]
      {
        for (size_t i = next.fetch_add(1); i < jobs.size(); i = next.fetch_add(1))
          try
          {
            made[i] = describe(jobs[i].first, serverless, described[i], cacheOf(jobs[i].second), true, threads);
          }
          catch (const std::exception&) // (a directory that cannot be read: resolveUses' own look says it)
          {
          }
      };
      std::vector<std::thread> others;
      for (size_t t = 1; t < std::min<size_t>(jobs.size(), machine); ++t)
        others.emplace_back(worker);
      worker();
      for (std::thread& t : others)
        t.join();
      level.clear();
      for (size_t i = 0; i < jobs.size(); ++i)
        if (made[i])
        {
          // (the uses of the next level point into them)
          const std::string key = descriptionKey(jobs[i].first, cacheOf(jobs[i].second));
          const Description& kept = descriptions.insert_or_assign(key, std::move(described[i])).first->second;
          for (const KppLibrary& l : kept.libraries)
            level.push_back({jobs[i].first, &l.uses});
        }
    }
  }

  // Every executable's and library's uses (resolveUses), the libraries kept with it, and every
  // cell's library options (applyOptions); a library's are applied when its tests are built
  // (libraryProgram). A cell has the libraries its platform's builds use (keepUsedFor).
  bool resolveUses(const fs::path& root, const Request& request, Description& d)
  {
    std::vector<std::pair<fs::path, const std::vector<Use>*>> users;
    for (const Program& p : d.programs)
      users.push_back({root, &p.uses});
    for (const KppLibrary& l : d.libraries)
      users.push_back({root, &l.uses});
    // The registry's libraries (Registry.cpp): a use() that needs a later release of a library chosen earlier
    // starts the resolution again, with that minimum (minimal version selection), until nothing changes.
    Registry registry(root, request);
    if (!registry.load())
      return false;
    describeUsesAhead(root, request, users, registry.descriptions);
    std::vector<std::vector<Found>> founds;
    std::vector<std::string> allUsed;
    for (int pass = 1;; ++pass)
    {
      registry.startPass();
      founds.clear();
      allUsed.clear();
      bool resolved = true;
      // (most cells use what another does, the game's 50 all: they were resolved one by one until 2026-12-30, 6 ms of every build)
      struct Resolved
      {
        const std::vector<Use>* uses;
        std::vector<Found> found;
        std::vector<ProjectLibrary> libraries;
      };
      std::vector<Resolved> distinct;
      for (Program& p : d.programs)
      {
        auto same = std::find_if(distinct.begin(), distinct.end(), [&](const Resolved& r) { return *r.uses == p.uses; });
        if (same == distinct.end())
        {
          same = distinct.insert(distinct.end(), Resolved{&p.uses, {}, {}});
          if (!(resolved = resolveUses(root, root, p.uses, request, registry, same->found, same->libraries)))
            break;
        }
        std::vector<Found> found = same->found;
        p.kppLibraries = same->libraries;
        for (const Found& f : found)
          if (std::find(allUsed.begin(), allUsed.end(), f.name) == allUsed.end())
            allUsed.push_back(f.name);
        keepUsedFor(p.platform.empty() ? targetPlatform(p, request) : p.platform, p.uses, found, p.kppLibraries);
        founds.push_back(found);
      }
      for (KppLibrary& l : d.libraries)
      {
        if (!resolved)
          break;
        std::vector<Found> found = {{l.name, fs::absolute(root).lexically_normal(), (root / "build.kpp").string(), l.options}};
        l.kppLibraries.clear();
        resolved = resolveUses(root, root, l.uses, request, registry, found, l.kppLibraries);
        l.used = found;
      }
      if (resolved)
        break;
      if (!registry.restart)
        return false;
      if (pass == 1000)
      {
        fprintf(stderr, "%s: error: the registry's libraries were chosen 1000 times and did not settle\n", (root / "build.kpp").string().c_str());
        return false;
      }
    }
    if (!registry.finish())
      return false;
    for (size_t i = 0; i < d.programs.size(); ++i)
    {
      std::string error;
      if (!applyOptions(d.programs[i], founds[i], allUsed, request, error))
      {
        fprintf(stderr, "%s: error: %s\n", (root / "build.kpp").string().c_str(), error.c_str());
        return false;
      }
    }
    return true;
  }

  // kpp's arguments for one executable of one configuration.
  const CLibrary* findLibrary(const Description& d, const std::string& name)
  {
    for (const CLibrary& c : d.cLibraries)
      if (c.name == name)
        return &c;
    return nullptr;
  }

  // A library's program in a configuration: the configuration's options, the library's roots and
  // test roots as the program's own (inside the library its names are bare, its tests' too), the
  // libraries it uses for the platform it is built for (keepUsedFor), and its own options and its
  // libraries' (applyOptions). False, the error printed, when an option is wrong.
  bool libraryProgram(const fs::path& root, const Configuration& c, const KppLibrary& l, const Request& request, Program& p)
  {
    static_cast<Configuration&>(p) = c;
    p.name = l.name;
    p.configuration = c.name;
    p.roots = l.roots;
    p.roots.insert(p.roots.end(), l.testRoots.begin(), l.testRoots.end());
    p.kppLibraries = l.kppLibraries;
    p.systemLibraries = l.systemLibraries; // its own, which its tests link as its users do
    p.cIncludes = l.cIncludes; // (relative to its directory, the project's)
    p.thisReference = l.thisReference;
    std::vector<std::string> allUsed;
    for (const Found& f : l.used)
      allUsed.push_back(f.name);
    std::vector<Found> used = l.used;
    keepUsedFor(targetPlatform(p, request), l.uses, used, p.kppLibraries, l.name);
    std::string error;
    if (applyOptions(p, used, allUsed, request, error))
      return true;
    fprintf(stderr, "%s: error: %s\n", (root / "build.kpp").string().c_str(), error.c_str());
    return false;
  }
}
