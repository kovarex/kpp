// ConvertToKpp.inl: convertToKpp: every file converted and written.
// Part of convert.cpp, included where it stood (a file of its own since 2026-11-05, moved without a change).

std::string convertToKpp(const std::vector<ConvertInput>& inputs, GlobalScope& global, const SymbolTable& symbols,
                         const std::vector<std::filesystem::path>& roots, const std::filesystem::path& outDir,
                         const std::filesystem::path& overridesDir, const SourceConfiguration* configuration,
                         const std::filesystem::path& libraryDir, const std::filesystem::path& baseDir)
{
  useTheBuildsWindowsNames(); // (LoadLibraryW ... in a build that defines UNICODE)
  // A file's key is its root's name and its path below it (relativeTo): its overrides are found by it, and it is written
  // at it, or with --convert-base below the path of the root of that name (outputKey). Roots that the keys cannot tell
  // apart are an error, and nothing is written: with --convert-base, of two roots of one name the last one's path was
  // taken for both, so the files of the other were written below it, and two files of one key were one output, silently
  // (Unreal's TargetPlatform/Public and DerivedDataCache/Public, 2026-12-02).
  convertErrors = 0;
  {
    std::error_code ec;
    std::filesystem::path base = std::filesystem::absolute(baseDir, ec).lexically_normal();
    auto belowBase = [&](const std::filesystem::path& r)
    {
      std::filesystem::path rel = r.lexically_relative(base);
      return !baseDir.empty() && !rel.empty() && rel.native()[0] != '.';
    };
    std::map<std::string, std::filesystem::path> rootNamed; // a root's name -> its directory (a file's, given alone)
    for (const auto& root : roots)
    {
      std::filesystem::path r = std::filesystem::absolute(root, ec).lexically_normal();
      if (!std::filesystem::is_directory(r, ec))
        r = r.parent_path();
      std::string name = r.filename().generic_string();
      if (name.empty())
      {
        // (A root written with a separator at its end, or `.`: its files' keys have no root's name, so --convert-base,
        // which finds a root's path by its name, wrote them below the output's top, not at the root's path, silently.)
        if (belowBase(r))
        {
          fprintf(stderr,
                  "error: the root %s has no name (it ends with a separator), and --convert-base finds a root's path by its name: "
                  "its files would be written below the output's top, not at its path; give the root without the separator at its end\n",
                  root.generic_string().c_str());
          ++convertErrors;
        }
        continue;
      }
      auto [named, added] = rootNamed.emplace(name, r);
      if (!added && pathKeyOf(named->second) != pathKeyOf(r) && (belowBase(named->second) || belowBase(r)))
      {
        fprintf(stderr,
                "error: the roots %s and %s are both named %s, and --convert-base finds a root's path by its name: the files of one "
                "would be written below the other; give a directory above or below one of them as the root\n",
                named->second.generic_string().c_str(), r.generic_string().c_str(), name.c_str());
        ++convertErrors;
      }
    }
    std::map<std::string, const ConvertInput*> keyed;
    for (const ConvertInput& in : inputs)
      if (!convertErrors && in.parsed && !in.parsed->isImported && in.path.string().rfind("<", 0) != 0)
      {
        auto [other, added] = keyed.emplace(relativeTo(in.path, roots), &in);
        if (!added && pathKeyOf(other->second->path) != pathKeyOf(in.path))
        {
          fprintf(stderr,
                  "%s: error: this file and %s are both %s, below roots of one name: a converted file is written at its key, its "
                  "root's name and its path below it, by which its overrides are found, so the two would be one; give a directory above "
                  "or below one of the roots\n",
                  in.path.generic_string().c_str(), other->second->path.generic_string().c_str(), other->first.c_str());
          ++convertErrors;
        }
      }
    if (convertErrors)
      return "Files written: 0\n";
  }
  struct Piece
  {
    std::string text;
    Counts counts;
    std::vector<std::string> cImports;
    std::vector<std::string> todos;
    std::string source;
    bool header;
    bool scopeInterface = false; // converted from an interface header (overrides/interface.txt)
    std::vector<std::string> scopeFunctions; // and its functions
    bool catchTests = false; // its file includes Catch2's header (CatchTests.inl)
  };
  std::map<std::string, std::vector<Piece>> outputs; // output path -> header piece(s) then source piece(s)
  Counts total;
  // The C headers whose function-like macros the converted code uses (overrides/expand-macros.txt:
  // one path per line, # starts a comment). Those of a line `included PATH` are expanded only in the
  // files that include one of the headers of PATH's directory listed so, directly or through a
  // converted header, as only those see them in C++ (Lua's internals: lobject.h's hvalue, ...).
  std::map<std::string, std::pair<std::vector<std::string>, std::string>> headerMacros;
  std::map<std::string, std::string> headerAliases; // their object-like macros that name another identifier
  std::map<std::string, std::string> headerObjects; // and those that are string literals or a qualified name (LUA_NUMBER_FMT)
  std::map<std::string, std::vector<std::filesystem::path>> includedHeaders; // by directory
  // A C library's interface (overrides/c-headers.txt, file names: zlib's zlib.h and zconf.h): headers
  // that stay C. They are parsed with the library, not written, and an include of one imports it.
  std::set<std::string> cInterfaceHeaders;
  // `zstd.h kpp_zstd.h`: an include of zstd.h imports kpp_zstd.h, a header of the overrides that
  // configures it as the library's files do before their includes (`#define
  // ZSTD_STATIC_LINKING_ONLY`), written beside the converted files: kpp's import has no defines.
  std::map<std::string, std::string> cConfiguredImports;
  if (!overridesDir.empty())
  {
    std::string headersList;
    if (readFile(overridesDir / "c-headers.txt", headersList))
      for (size_t pos = 0; pos < headersList.size();)
      {
        size_t end = headersList.find('\n', pos);
        if (end == std::string::npos)
          end = headersList.size();
        std::string line = headersList.substr(pos, end - pos);
        pos = end + 1;
        size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        if (a != std::string::npos && line[a] != '#')
        {
          std::string entry = line.substr(a, b - a + 1);
          size_t space = entry.find_first_of(" \t");
          std::string header = entry.substr(0, space);
          cInterfaceHeaders.insert(header);
          if (space != std::string::npos)
            cConfiguredImports[header] = entry.substr(entry.find_first_not_of(" \t", space));
        }
      }
  }
  // A scoped C library's interface (overrides/interface.txt, file names: zstd's zstd.h and
  // zstd_errors.h, design.md 16): headers converted into the library's scope, their number macros
  // its constants, which every file's uses write by name (cScopeConstants, filled as the headers are
  // converted, before the other files).
  std::set<std::string> cScopeHeaders;
  std::map<std::string, std::string> cScopeConstants;
  // The scoped libraries the program uses (--convert-library): their names, by library.
  std::map<std::string, std::string> scopedLibraryNames;
  std::set<std::string> scopedLibraries;
  std::set<std::string> scopedHeaders; // their interface headers' names
  // What an include of a scoped library's header still imports, by the header's name and by the
  // library's: its library's C imports (its c-imports.kpp's). A user took C's headers through the
  // library's header (Lua's override_printf.h included trio.h, and with it limits.h's UCHAR_MAX), and
  // keeps them when the header itself is the library's.
  std::map<std::string, std::vector<std::string>> scopedHeaderImports;
  for (const auto& [library, dir] : convertLibraries)
  {
    scopedLibraries.insert(library);
    std::set<std::string> headers;
    for (const std::string& name : scopedNamesOf(dir, headers))
      scopedLibraryNames.emplace(name, library);
    scopedHeaders.insert(headers.begin(), headers.end());
    std::vector<std::string> imports;
    if (std::string text; readFile(dir / "c-imports.kpp", text))
      for (size_t at = text.find("import \""); at != std::string::npos; at = text.find("import \"", at + 1))
      {
        size_t start = at + 8, end = text.find('"', start);
        if (end != std::string::npos)
          imports.push_back(text.substr(start, end - start));
      }
    scopedHeaderImports[library] = imports;
    for (const std::string& header : headers)
      scopedHeaderImports[header] = imports;
  }
  // (a name the program or its C imports declare is theirs, as a bare name resolves: Windows' BYTE,
  // which zstd's mem.h declares too; the library's is reached qualified only)
  // (but the library's own interface headers given to parse with a C library that uses it: minizip's
  // zlib.h, whose names are zlib's)
  if (!scopedLibraryNames.empty())
    for (const ConvertInput& in : inputs)
      if (in.parsed && !scopedHeaders.count(in.path.filename().string()))
        for (Decl* d : in.parsed->decls)
        {
          if (redeclaresScoped(d, symbols, scopedLibraryNames))
            continue; // (the library's, removed where the file is converted)
          const QualifiedName* name = d->kind == NodeKind::FunctionDecl ? &static_cast<FunctionDecl*>(d)->name
                                      : d->kind == NodeKind::ClassDecl  ? &static_cast<ClassDecl*>(d)->name
                                      : d->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(d)->name
                                      : d->kind == NodeKind::EnumDecl     ? &static_cast<EnumDecl*>(d)->name
                                                                          : nullptr;
          if (name && name->parts.size() == 1 && name->last().symbol != UINT32_MAX)
            scopedLibraryNames.erase(std::string(symbols.name(name->last().symbol)));
          else if (d->kind == NodeKind::UsingAliasDecl)
            scopedLibraryNames.erase(std::string(symbols.name(static_cast<UsingAliasDecl*>(d)->name)));
          if (d->kind == NodeKind::EnumDecl)
            for (Decl* e : static_cast<EnumDecl*>(d)->enumerators)
              scopedLibraryNames.erase(std::string(symbols.name(static_cast<EnumeratorDecl*>(e)->name)));
        }
  if (!overridesDir.empty())
  {
    std::string list;
    if (readFile(overridesDir / "interface.txt", list))
      for (size_t pos = 0; pos < list.size();)
      {
        size_t end = list.find('\n', pos);
        if (end == std::string::npos)
          end = list.size();
        std::string line = list.substr(pos, end - pos);
        pos = end + 1;
        size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        if (a != std::string::npos && line[a] != '#')
          cScopeHeaders.insert(line.substr(a, b - a + 1));
      }
  }
  if (!overridesDir.empty())
  {
    std::string list;
    if (readFile(overridesDir / "expand-macros.txt", list))
    {
      std::vector<std::filesystem::path> headers;
      for (size_t pos = 0; pos < list.size();)
      {
        size_t end = list.find('\n', pos);
        if (end == std::string::npos)
          end = list.size();
        std::string line = list.substr(pos, end - pos);
        pos = end + 1;
        size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        if (a == std::string::npos || line[a] == '#')
          continue;
        std::string entry = line.substr(a, b - a + 1);
        if (entry.rfind("included ", 0) == 0)
        {
          std::filesystem::path path = entry.substr(entry.find_first_not_of(" \t", 9));
          includedHeaders[path.parent_path().string()].push_back(path);
        }
        else
          headers.push_back(entry);
      }
      headerMacros = readHeaderMacros(headers, nullptr, &headerAliases, &headerObjects);
    }
  }
  // The tests the conversion leaves out (overrides/left-out-tests.txt: `Suite/Test: why` per line,
  // # starts a comment; FileConverter::leftOutTests).
  std::map<std::string, std::string> leftOutTests;
  std::set<std::string> leftOutTestsFound, suitesConverted;
  if (!overridesDir.empty())
  {
    std::string list;
    if (readFile(overridesDir / "left-out-tests.txt", list))
      for (size_t pos = 0; pos < list.size();)
      {
        size_t end = list.find('\n', pos);
        if (end == std::string::npos)
          end = list.size();
        std::string line = list.substr(pos, end - pos);
        pos = end + 1;
        size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        if (a == std::string::npos || line[a] == '#')
          continue;
        line = line.substr(a, b - a + 1);
        size_t colon = line.find(':');
        size_t why = colon == std::string::npos ? std::string::npos : line.find_first_not_of(" \t", colon + 1);
        if (colon == std::string::npos || line.find('/') > colon || why == std::string::npos)
        {
          fprintf(stderr, "convert: %s: `%s` is not `Suite/Test: why`\n", (overridesDir / "left-out-tests.txt").generic_string().c_str(), line.c_str());
          continue;
        }
        std::string test = line.substr(0, colon);
        while (!test.empty() && isspace((unsigned char)test.back()))
          test.pop_back();
        leftOutTests[test] = line.substr(why);
      }
  }
  // The `implicit` marks the conversion leaves out (overrides/implicit-dropped.txt, `FILE: KEY` per line,
  // # starts a comment; FILE the output's key, KEY FileConverter::implicitKey's): a converting
  // constructor or conversion operator about which no build of the game asks whether it is explicit
  // (kpp's --implicit-uses, every platform and configuration; kovarex 2026-11-09), written without the
  // word, as kpp's explicit by default (design.md "Explicit by default"). programs/factorio/implicit-dropped.py writes it.
  std::map<std::string, std::set<std::string>> implicitDropped;
  std::map<std::string, std::set<std::string>> implicitDroppedFound;
  if (!overridesDir.empty())
  {
    std::string list;
    if (readFile(overridesDir / "implicit-dropped.txt", list))
      for (size_t pos = 0; pos < list.size();)
      {
        size_t end = list.find('\n', pos);
        if (end == std::string::npos)
          end = list.size();
        std::string line = list.substr(pos, end - pos);
        pos = end + 1;
        size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        if (a == std::string::npos || line[a] == '#')
          continue;
        line = line.substr(a, b - a + 1);
        size_t colon = line.find(": ");
        if (colon == std::string::npos || line.find("::") == std::string::npos || line.back() != ')')
        {
          fprintf(stderr, "convert: %s: `%s` is not `FILE: Class::name(parameters)`\n", (overridesDir / "implicit-dropped.txt").generic_string().c_str(),
                  line.c_str());
          continue;
        }
        implicitDropped[line.substr(0, colon)].insert(line.substr(colon + 2));
      }
  }
  // The game's own headers each input includes (the includes resolved against the including file's
  // directory, each root and each root's parent, as the game's include paths do), and the
  // function-like macros each header leaves defined: an input sees those of every header it
  // reaches, as C++ does, so that a .cpp expands the X-macro lists its header defines.
  using MacroMap = std::map<std::string, std::pair<std::vector<std::string>, std::string>>;
  auto pathKey = pathKeyOf;
  std::map<std::string, size_t> inputByPath;
  for (size_t k = 0; k < inputs.size(); ++k)
    if (inputs[k].parsed && !inputs[k].parsed->isImported && inputs[k].path.string().rfind("<", 0) != 0)
      inputByPath[pathKey(inputs[k].path)] = k;
  const std::vector<std::filesystem::path> cIncludes = cIncludeDirectories(overridesDir, roots); // (C libraries)
  std::vector<std::vector<size_t>> includedInputs(inputs.size());
  std::vector<std::set<std::string>> externalIncludes(inputs.size()); // the file names of the other includes
  // The includes written as a file of the including file's own directory that is converted too (Lua's
  // `#include "lua.h"` in lapi.c): the converted file, never an import, whatever its name.
  std::vector<std::set<std::string>> siblingIncludes(inputs.size());
  // Only the library's source files: its headers are included by the game's files too, which the
  // build compiles without it (StringUtil.cpp's lua_number2str and Benchmark.cpp's printf are the
  // C runtime's, not trio's).
  for (const auto& [key, k] : inputByPath)
    if (auto forced = forcedIncludes.find(inputs[k].path.parent_path().filename().string());
        forced != forcedIncludes.end() && (inputs[k].path.extension() == ".c" || inputs[k].path.extension() == ".cpp"))
      if (auto header = inputByPath.find(pathKey(inputs[k].path.parent_path() / forced->second)); header != inputByPath.end() && header->second != k)
        includedInputs[k].push_back(header->second);
  // A forced macro header (forcedMacroHeaders) comes first in every file of its project,
  // subdirectories too, as the build's /FI puts it.
  for (const auto& [project, forced] : forcedMacroHeaders)
  {
    size_t header = SIZE_MAX;
    for (const auto& [key, k] : inputByPath)
      if (relativeTo(inputs[k].path, roots) == forced)
        header = k;
    if (header != SIZE_MAX)
      for (const auto& [key, k] : inputByPath)
        if (k != header && relativeTo(inputs[k].path, roots).rfind(project, 0) == 0)
          includedInputs[k].insert(includedInputs[k].begin(), header);
  }
  for (const auto& [key, k] : inputByPath)
  {
    // (the includes of the branches the configuration keeps: the Windows controllers' headers
    // RazerChromaWindowsController.hpp includes under WIN32 are no Linux file's)
    const Preprocessed* decided = configuration ? configuration->impl->find(inputs[k].path) : nullptr;
    std::string_view t = decided ? std::string_view(decided->configured) : inputs[k].text;
    // `#include`, or `#  include` (zlib's trees.c, indented under its #if)
    for (size_t at = t.find("include"); at != std::string_view::npos; at = t.find("include", at + 7))
    {
      size_t hash = at;
      while (hash > 0 && (t[hash - 1] == ' ' || t[hash - 1] == '\t'))
        --hash;
      if (hash == 0 || t[hash - 1] != '#')
        continue;
      size_t lineStart = hash - 1;
      while (lineStart > 0 && (t[lineStart - 1] == ' ' || t[lineStart - 1] == '\t'))
        --lineStart;
      if (lineStart > 0 && t[lineStart - 1] != '\n')
        continue;
      size_t open = t.find_first_of("<\"\n", at + 7);
      if (open == std::string_view::npos || t[open] == '\n')
        continue;
      size_t close = t.find(t[open] == '<' ? '>' : '"', open + 1);
      if (close == std::string_view::npos || t.substr(open, close - open).find('\n') != std::string_view::npos)
        continue;
      std::filesystem::path name(std::string(t.substr(open + 1, close - open - 1)));
      std::vector<std::filesystem::path> candidates = {inputs[k].path.parent_path() / name};
      for (const auto& root : roots)
      {
        candidates.push_back(root / name);
        candidates.push_back(root.parent_path() / name);
      }
      if (inputs[k].c)
        for (const auto& directory : cIncludes)
          candidates.push_back(directory / name);
      bool converted = false;
      for (const auto& c : candidates)
        if (auto it = inputByPath.find(pathKey(c)); it != inputByPath.end() && it->second != k)
        {
          includedInputs[k].push_back(it->second);
          converted = true;
          if (&c == &candidates[0] && !name.has_parent_path())
            siblingIncludes[k].insert(name.string());
          // (C: any converted file of the library, by whatever name: zstd's "zstd_internal.h", which
          // the game's rule would take for zstd's interface by its prefix)
          else if (inputs[k].c && !cInterfaceHeaders.count(name.filename().string()))
            siblingIncludes[k].insert(name.string());
          break;
        }
      if (!converted)
        externalIncludes[k].insert(name.filename().string());
    }
  }
  // An includer macro header (includerMacroHeaders) comes first in the header that relies on it, once
  // every file that includes that header has been seen to include the macro header before it.
  for (const auto& [user, provider] : includerMacroHeaders)
  {
    size_t header = SIZE_MAX, macros = SIZE_MAX;
    for (const auto& [key, k] : inputByPath)
    {
      std::string path = relativeTo(inputs[k].path, roots);
      if (path == user)
        header = k;
      else if (path == provider)
        macros = k;
    }
    if (header == SIZE_MAX || macros == SIZE_MAX)
      continue;
    bool everyIncluder = true;
    for (const auto& [key, k] : inputByPath)
    {
      const std::vector<size_t>& included = includedInputs[k];
      auto at = std::find(included.begin(), included.end(), header);
      if (at != included.end() && std::find(included.begin(), at, macros) == at)
      {
        fprintf(stderr, "convert: %s includes %s without including %s before it, whose macros that header uses (includerMacroHeaders)\n",
                relativeTo(inputs[k].path, roots).c_str(), user.c_str(), provider.c_str());
        everyIncluder = false;
      }
    }
    if (everyIncluder)
      includedInputs[header].insert(includedInputs[header].begin(), macros);
  }
  // The headers that no file includes, directly or through other headers, from the sources the
  // build compiles, the files given alone and the force-included headers: the C++ build never
  // compiles them, so they are left out. Dead code that kpp, compiling every file, would compile:
  // ShaderProgram.hpp (the OpenGL renderer's) names the namespace VertexLayout as a type,
  // ItemStackChangeWatcher.hpp assigns an ItemWithQualityID to an ItemID. The includes are read
  // from the text, those in dropped #if branches too, so no header that may be included goes.
  // C: an #if name that nothing defines is undefined only where the library's undefined.txt says
  // the C build leaves it so; any other is an error, an #if the conversion may answer otherwise than C.
  if (configuration && configuration->impl->cBuild)
  {
    std::map<std::string, std::string> unknown; // name -> where first
    for (size_t k = 0; k < inputs.size(); ++k)
      if (inputs[k].c && configuration->impl->results[k])
      {
        const Preprocessed& p = *configuration->impl->results[k];
        for (size_t n = 0; n < p.noteNames.size() && n < p.notes.size(); ++n)
          for (const std::string& name : p.noteNames[n])
            if (!configuration->impl->cKnownUndefined.count(name) && !unknown.count(name))
            {
              size_t at = std::min<size_t>(p.notes[n].first, inputs[k].text.size());
              unknown[name] = inputs[k].path.string() + ":" + std::to_string(1 + std::count(inputs[k].text.begin(), inputs[k].text.begin() + at, '\n'));
            }
      }
    for (const auto& [name, where] : unknown)
    {
      fprintf(stderr, "%s: error: an #if tests %s, which nothing the conversion reads defines and the library's undefined.txt does not list\n",
              where.c_str(), name.c_str());
      ++convertErrors;
    }
  }
  std::vector<bool> reached(inputs.size(), false);
  {
    std::vector<size_t> work;
    auto reach = [&](size_t k)
    {
      if (!reached[k])
      {
        reached[k] = true;
        work.push_back(k);
      }
    };
    for (const auto& [key, k] : inputByPath)
    {
      const std::filesystem::path& path = inputs[k].path;
      std::string ext = path.extension().string();
      std::string rel = relativeTo(path, roots);
      bool built = !fileForOtherPlatform(rel) && !filesNotBuilt.count((path.parent_path().filename() / path.filename()).generic_string());
      if (((ext == ".cpp" || ext == ".cc" || ext == ".c") && built) || forceIncludedHeaders.count(rel))
        reach(k);
    }
    for (const auto& root : roots)
      if (auto given = inputByPath.find(pathKey(root)); given != inputByPath.end()) // a file given alone (Lua/LuaCPPUtilities.hpp)
        reach(given->second);
    while (!work.empty())
    {
      size_t k = work.back();
      work.pop_back();
      for (size_t included : includedInputs[k])
        reach(included);
    }
  }
  // The macros of the `included` headers, each directory's together, and which directory each
  // header's file name belongs to.
  std::map<std::string, MacroMap> includedHeaderMacros;
  std::map<std::string, std::string> includedHeaderDirectory;
  for (const auto& [directory, paths] : includedHeaders)
  {
    includedHeaderMacros[directory] = readHeaderMacros(paths, nullptr, nullptr);
    for (const auto& path : paths)
      includedHeaderDirectory[path.filename().string()] = directory;
  }
  // Every function-like macro the converted files and the expanded C headers define, by name: what
  // callsFunction takes for no function.
  std::set<std::string> functionMacroNames;
  for (const auto& [name, macro] : headerMacros)
    functionMacroNames.insert(name);
  for (const auto& [directory, macros] : includedHeaderMacros)
    for (const auto& [name, macro] : macros)
      functionMacroNames.insert(name);
  for (const auto& [key, k] : inputByPath)
  {
    std::string_view t = inputs[k].text;
    for (size_t at = t.find("define"); at != std::string_view::npos; at = t.find("define", at + 6))
    {
      size_t hash = at;
      while (hash > 0 && (t[hash - 1] == ' ' || t[hash - 1] == '\t'))
        --hash;
      if (hash == 0 || t[hash - 1] != '#')
        continue;
      size_t n = at + 6;
      while (n < t.size() && (t[n] == ' ' || t[n] == '\t'))
        ++n;
      size_t e = n;
      while (e < t.size() && isIdentChar(t[e]))
        ++e;
      if (e > n && e < t.size() && t[e] == '(')
        functionMacroNames.insert(std::string(t.substr(n, e - n)));
    }
  }
  // The names of the values the converted files declare that may differ between an object-like macro's definition and a
  // use, or from one use to the next: a variable that is no constant, a local (each call's, a const one too), a data
  // member (each object's), a parameter, a binding, a template's constant parameter. A macro whose body names one is
  // written out at its uses (namesVaryingValue), not made a constant read once when the program starts. A constant is a
  // variable of a namespace's scope or a class's static one that is constexpr or const.
  std::set<std::string> varyingNames;
  {
    std::set<const Decl*> constants;
    std::function<void(Decl*, bool)> collectConstants = [&](Decl* d, bool member)
    {
      if (d->kind == NodeKind::NamespaceDecl)
        for (Decl* inner : static_cast<NamespaceDecl*>(d)->decls)
          collectConstants(inner, false);
      else if (d->kind == NodeKind::ClassDecl)
        for (Decl* inner : static_cast<ClassDecl*>(d)->members)
          collectConstants(inner, true);
      else if (d->kind == NodeKind::VariableDecl && (!member || (d->flags & DF_Static)))
      {
        Type* type = static_cast<VariableDecl*>(d)->type;
        if ((d->flags & DF_Constexpr) || (type && type->kind == NodeKind::ConstType && static_cast<ConstType*>(type)->isConst))
          constants.insert(d);
      }
    };
    for (const ConvertInput& in : inputs)
      if (in.parsed && !in.parsed->isImported)
        for (Decl* d : in.parsed->decls)
          collectConstants(d, false);
    auto vary = [&](uint32_t symbol) {
      if (symbol != UINT32_MAX)
        varyingNames.insert(std::string(symbols.name(symbol)));
    };
    for (const ConvertInput& in : inputs)
      if (in.parsed && !in.parsed->isImported)
        forEachNode(in.parsed->decls, [&](Node* n)
        {
          if (n->kind == NodeKind::ParamDecl)
            vary(static_cast<ParamDecl*>(n)->name);
          else if (n->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(n)->isType)
            vary(static_cast<TemplateParamDecl*>(n)->name);
          else if (n->kind == NodeKind::VariableDecl && !(static_cast<Decl*>(n)->flags & DF_Typedef) && !constants.count(static_cast<Decl*>(n)))
          {
            auto* v = static_cast<VariableDecl*>(n);
            if (!v->name.empty())
              vary(v->name.last().symbol);
            for (Expr* binding : v->structuredBindings)
              if (binding && binding->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(binding)->name.empty())
                vary(static_cast<NameExpr*>(binding)->name.last().symbol);
          }
        });
  }
  // The inputs another input includes (FileConverter::includedElsewhere).
  std::vector<bool> includedElsewhere(inputs.size(), false);
  for (const std::vector<size_t>& included : includedInputs)
    for (size_t j : included)
      includedElsewhere[j] = true;
  // The names the converted files declare functions by (FileConverter::declaredFunctionNames): those declared with a
  // return type, in namespaces and classes (a macro's use at a class's scope, `FOO(x);`, is read as a declaration
  // without one).
  std::set<std::string> declaredFunctionNames;
  std::set<std::string> variableTemplateNames; // (FileConverter::variableTemplateNames)
  std::map<std::string, std::pair<size_t, size_t>, std::less<>> fmtFormatFunctions; // (FileConverter::fmtFormatFunctions)
  std::map<std::string, std::string, std::less<>> fmtFormatFunctionNames;
  auto collectFunctionNames = [&](auto& self, Span<Decl*> decls) -> void
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
        self(self, static_cast<NamespaceDecl*>(d)->decls);
      else if (d->kind == NodeKind::ClassDecl)
        self(self, static_cast<ClassDecl*>(d)->members);
      else if (d->kind == NodeKind::FunctionDecl)
      {
        auto* f = static_cast<FunctionDecl*>(d);
        if (f->returnType && !f->name.empty() && f->name.last().symbol != UINT32_MAX && f->name.last().special == 0)
          declaredFunctionNames.insert(std::string(symbols.name(f->name.last().symbol)));
        if (size_t formatIndex = 0, least = 0; FileConverter::fmtFormatFunctionShape(f, symbols, formatIndex, least))
        {
          // (two declarations of one name that differ: neither's calls are known for one)
          std::string qualified = global.qualifiedName(f);
          auto [it, added] = fmtFormatFunctions.insert({qualified, {formatIndex, least}});
          if (!added && it->second != std::pair<size_t, size_t>(formatIndex, least))
            it->second.first = SIZE_MAX;
          auto [named, first] = fmtFormatFunctionNames.insert({std::string(symbols.name(f->name.last().symbol)), qualified});
          if (!first && named->second != qualified)
            named->second.clear();
        }
      }
      else if (d->kind == NodeKind::VariableDecl && d->isTemplate && !(d->flags & DF_Typedef))
      {
        auto* v = static_cast<VariableDecl*>(d);
        if (!v->name.empty() && v->name.last().symbol != UINT32_MAX)
          variableTemplateNames.insert(std::string(symbols.name(v->name.last().symbol)));
      }
  };
  for (const ConvertInput& input : inputs)
    if (input.parsed)
      collectFunctionNames(collectFunctionNames, input.parsed->decls);
  // The functions the converted files define at a named namespace's scope with external linkage, by their qualified name
  // (FileConverter::definedFunctions): a declaration of one through its function type's alias, in any file, is its forward
  // declaration (FileConverter::functionDeclaredByType; OpenTTD's airport_cmd.h, `CommandCallback CcBuildAirport;`).
  std::set<std::string> definedFunctions;
  auto collectDefinedFunctions = [&](auto& self, Span<Decl*> decls) -> void
  {
    for (Decl* d : decls)
      if (auto* n = static_cast<NamespaceDecl*>(d); d->kind == NodeKind::NamespaceDecl && n->name != UINT32_MAX)
        self(self, n->decls);
      else if (auto* f = static_cast<FunctionDecl*>(d);
               d->kind == NodeKind::FunctionDecl && f->body && f->templateParams.empty() && f->name.parts.size() == 1 &&
               f->name.last().symbol != UINT32_MAX && f->name.last().special == 0 && !(d->flags & (DF_Static | DF_ExternC)))
        definedFunctions.insert(global.qualifiedName(f));
  };
  for (const ConvertInput& input : inputs)
    if (input.parsed && !input.c)
      collectDefinedFunctions(collectDefinedFunctions, input.parsed->decls);
  // The functions the converted C++ files declare at a namespace's scope (templates too), by their qualified name
  // (FileConverter::namespaceFunctions): a bare call of a name a namespace around it declares is the program's
  // function, as C++ looks it up, not the library's of that name (OpenTTD's `template <typename T> constexpr T abs(const
  // T a)`, which `abs(money)` calls).
  std::set<std::string> namespaceFunctions;
  auto collectNamespaceFunctions = [&](auto& self, Span<Decl*> decls, const std::string& prefix) -> void
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        self(self, n->decls, name.empty() ? prefix : prefix + name + "::"); // (an anonymous namespace's are its namespace's)
      }
      else if (auto* f = static_cast<FunctionDecl*>(d); d->kind == NodeKind::FunctionDecl && !f->name.empty() &&
                                                          f->name.last().symbol != UINT32_MAX && f->name.last().special == 0)
        namespaceFunctions.insert(prefix + nameText(f->name, symbols));
  };
  for (const ConvertInput& input : inputs)
    if (input.parsed && !input.c)
      collectNamespaceFunctions(collectNamespaceFunctions, input.parsed->decls, "");
  // C++: the functions a source file defines at the global namespace's scope beside one of the same name that it keeps
  // to itself (FileConverter::privateOverloads). That one, a `static` function there or one of an anonymous namespace
  // there, is written `private`, which hides a global name of its spelling in its file (design.md 15), where C++
  // overloads the two in one scope. Where no other input spells the name, nothing else can call them: they are the
  // file's own too, written private beside it, and the file's calls see them all again. (Unreal's UnrealNames.cpp:
  // `template<class CharType> uint64 GenerateLowerCaseHash(const CharType* Str, uint32 Len)` beside `static uint64
  // GenerateLowerCaseHash(FNameStringView Name)`, which calls it.) A name another input spells stays global.
  std::map<const ConvertInput*, std::set<std::string>> privateOverloads;
  {
    std::map<std::string, std::vector<const ConvertInput*>, std::less<>> overloaded;
    for (const ConvertInput& in : inputs)
    {
      std::string ext = in.path.extension().string();
      if (in.c || !in.parsed || in.parsed->isImported || (ext != ".cpp" && ext != ".cc"))
        continue;
      std::set<std::string> own, global, externC;
      auto collect = [&](Span<Decl*> decls, bool anonymous)
      {
        for (Decl* d : decls)
        {
          auto* f = static_cast<FunctionDecl*>(d);
          if (d->kind != NodeKind::FunctionDecl || !f->body || f->name.parts.size() != 1 || f->name.last().symbol == UINT32_MAX ||
              f->name.last().special != 0)
            continue;
          std::string name(symbols.name(f->name.last().symbol));
          (anonymous || (d->flags & DF_Static) ? own : (d->flags & DF_ExternC) ? externC : global).insert(name);
        }
      };
      collect(in.parsed->decls, false);
      for (Decl* d : in.parsed->decls)
        if (auto* n = static_cast<NamespaceDecl*>(d);
            d->kind == NodeKind::NamespaceDecl && n->name == UINT32_MAX && n->nested.empty() && !n->isInline)
          collect(n->decls, true);
      for (const std::string& name : global)
        if (own.count(name) && !externC.count(name))
          overloaded[name].push_back(&in);
    }
    if (!overloaded.empty())
    {
      std::map<std::string, std::set<const ConvertInput*>, std::less<>> spelledBy;
      for (const ConvertInput& in : inputs)
        if (in.tokens)
          for (const Token& t : *in.tokens)
            if (t.getKind() == TokenKind::Identifier)
              if (auto o = overloaded.find(in.text.substr(t.offset, t.length)); o != overloaded.end())
                spelledBy[o->first].insert(&in);
      for (const auto& [name, files] : overloaded)
        if (files.size() == 1 && spelledBy[name].size() == 1)
          privateOverloads[files[0]].insert(name);
    }
  }
  // C++: a source file's own names, its `static` functions and variables at the global namespace's scope and what its
  // anonymous namespaces there declare, that a header only it includes names (FileConverter::headerSharedNames). C++
  // compiles the header's text in the file; in kpp the header is a file of its own, from which the file's private
  // names are hidden (design.md 15). So they stay global, as the header's own statics do, where no other input spells
  // them: no other file's lookup can find them then, or overload them with its own. (OpenTTD's table/settings.h, the
  // settings table that settings_table.cpp alone includes, declares and names its callbacks, `static void
  // TownFoundingChanged(int32_t new_value);`; table/newgrf_debug_data.h calls newgrf_debug_gui.cpp's
  // GetInspectWindowNumber.) A name another input spells stays private, and the header's use of it an error.
  std::map<const ConvertInput*, std::set<std::string>> headerSharedNames;
  {
    auto isSource = [&](size_t k)
    {
      std::string ext = inputs[k].path.extension().string();
      return !inputs[k].c && (ext == ".cpp" || ext == ".cc" || ext == ".cxx");
    };
    std::vector<std::set<size_t>> includers(inputs.size());
    for (size_t k = 0; k < inputs.size(); ++k)
      for (size_t inc : includedInputs[k])
        if (inc != k)
          includers[inc].insert(k);
    // (Not the file's own header, Foo.h beside Foo.cpp: the two are one file in kpp, which sees its private names.)
    auto withoutExtension = [&](size_t k) { return std::filesystem::path(inputs[k].path).replace_extension().generic_string(); };
    std::map<size_t, std::set<size_t>> ownHeaders; // a C++ source file -> the C++ headers that it alone includes
    for (size_t h = 0; h < inputs.size(); ++h)
      if (!inputs[h].c && !isSource(h) && includers[h].size() == 1)
        if (size_t k = *includers[h].begin();
            isSource(k) && inputs[k].parsed && !inputs[k].parsed->isImported && withoutExtension(h) != withoutExtension(k))
          ownHeaders[k].insert(h);
    std::map<std::string, std::vector<size_t>, std::less<>> owners; // a name -> the source files that keep one of it
    for (const auto& [k, headers] : ownHeaders)
    {
      std::set<std::string> own;
      auto add = [&](uint32_t symbol)
      {
        if (symbol != UINT32_MAX)
          own.insert(std::string(symbols.name(symbol)));
      };
      for (Decl* d : inputs[k].parsed->decls)
      {
        if ((d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::VariableDecl) && (d->flags & DF_Static))
        {
          const QualifiedName& name =
            d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d)->name : static_cast<VariableDecl*>(d)->name;
          if (name.parts.size() == 1)
            add(name.last().symbol);
        }
        auto* n = static_cast<NamespaceDecl*>(d);
        if (d->kind != NodeKind::NamespaceDecl || n->name != UINT32_MAX || !n->nested.empty() || n->isInline)
          continue;
        for (Decl* inner : n->decls)
          if (inner->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(inner)->name.parts.size() == 1)
            add(static_cast<FunctionDecl*>(inner)->name.last().symbol);
          else if (inner->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(inner)->name.parts.size() == 1)
            add(static_cast<VariableDecl*>(inner)->name.last().symbol);
          else if (inner->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(inner)->name.parts.size() == 1)
            add(static_cast<ClassDecl*>(inner)->name.last().symbol);
          else if (inner->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(inner)->name.parts.size() == 1)
            add(static_cast<EnumDecl*>(inner)->name.last().symbol);
          else if (inner->kind == NodeKind::UsingAliasDecl)
            add(static_cast<UsingAliasDecl*>(inner)->name);
      }
      for (const std::string& name : own)
        owners[name].push_back(k);
    }
    if (!owners.empty())
    {
      std::map<std::string, std::set<size_t>, std::less<>> spelledBy;
      for (size_t k = 0; k < inputs.size(); ++k)
        if (inputs[k].tokens)
          for (const Token& t : *inputs[k].tokens)
            if (t.getKind() == TokenKind::Identifier)
              if (auto o = owners.find(inputs[k].text.substr(t.offset, t.length)); o != owners.end())
                spelledBy[o->first].insert(k);
      for (const auto& [name, files] : owners)
      {
        if (files.size() != 1)
          continue;
        const std::set<size_t>& headers = ownHeaders[files[0]];
        bool inHeader = false, elsewhere = false;
        for (size_t k : spelledBy[name])
          if (headers.count(k))
            inHeader = true;
          else if (k != files[0])
            elsewhere = true;
        if (inHeader && !elsewhere)
          headerSharedNames[&inputs[files[0]]].insert(name);
      }
    }
  }
  // C: every macro constant of a C library is written out at its uses, in the files that see it,
  // as the preprocessor does. A C macro holds in one translation unit, a kpp constant is a name of
  // the whole program: gzguts.h's `#define COPY 1` met inflate.h's enumerator COPY, inftrees.h's
  // MAXBITS Lua's, crc32.c's W the game's.
  std::set<std::string> cWrittenOutMacros;
  for (const ConvertInput& in : inputs)
    if (in.c)
    {
      cWrittenOutMacros.insert("*");
      break;
    }
  // C: the library's private names (private-names.txt), renamed with their file's name in each of
  // its files that uses one (inflate_OS): names a header of the library declares, which `private`
  // (a file's own) cannot keep to the files that include it. (A .c file's statics and types are
  // `private`, cPrivate below.)
  std::map<const ConvertInput*, std::map<std::string, std::string>> cStaticRenames;
  {
    if (configuration)
      for (const ConvertInput& in : inputs)
      {
        if (!in.c || !in.parsed || !in.tokens)
          continue;
        std::string stem = in.path.stem().string();
        for (char& ch : stem)
          if (!isIdentChar(ch))
            ch = '_';
        for (const Token& t : *in.tokens)
          if (t.getKind() == TokenKind::Identifier)
            if (std::string name(in.text.substr(t.offset, t.length)); configuration->impl->cPrivateNames.count(name))
              cStaticRenames[&in][name] = stem + "_" + name;
      }
  }
  std::map<std::string, std::set<size_t>> cInterfaceNames; // the functions the C interface headers declare: their parameter counts
  // (and a header-only library's: the declarations of a C header given alone, which holds its
  // implementation, stb_image.hpp's and fontstash.h's, which the game imports as C)
  std::set<size_t> givenCHeaders;
  for (const auto& root : roots)
    if (auto given = inputByPath.find(pathKey(root)); given != inputByPath.end() && inputs[given->second].c &&
                                                     inputs[given->second].path.extension() != ".c")
      givenCHeaders.insert(given->second);
  // C: what each .c file keeps to itself, written `private` (design.md 15): its statics (C's
  // file-level static: cover.c's and fastcover.c's g_displayLevel), the types it defines that no
  // header of the library declares (trio's math.c ieee_double_shape_type, beside Lua's
  // lmathlib.c's), its anonymous enums ("" in the set), and the functions whose declarations name
  // such a type. A C header given alone (a header-only library's implementation, stb_truetype.h):
  // its statics (its fallback packer's stbrp_init_target); its types may be its C interface's.
  std::map<const ConvertInput*, std::set<std::string>> cPrivate;
  {
    auto declName = [&](Decl* d) -> std::string
    {
      const QualifiedName* name = d->kind == NodeKind::FunctionDecl ? &static_cast<FunctionDecl*>(d)->name
                                : d->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(d)->name
                                : d->kind == NodeKind::ClassDecl    ? &static_cast<ClassDecl*>(d)->name
                                : d->kind == NodeKind::EnumDecl     ? &static_cast<EnumDecl*>(d)->name
                                                                    : nullptr;
      if (!name || name->empty() || name->last().symbol == UINT32_MAX)
        return {};
      return std::string(symbols.name(name->last().symbol));
    };
    // every name the library's headers spell: what they declare, and a struct a .c file defines that
    // they name (zstd.h's `typedef struct ZSTD_CDict_s ZSTD_CDict;`, deflate.h's
    // `struct static_tree_desc_s`), which is theirs then
    std::set<std::string> headerNames;
    for (size_t i = 0; i < inputs.size(); ++i)
      if (inputs[i].c && inputs[i].tokens && inputs[i].path.extension() != ".c" && !givenCHeaders.count(i))
        for (const Token& t : *inputs[i].tokens)
          if (t.getKind() == TokenKind::Identifier)
            headerNames.insert(std::string(inputs[i].text.substr(t.offset, t.length)));
    std::function<bool(Type*, const std::set<std::string>&, int)> names = [&](Type* t, const std::set<std::string>& types, int depth)
    {
      while (t && depth < 16)
      {
        ++depth;
        if (t->kind == NodeKind::PointerType)
          t = static_cast<PointerType*>(t)->pointee;
        else if (t->kind == NodeKind::ConstType)
          t = static_cast<ConstType*>(t)->inner;
        else if (t->kind == NodeKind::LRefType)
          t = static_cast<LRefType*>(t)->referenced;
        else if (t->kind == NodeKind::ArrayType)
          t = static_cast<ArrayType*>(t)->element;
        else
          break;
      }
      return t && t->kind == NodeKind::NamedType && !static_cast<NamedType*>(t)->name.empty() &&
             static_cast<NamedType*>(t)->name.last().symbol != UINT32_MAX &&
             types.count(std::string(symbols.name(static_cast<NamedType*>(t)->name.last().symbol)));
    };
    for (size_t i = 0; i < inputs.size(); ++i)
    {
      const ConvertInput& in = inputs[i];
      bool given = givenCHeaders.count(i) > 0;
      if (!in.c || !in.parsed || (in.path.extension() != ".c" && !given))
        continue;
      std::set<std::string>& own = cPrivate[&in];
      std::set<std::string> types;
      for (Decl* d : in.parsed->decls)
      {
        std::string name = declName(d);
        if ((d->flags & DF_Static) && (d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::VariableDecl) && !name.empty())
          own.insert(name);
        else if (!given && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl ||
                            (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))))
        {
          if (!name.empty() && !headerNames.count(name))
          {
            own.insert(name);
            types.insert(name);
          }
          else if (name.empty() && d->kind == NodeKind::EnumDecl)
            own.insert("");
        }
      }
      if (!types.empty())
        for (Decl* d : in.parsed->decls)
          if (d->kind == NodeKind::FunctionDecl && !(d->flags & DF_Static))
          {
            auto* f = static_cast<FunctionDecl*>(d);
            bool named = names(f->returnType, types, 0);
            for (Decl* param : f->params)
              named = named || (param->kind == NodeKind::ParamDecl && names(static_cast<ParamDecl*>(param)->type, types, 0));
            if (named && !declName(d).empty())
              own.insert(declName(d));
          }
    }
  }
  for (const ConvertInput& in : inputs)
    if (in.parsed && (cInterfaceHeaders.count(in.path.filename().string()) || givenCHeaders.count(size_t(&in - inputs.data()))))
      for (Decl* d : in.parsed->decls)
        if (d->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(d)->name.empty() &&
            !(givenCHeaders.count(size_t(&in - inputs.data())) && static_cast<FunctionDecl*>(d)->body) &&
            static_cast<FunctionDecl*>(d)->name.last().symbol != UINT32_MAX)
          cInterfaceNames[std::string(symbols.name(static_cast<FunctionDecl*>(d)->name.last().symbol))].insert(static_cast<FunctionDecl*>(d)->params.size());
  std::map<size_t, MacroMap> ownMacros; // a header's macros it leaves defined, read once
  std::map<size_t, std::map<std::string, std::string>> ownObjects; // and its string and name macros
  std::map<size_t, std::map<std::string, std::string>> definedObjects; // every string or name macro it defines
  std::map<size_t, std::set<std::string>> ownValues, definedValues;  // and its macros that are values, left defined and all
  auto macrosOf = [&](size_t k) -> const MacroMap&
  {
    auto it = ownMacros.find(k);
    if (it == ownMacros.end())
      it = ownMacros.emplace(k, readHeaderMacros({inputs[k].path}, configuration, nullptr, &ownObjects[k], &definedObjects[k], &functionMacroNames,
                                                 cWrittenOutMacros.empty() ? nullptr : &cWrittenOutMacros, &ownValues[k], &definedValues[k], nullptr,
                                                 &varyingNames))
             .first;
    return it->second;
  };
  // The string and name macros an input sees: all of its own (TestLuaTerritory.cpp #undefs its
  // NINE_CHUNKS at the end) and those the headers it reaches leave defined (the first to define a
  // name gives its text).
  auto visibleObjectMacros = [&](size_t k)
  {
    std::map<std::string, std::string> out;
    std::set<size_t> seen;
    std::function<void(size_t)> visit = [&](size_t h)
    {
      if (!seen.insert(h).second)
        return;
      macrosOf(h);
      for (const auto& [name, body] : h == k ? definedObjects[h] : ownObjects[h])
        out.emplace(name, body);
      for (size_t inc : includedInputs[h])
        visit(inc);
    };
    visit(k);
    return out;
  };
  // The value macros an input sees, as visibleObjectMacros gives the string and name ones.
  auto visibleValueMacros = [&](size_t k)
  {
    std::set<std::string> out;
    std::set<size_t> seen;
    std::function<void(size_t)> visit = [&](size_t h)
    {
      if (!seen.insert(h).second)
        return;
      macrosOf(h);
      for (const std::string& name : h == k ? definedValues[h] : ownValues[h])
        out.insert(name);
      for (size_t inc : includedInputs[h])
        visit(inc);
    };
    visit(k);
    return out;
  };
  auto visibleMacros = [&](size_t k)
  {
    // Depth first in include order, each header once; then the `included` headers' macros of the
    // directories whose headers the file or one of those includes.
    std::vector<const MacroMap*> out;
    std::set<size_t> seen = {k};
    std::function<void(size_t)> visit = [&](size_t h)
    {
      for (size_t inc : includedInputs[h])
        if (seen.insert(inc).second)
        {
          visit(inc);
          if (const MacroMap& m = macrosOf(inc); !m.empty())
            out.push_back(&m);
        }
    };
    visit(k);
    std::set<std::string> directories;
    for (size_t h : seen)
      for (const std::string& name : externalIncludes[h])
        if (auto directory = includedHeaderDirectory.find(name); directory != includedHeaderDirectory.end() && directories.insert(directory->second).second)
          out.push_back(&includedHeaderMacros[directory->second]);
    return out;
  };
  // The function-like macros a C++ header's one includer, a source file, defines before including it, from its own
  // #defines before that line and the headers it includes before it: the header's text is compiled with them, and it
  // uses them (OpenTTD's table headers: smallmap_gui.cpp's MKCOLOUR in table/heightmap_colours.h, saveload.h's
  // SLE_OBJECT_ADDRESS in the settings table settings.cpp includes). The header's own macros come first (seedHeaderMacros).
  std::map<size_t, MacroMap> includerContexts;
  std::vector<std::vector<size_t>> includersOf; // (by the header, once)
  // A C++ header that several files include, or a header includes, is compiled in every source file reaching it, with the
  // macros in force where that file includes it first, and it may use some that it neither defines nor includes
  // (OpenTTD's Squirrel: sqclosure.h, which eight .cpp files include after sqvm.h, calls sqvm.h's _ss; sqobject.h, which
  // sqpcheader.h includes after squirrel.h, calls its ISREFCOUNTED; pool_type.hpp writes stdafx.h's EMPTY_BASES, nothing
  // on this platform, between `struct` and PoolID). Converted once, the header gets those that hold in every such file
  // and that no file can give another meaning: a macro the header names, a function-like one called (or the text of one
  // it gets names), defined once in the program's configured text and never #undefined, by a file that every source file
  // reaching the header has read to its end before including the header first; an object-like one where the converter
  // writes it out at its uses (a constant made of one is a name every file sees). (What a file defines before its line
  // including the header is not looked at: includerContext reads a source file's own for its one header.)
  std::vector<std::vector<std::pair<std::string, size_t>>> commonCalled; // (by the header: the macro and its one definer)
  std::vector<std::vector<char>> commonHeld; // (and whether each source file reaching it had read the definer: empty if none)
  bool commonRead = false;
  auto readCommonMacros = [&]
  {
    commonRead = true;
    commonCalled.resize(inputs.size());
    commonHeld.resize(inputs.size());
    auto isSource = [&](size_t k)
    {
      std::string extension = inputs[k].path.extension().string();
      return extension == ".cpp" || extension == ".cc" || extension == ".cxx" || extension == ".c";
    };
    auto textOf = [&](size_t k)
    {
      const Preprocessed* decided = configuration ? configuration->impl->find(inputs[k].path) : nullptr;
      return decided ? std::string_view(decided->configured) : std::string_view(inputs[k].text);
    };
    // Every #define and #undef in the converted files, by name.
    std::map<std::string, size_t> definitions, definer;
    std::set<std::string> undefined, functionLike;
    for (const auto& [key, k] : inputByPath)
    {
      std::string_view t = textOf(k);
      for (size_t at = t.find('#'); at != std::string_view::npos; at = t.find('#', at + 1))
      {
        size_t lineStart = at;
        while (lineStart > 0 && (t[lineStart - 1] == ' ' || t[lineStart - 1] == '\t'))
          --lineStart;
        size_t p = t.find_first_not_of(" \t", at + 1);
        if ((lineStart > 0 && t[lineStart - 1] != '\n') || p == std::string_view::npos)
          continue;
        size_t word = t.compare(p, 6, "define") == 0 ? 6 : t.compare(p, 5, "undef") == 0 ? 5 : 0;
        if (word == 0 || p + word >= t.size() || (t[p + word] != ' ' && t[p + word] != '\t'))
          continue;
        size_t n = t.find_first_not_of(" \t", p + word), e = n;
        while (e < t.size() && isIdentChar(t[e]))
          ++e;
        if (n == std::string_view::npos || e == n)
          continue;
        std::string name(t.substr(n, e - n));
        if (word == 5)
          undefined.insert(name);
        else if (++definitions[name] == 1)
        {
          definer[name] = k;
          if (e < t.size() && t[e] == '(')
            functionLike.insert(name);
        }
      }
    }
    // (not one of the macros every file is given: the macro headers' and the `included` headers')
    auto givenEverywhere = [&](const std::string& name)
    {
      return headerMacros.count(name) || std::any_of(includedHeaderMacros.begin(), includedHeaderMacros.end(),
                                                     [&](const auto& d) { return d.second.count(name) != 0; });
    };
    // (nor one the converter rewrites, nor one of the macro headers' strings and names, which every file gets too)
    std::set<std::string, std::less<>> candidates;
    for (const auto& [name, count] : definitions)
      if (count == 1 && !undefined.count(name) && !givenEverywhere(name) && !knownMacros.count(name) && !headerObjects.count(name))
        candidates.insert(name);
    // (an object-like macro's text where the converter writes it out at its uses: a string, a name, text it splices)
    auto writtenOutText = [&](const std::string& name) -> const std::string*
    {
      size_t file = definer.at(name);
      macrosOf(file);
      auto o = ownObjects[file].find(name);
      return o == ownObjects[file].end() ? nullptr : &o->second;
    };
    auto named = [&](std::string_view t, std::set<std::string>& out)
    {
      for (size_t i = 0; i < t.size();)
      {
        size_t e = i;
        while (e < t.size() && isIdentChar(t[e]))
          ++e;
        if (e == i)
        {
          ++i;
          continue;
        }
        size_t after = t.find_first_not_of(" \t", e);
        if (auto c = isdigit((unsigned char)t[i]) ? candidates.end() : candidates.find(t.substr(i, e - i)); c != candidates.end())
          if (functionLike.count(*c) ? after != std::string_view::npos && t[after] == '(' : writtenOutText(*c) != nullptr)
            out.insert(*c);
        i = e;
      }
    };
    bool any = false;
    for (const auto& [key, h] : inputByPath)
    {
      if (inputs[h].c || isSource(h))
        continue;
      std::set<std::string> names;
      named(textOf(h), names);
      for (std::vector<std::string> work(names.begin(), names.end()); !work.empty();)
      {
        std::string name = work.back();
        work.pop_back();
        const MacroMap& macros = macrosOf(definer[name]);
        std::set<std::string> inner;
        if (!functionLike.count(name))
          named(*writtenOutText(name), inner);
        else if (auto m = macros.find(name); m != macros.end())
          named(m->second.second, inner);
        for (const std::string& n : inner)
          if (names.insert(n).second)
            work.push_back(n);
      }
      for (const std::string& name : names)
        if (definer[name] != h)
          commonCalled[h].push_back({name, definer[name]});
      any = any || !commonCalled[h].empty();
    }
    if (!any)
      return;
    // Each source file's includes, depth first in their order, each file once (0 not reached, 1 being read, 2 read).
    std::vector<char> state(inputs.size());
    std::function<void(size_t)> visit = [&](size_t k)
    {
      for (size_t inc : includedInputs[k])
        if (!state[inc])
        {
          state[inc] = 1;
          if (std::vector<char>& held = commonHeld[inc]; !commonCalled[inc].empty())
          {
            if (held.empty())
              held.assign(commonCalled[inc].size(), 1);
            for (size_t n = 0; n < held.size(); ++n)
              if (state[commonCalled[inc][n].second] != 2)
                held[n] = 0;
          }
          visit(inc);
          state[inc] = 2;
        }
    };
    for (const auto& [key, k] : inputByPath)
      if (isSource(k))
      {
        std::fill(state.begin(), state.end(), 0);
        state[k] = 1;
        visit(k);
      }
  };
  // Whether h is a C++ header that is not one source file's own: several files include it, or a header does.
  auto sharedHeader = [&](size_t h)
  {
    std::string extension = inputs[h].path.extension().string();
    if (inputs[h].c || extension == ".cpp" || extension == ".cc" || extension == ".cxx")
      return false;
    if (includersOf.empty())
    {
      includersOf.resize(inputs.size());
      for (size_t k = 0; k < inputs.size(); ++k)
        for (size_t inc : std::set<size_t>(includedInputs[k].begin(), includedInputs[k].end()))
          includersOf[inc].push_back(k);
    }
    size_t includer = includersOf[h].size() == 1 ? includersOf[h][0] : SIZE_MAX;
    std::string includerExtension = includer == SIZE_MAX ? std::string() : inputs[includer].path.extension().string();
    return includer == SIZE_MAX || inputs[includer].c ||
           (includerExtension != ".cpp" && includerExtension != ".cc" && includerExtension != ".cxx");
  };
  // The macros a shared header gets (readCommonMacros), each with the file that defines it.
  auto commonMacrosOf = [&](size_t h)
  {
    if (!commonRead)
      readCommonMacros();
    std::vector<std::pair<std::string, size_t>> held;
    for (size_t n = 0; n < commonHeld[h].size(); ++n)
      if (commonHeld[h][n])
        held.push_back(commonCalled[h][n]);
    return held;
  };
  auto includerContext = [&](size_t h) -> const MacroMap*
  {
    if (auto known = includerContexts.find(h); known != includerContexts.end())
      return known->second.empty() ? nullptr : &known->second;
    MacroMap& context = includerContexts[h];
    std::string extension = inputs[h].path.extension().string();
    if (inputs[h].c || extension == ".cpp" || extension == ".cc" || extension == ".cxx")
      return nullptr;
    if (sharedHeader(h))
    {
      for (const auto& [name, file] : commonMacrosOf(h))
        if (auto m = macrosOf(file).find(name); m != macrosOf(file).end())
          context.emplace(name, m->second);
      return context.empty() ? nullptr : &context;
    }
    size_t includer = includersOf[h][0];
    // its own, then the headers' it includes before the header, depth first, each once (the first to define a name gives it)
    context = readHeaderMacros({inputs[includer].path}, configuration, nullptr, nullptr, nullptr, &functionMacroNames, nullptr, nullptr, nullptr,
                               &inputs[h].path);
    std::set<size_t> seen = {includer, h};
    std::function<void(size_t)> visit = [&](size_t k)
    {
      for (size_t inc : includedInputs[k])
        if (seen.insert(inc).second)
        {
          visit(inc);
          for (const auto& [name, macro] : macrosOf(inc))
            context.emplace(name, macro);
        }
    };
    for (size_t inc : includedInputs[includer])
    {
      if (inc == h)
        break;
      if (seen.insert(inc).second)
      {
        visit(inc);
        for (const auto& [name, macro] : macrosOf(inc))
          context.emplace(name, macro);
      }
    }
    return context.empty() ? nullptr : &context;
  };
  // Hand-written override files, parsed once: what they define replaces the converted definitions.
  std::map<std::string, std::unique_ptr<OverrideFile>> overrideFiles;
  auto overrideFor = [&](const std::string& key) -> OverrideFile*
  {
    if (overridesDir.empty())
      return nullptr;
    auto it = overrideFiles.find(key);
    if (it != overrideFiles.end())
      return it->second.get();
    std::unique_ptr<OverrideFile>& slot = overrideFiles[key];
    std::error_code ec;
    std::filesystem::path p = overridesDir / key;
    if (!std::filesystem::exists(p, ec))
      return nullptr;
    slot = std::make_unique<OverrideFile>();
    if (FILE* f = fopen(p.string().c_str(), "rb"))
    {
      char buffer[65536];
      size_t n;
      while ((n = fread(buffer, 1, sizeof buffer, f)) > 0)
        slot->text.append(buffer, n);
      fclose(f);
    }
    SymbolTable localSymbols;
    LexResult lexed = lex(slot->text, localSymbols);
    ParsedFile parsed;
    parseFile(lexed.tokens, slot->text, localSymbols, parsed, Dialect::Cpp, nullptr);
    collectMemberOverrides(parsed.decls, "", lexed.tokens, slot->text, localSymbols, slot->memberClasses);
    collectOverrideKeys(parsed.decls, "", localSymbols, slot->keys, &slot->memberClasses);
    // What is appended to the converted file: the text without the `[[members]]` classes, which
    // go into the converted classes instead.
    uint32_t at = 0;
    std::vector<std::pair<uint32_t, uint32_t>> cuts;
    for (const auto& [name, m] : slot->memberClasses)
      cuts.push_back({m.begin, m.end});
    std::sort(cuts.begin(), cuts.end());
    for (auto [begin, end] : cuts)
    {
      slot->appended += slot->text.substr(at, begin - at);
      at = end;
    }
    slot->appended += slot->text.substr(at);
    // One definition of a name replaces every overload of it (the original's parameter list
    // may hide behind a macro); several definitions match by arity.
    for (const auto& [name, count] : slot->keys.functionCounts)
      if (count == 1)
        slot->keys.functions.insert(name + "/*");
    return slot.get();
  };
  // Default arguments live on the header declaration, which the conversion drops when the
  // definition is elsewhere: carry them to the definition's parameters.
  CarriedDefaults carriedDefaults;
  CarriedTemplateDefaults carriedTemplateDefaults;
  {
    std::map<ParsedFile*, const ConvertInput*> inputOf;
    for (const ConvertInput& in : inputs)
      if (in.parsed)
        inputOf[in.parsed] = &in;
    // std:: names in carried text, mapped as the token pass maps them.
    auto mapStd = [&](std::string value) { return mapStdText(std::move(value)); };
    // The defaults of a template's parameters on a declaration that goes, for the definition's
    // parameters that have none.
    auto carryTemplateDefaults = [&](Decl* declaration, Decl* def)
    {
      if (def->templateParams.size() != declaration->templateParams.size())
        return;
      auto it = inputOf.find(declaration->file);
      if (it == inputOf.end() || !it->second->tokens)
        return;
      const ConvertInput& in = *it->second;
      const std::vector<Token>& tk = *in.tokens;
      for (size_t i = 0; i < declaration->templateParams.size(); ++i)
      {
        auto* p = static_cast<TemplateParamDecl*>(declaration->templateParams[i]);
        if (!p->defaultArg || static_cast<TemplateParamDecl*>(def->templateParams[i])->defaultArg)
          continue;
        uint32_t from = p->defaultArg->token, k = from;
        int depth = 0;
        bool splitShr = false;
        for (; k < tk.size(); ++k)
        {
          if (tk[k].is(P::Less) || tk[k].is(P::LParen) || tk[k].is(P::LBracket))
            ++depth;
          else if (tk[k].is(P::RParen) || tk[k].is(P::RBracket))
            --depth;
          else if (tk[k].is(P::Greater))
          {
            if (depth == 0)
              break;
            --depth;
          }
          else if (tk[k].is(P::Shr))
          {
            if (depth <= 1)
            {
              splitShr = depth == 1; // `std::less<K>>`: the first > closes the default
              break;
            }
            depth -= 2;
          }
          else if (tk[k].is(P::Comma) && depth == 0)
            break;
          else if (tk[k].is(P::Semi))
            break;
        }
        if (k >= tk.size() || k <= from)
          continue;
        uint32_t a = tk[from].offset;
        uint32_t b = splitShr ? tk[k].offset + 1 : tk[k - 1].offset + tk[k - 1].length;
        carriedTemplateDefaults[def].push_back({i, mapStd(std::string(in.text.substr(a, b - a)))});
      }
    };
    // A parameter's default argument as its file writes it (after the `=`: the expression node's token can sit inside
    // it, `std::string()` starts at its parenthesis), its tokens one space apart (two defaults are the same when these
    // are) and where it starts; none when the parameter has none or its end is not found.
    struct GivenDefault
    {
      std::string text, tokens;
      const ConvertInput* in = nullptr;
      uint32_t offset = 0;
    };
    auto defaultOf = [&](const ConvertInput& in, Decl* param) -> std::optional<GivenDefault>
    {
      Expr* dv = static_cast<ParamDecl*>(param)->defaultValue;
      if (!dv)
        return std::nullopt;
      const std::vector<Token>& tk = *in.tokens;
      uint32_t end = parameterEndIn(tk, dv->token);
      if (end == UINT32_MAX || end <= dv->token)
        return std::nullopt;
      uint32_t fromTok = dv->token;
      for (uint32_t k = param->token, depth = 0; k < end; ++k)
        if (tk[k].is(P::LParen) || tk[k].is(P::LBracket) || tk[k].is(P::LBrace))
          ++depth;
        else if (tk[k].is(P::RParen) || tk[k].is(P::RBracket) || tk[k].is(P::RBrace))
          --depth;
        else if (tk[k].is(P::Assign) && depth == 0)
        {
          fromTok = k + 1;
          break;
        }
      GivenDefault given;
      given.in = &in;
      given.offset = tk[fromTok].offset;
      given.text = std::string(in.text.substr(given.offset, tk[end - 1].offset + tk[end - 1].length - given.offset));
      for (uint32_t k = fromTok; k < end; ++k)
        given.tokens.append(k == fromTok ? "" : " ").append(in.text.substr(tk[k].offset, tk[k].length));
      return given;
    };
    // The first default of each definition's parameter: its own, or the first declaration's carried to it.
    std::map<std::pair<FunctionDecl*, size_t>, GivenDefault> firstDefaults;
    auto lineAt = [](const ConvertInput& in, uint32_t offset)
    { return unsigned(1 + std::count(in.text.begin(), in.text.begin() + std::min<size_t>(offset, in.text.size()), '\n')); };
    auto oneLine = [](const std::string& text)
    {
      std::string line;
      for (char c : text)
        if (!isspace((unsigned char)c))
          line += c;
        else if (!line.empty() && line.back() != ' ')
          line += ' ';
      return line;
    };
    std::function<void(Span<Decl*>)> scan = [&](Span<Decl*> decls)
    {
      for (Decl* d : decls)
      {
        if (d->kind == NodeKind::NamespaceDecl)
        {
          scan(static_cast<NamespaceDecl*>(d)->decls);
          continue;
        }
        if (d->kind == NodeKind::ClassDecl)
        {
          // `template<class K, class V, class Comp = std::less<K>> class FlatMap;`: the defaults
          // live on the forward declaration, which goes; the definition's parameters take them.
          auto* c = static_cast<ClassDecl*>(d);
          if (c->isDefinition || c->templateParams.empty())
            continue;
          Decl* defDecl = global.definitionOf(c);
          if (defDecl && defDecl != c && defDecl->kind == NodeKind::ClassDecl)
            carryTemplateDefaults(c, defDecl);
          continue;
        }
        if (d->kind != NodeKind::FunctionDecl)
          continue;
        auto* f = static_cast<FunctionDecl*>(d);
        if (f->body || (f->flags & (DF_Default | DF_Delete)))
          continue;
        if (!f->templateParams.empty())
        {
          // `template<class V = Vector> ... intersection(std::pair<V, V>, std::pair<V, V>);` in
          // the header, defined in the .cpp without the default: the definition takes it.
          Decl* defDecl = global.definitionOf(f);
          if (defDecl && defDecl != f && defDecl->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(defDecl)->body)
            carryTemplateDefaults(f, defDecl);
        }
        bool any = false;
        for (Decl* p : f->params)
          any = any || static_cast<ParamDecl*>(p)->defaultValue;
        if (!any)
          continue;
        Decl* defDecl = global.definitionOf(f);
        if (!defDecl || defDecl == f || defDecl->kind != NodeKind::FunctionDecl)
          continue;
        auto* def = static_cast<FunctionDecl*>(defDecl);
        if (!def->body || def->params.size() != f->params.size())
          continue;
        auto it = inputOf.find(f->file);
        if (it == inputOf.end() || !it->second->tokens)
          continue;
        const ConvertInput& in = *it->second;
        auto defIt = inputOf.find(def->file);
        const ConvertInput* defIn = defIt != inputOf.end() && defIt->second->tokens ? defIt->second : nullptr;
        for (size_t i = 0; i < f->params.size(); ++i)
        {
          std::optional<GivenDefault> given = defaultOf(in, f->params[i]);
          if (!given)
            continue;
          // The default the definition gives, or the one carried from a declaration before: the same one again is
          // carried once (OpenTTD's TrainController, declared with `bool reverse = true` in train_cmd.cpp and again in
          // saveload/vehicle_sl.cpp, was `bool reverse = true = true`). Another is an error: C++ gives each file's
          // calls the default its own declaration says, and kpp's one function has one (both were carried, or the
          // definition's was kept for the declaring file's calls too, silently).
          auto first = firstDefaults.find({def, i});
          if (first == firstDefaults.end())
          {
            if (!static_cast<ParamDecl*>(def->params[i])->defaultValue)
            {
              firstDefaults.emplace(std::make_pair(def, i), *given);
              carriedDefaults[def].push_back({i, mapStd(given->text)});
              continue;
            }
            std::optional<GivenDefault> own = defIn ? defaultOf(*defIn, def->params[i]) : std::nullopt;
            if (!own)
              continue;
            first = firstDefaults.emplace(std::make_pair(def, i), *own).first;
          }
          if (given->tokens == first->second.tokens)
            continue;
          auto* param = static_cast<ParamDecl*>(f->params[i]);
          auto* defParam = static_cast<ParamDecl*>(def->params[i]);
          uint32_t named = param->name != UINT32_MAX ? param->name : defParam->name;
          std::string parameter = named != UINT32_MAX ? std::string(symbols.name(named)) : std::to_string(i + 1);
          fprintf(stderr, "%s:%u: error: %s's parameter %s defaults to `%s` here and to `%s` at %s:%u: a C++ call takes the default its own file declares, and kpp's one function has one\n",
                  in.path.string().c_str(), lineAt(in, given->offset), std::string(symbols.name(def->name.last().symbol)).c_str(), parameter.c_str(),
                  oneLine(given->text).c_str(), oneLine(first->second.text).c_str(), relativeTo(first->second.in->path, roots).c_str(),
                  lineAt(*first->second.in, first->second.offset));
          ++convertErrors;
        }
      }
    };
    for (const ConvertInput& in : inputs)
      if (in.parsed && !in.parsed->isImported)
        scan(in.parsed->decls);
  }
  ScopeNames scopeNames;
  std::set<std::string> opaqueKept;
  // The classes the program names, by the resolver's reading of each type (a template's argument too), and the
  // last names of the types it did not resolve (a template's dependent code), which keep a class of the name.
  ProgramNames programNames;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported)
      forEachNode(in.parsed->decls, [&](Node* n)
      {
        // (what the program declares: a class, an enumeration, an alias or a typedef a type's name, a variable or an
        // enumerator a value's, as an expression's name below)
        const QualifiedName* declared = n->kind == NodeKind::ClassDecl  ? &static_cast<ClassDecl*>(n)->name
                                        : n->kind == NodeKind::EnumDecl ? &static_cast<EnumDecl*>(n)->name
                                        : n->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(n)->name
                                                                            : nullptr;
        if (declared && !declared->empty() && declared->last().symbol != UINT32_MAX)
          (n->kind == NodeKind::VariableDecl && !(static_cast<Decl*>(n)->flags & DF_Typedef) ? programNames.valueNames : programNames.typeNames)
            .insert(std::string(symbols.name(declared->last().symbol)));
        if (n->kind == NodeKind::UsingAliasDecl && static_cast<UsingAliasDecl*>(n)->name != UINT32_MAX)
          programNames.typeNames.insert(std::string(symbols.name(static_cast<UsingAliasDecl*>(n)->name)));
        // (a class template's or an alias template's: `TMap < FString, TSharedPtr<FArchive>>` is its template-id)
        if (n->kind == NodeKind::ClassDecl && !static_cast<Decl*>(n)->templateParams.empty() && declared && !declared->empty() &&
            declared->last().symbol != UINT32_MAX)
          programNames.templateNames.insert(std::string(symbols.name(declared->last().symbol)));
        if (n->kind == NodeKind::UsingAliasDecl && !static_cast<Decl*>(n)->templateParams.empty() && static_cast<UsingAliasDecl*>(n)->name != UINT32_MAX)
          programNames.templateNames.insert(std::string(symbols.name(static_cast<UsingAliasDecl*>(n)->name)));
        if (n->kind == NodeKind::EnumeratorDecl && static_cast<EnumeratorDecl*>(n)->name != UINT32_MAX)
          programNames.valueNames.insert(std::string(symbols.name(static_cast<EnumeratorDecl*>(n)->name)));
        if (n->kind == NodeKind::NameExpr)
        {
          // (what an expression's name is, a value: a macro body of that name is no type's)
          auto* e = static_cast<NameExpr*>(n);
          Decl* r = e->resolved;
          if (r && !e->name.empty() && e->name.last().symbol != UINT32_MAX &&
              ((r->kind == NodeKind::VariableDecl && !(r->flags & DF_Typedef)) || r->kind == NodeKind::FunctionDecl ||
               r->kind == NodeKind::EnumeratorDecl || r->kind == NodeKind::ParamDecl))
            programNames.valueNames.insert(std::string(symbols.name(e->name.last().symbol)));
          return;
        }
        if (n->kind != NodeKind::NamedType)
          return;
        auto* t = static_cast<NamedType*>(n);
        if (t->resolved && (t->resolved->kind == NodeKind::ClassDecl || t->resolved->kind == NodeKind::UsingAliasDecl))
          programNames.classes.insert(global.qualifiedName(t->resolved));
        else if (!t->resolved && !t->name.empty() && t->name.last().symbol != UINT32_MAX)
          programNames.unresolved.insert(t->name.last().symbol);
        if (Decl* r = t->resolved; r && !t->name.empty() && t->name.last().symbol != UINT32_MAX &&
                                   (r->kind == NodeKind::ClassDecl || r->kind == NodeKind::UsingAliasDecl || r->kind == NodeKind::EnumDecl ||
                                    (r->kind == NodeKind::VariableDecl && (r->flags & DF_Typedef))))
          programNames.typeNames.insert(std::string(symbols.name(t->name.last().symbol)));
      });
  std::set<std::string> macroClasses = collectMacroClasses(inputs);
  std::string bitfieldMacro = collectBitfieldMacro(inputs);
  InlineBodies inlineBodies;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported && !in.c)
    {
      collectInlineBodies(in.parsed->decls, false, global, symbols, inlineBodies);
      collectNoreturn(in.parsed->decls, global, inlineBodies);
    }
  total.add("member function bodies written in their classes", inlineBodies.definitions.size());
  SuperAliases superAliases;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported && !in.c)
      collectSuperAliases(in.parsed->decls, in, symbols, superAliases);
  for (const auto& [why, n] : inlineBodies.kept)
    total.add("member function bodies kept outside their classes: " + why, n);
  std::set<std::string> braceableClasses;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported && !in.c)
      collectBraceableClasses(in.parsed->decls, global, symbols, braceableClasses);
  Variants variants;
  std::map<std::string, ClassBases> classBases;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported)
    {
      collectScopeNames(in.parsed->decls, "", symbols, scopeNames);
      collectClassBases(in.parsed->decls, "", symbols, classBases);
      if (in.tokens)
        collectVariants(in.parsed->decls, "", *in.tokens, in.text, symbols, variants);
    }
  addInheritedNames(scopeNames, classBases);
  std::map<std::string, std::set<std::string>> writtenDirectives;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported)
      collectNamespaceDirectives(in.parsed->decls, "", symbols, writtenDirectives);
  NamespaceDirectives namespaceDirectives = resolveNamespaceDirectives(writtenDirectives, scopeNames);
  collectAnonymousVariants(inputs, symbols, scopeNames, variants);
  // The .cpp files' namespace-scope aliases whose names another file declares as an alias too
  // (Cliff.cpp's and CliffPrototype.cpp's `using CO = CliffOrientation;`, EntityPrototypeFlags'
  // and ItemPrototypeFlags' different FlagPairTypes, the rocket silo's MyBinder beside 140
  // function-local ones): each gets its file's name after it.
  std::vector<AliasDeclaration> aliases;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported)
      collectAliases(in.parsed->decls, &in, true, symbols, aliases);
  std::map<std::string, std::set<const void*>> aliasFiles;
  for (const AliasDeclaration& a : aliases)
    aliasFiles[a.name].insert(a.file);
  std::map<const void*, std::map<std::string, std::string>> fileAliasRenames;
  for (const AliasDeclaration& a : aliases)
  {
    const ConvertInput& in = *static_cast<const ConvertInput*>(a.file);
    std::string ext = in.path.extension().string();
    if (!a.namespaceScope || (ext != ".cpp" && ext != ".cc" && ext != ".c") || aliasFiles[a.name].size() < 2)
      continue;
    std::string stem;
    for (char c : in.path.stem().string())
      if (isIdentChar(c))
        stem += c;
    fileAliasRenames[a.file][a.name] = a.name + "Of" + stem;
  }
  // A source file's static function named as one of the library's free functions (ltablib.c's
  // `static int sort (lua_State *L)`, beside the library's sort): file-local in C and C++, a
  // program-wide name in kpp, which the library's has already, so it gets its file's name after it.
  std::set<std::string> libraryNames = libraryFunctionNames(libraryDir);
  std::set<std::string> libraryTypes = libraryTypeNames(libraryDir);
  for (const ConvertInput& in : inputs)
  {
    std::string ext = in.path.extension().string();
    if (!in.parsed || in.parsed->isImported || (ext != ".cpp" && ext != ".cc" && ext != ".c"))
      continue;
    for (Decl* d : in.parsed->decls)
      if (d->kind == NodeKind::FunctionDecl && (d->flags & DF_Static))
      {
        auto* f = static_cast<FunctionDecl*>(d);
        if (f->name.parts.size() != 1 || f->name.last().symbol == UINT32_MAX)
          continue;
        std::string name(symbols.name(f->name.last().symbol));
        if (!libraryNames.count(name))
          continue;
        std::string stem;
        for (char c : in.path.stem().string())
          if (isIdentChar(c))
            stem += c;
        fileAliasRenames[&in][name] = name + "Of" + stem;
      }
  }
  // Headers' global aliases of one name for different types, which no file sees two of (OpenTTD's linkgraph_base.h
  // `typedef LinkGraph::BaseNode Node;` for the game's files and linkgraphjob_base.h's `typedef
  // LinkGraphJob::NodeAnnotation Node;` for the link graph's jobs): C++ compiles each in the files that include it,
  // where kpp's top-level names are the program's. Each gets its header's name after it, in the header and in the
  // files that include it, directly or through other headers, but one that declares the name too (linkgraph_sl.cpp's
  // own `typedef LinkGraph::BaseNode Node;`, the rule above's). A name a file sees in two of the headers, as C++
  // allows for one type, or two headers of one file name declare, stays; a header the build never reaches (Unreal's
  // other platforms' `typedef FLinuxPlatformProcess FPlatformProcess;`) is left out and declares nothing.
  {
    std::map<std::string, std::vector<std::pair<size_t, std::string>>> declared; // the headers' (input, type) per name
    for (size_t k = 0; k < inputs.size(); ++k)
    {
      const ConvertInput& in = inputs[k];
      std::string ext = in.path.extension().string();
      if (!in.parsed || in.parsed->isImported || in.c || !reached[k])
        continue;
      for (Decl* d : in.parsed->decls)
      {
        std::string name;
        const Type* type = nullptr;
        if (d->kind == NodeKind::UsingAliasDecl)
        {
          name = symbols.name(static_cast<UsingAliasDecl*>(d)->name);
          type = static_cast<UsingAliasDecl*>(d)->type;
        }
        else if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef) && static_cast<VariableDecl*>(d)->name.parts.size() == 1)
        {
          name = symbols.name(static_cast<VariableDecl*>(d)->name.parts[0].symbol);
          type = static_cast<VariableDecl*>(d)->type;
        }
        else
          continue;
        if ((ext == ".h" || ext == ".hpp" || ext == ".hh") && !kppNumberSelfAlias(d, symbols))
          declared[name].push_back({k, writtenType(type, symbols)});
      }
    }
    auto stemOf = [&](size_t k)
    {
      std::string stem;
      for (char c : inputs[k].path.stem().string())
        if (isIdentChar(c))
          stem += c;
      return stem;
    };
    std::vector<std::vector<size_t>> includers; // includers[h]: the inputs that include h (built for the first name)
    for (const auto& [name, headers] : declared)
    {
      std::set<std::string> types, stems;
      for (const auto& [header, type] : headers)
      {
        types.insert(type);
        stems.insert(stemOf(header));
      }
      if (types.size() < 2 || stems.size() < headers.size())
        continue;
      if (includers.empty())
      {
        includers.resize(inputs.size());
        for (size_t k = 0; k < inputs.size(); ++k)
          for (size_t h : includedInputs[k])
            includers[h].push_back(k);
      }
      // the files each header reaches: itself and its includers', directly or not
      std::vector<std::vector<size_t>> seeing;
      std::vector<int> seen(inputs.size(), 0);
      bool twice = false;
      for (const auto& [header, type] : headers)
      {
        std::vector<size_t> files = {header};
        std::vector<bool> listed(inputs.size(), false);
        listed[header] = true;
        for (size_t at = 0; at < files.size(); ++at)
          for (size_t k : includers[files[at]])
            if (!listed[k])
            {
              listed[k] = true;
              files.push_back(k);
            }
        for (size_t k : files)
          twice = twice || ++seen[k] > 1;
        seeing.push_back(std::move(files));
      }
      if (twice)
        continue;
      for (size_t i = 0; i < headers.size(); ++i)
        for (size_t k : seeing[i])
          fileAliasRenames[&inputs[k]].emplace(name, name + "Of" + stemOf(headers[i].first));
    }
  }
  // The converted files' class definitions and aliases by their own name (FileConverter::classesByName).
  std::map<std::string, std::vector<Decl*>> classesByName;
  {
    std::function<void(Span<Decl*>)> collect = [&](Span<Decl*> decls)
    {
      for (Decl* d : decls)
        if (d->kind == NodeKind::NamespaceDecl)
          collect(static_cast<NamespaceDecl*>(d)->decls);
        else if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isDefinition && !static_cast<ClassDecl*>(d)->name.empty() &&
                 static_cast<ClassDecl*>(d)->name.last().symbol != UINT32_MAX)
        {
          classesByName[std::string(symbols.name(static_cast<ClassDecl*>(d)->name.last().symbol))].push_back(d);
          collect(static_cast<ClassDecl*>(d)->members);
        }
        else if (d->kind == NodeKind::UsingAliasDecl)
          classesByName[std::string(symbols.name(static_cast<UsingAliasDecl*>(d)->name))].push_back(d);
    };
    for (const ConvertInput& in : inputs)
      if (in.parsed && !in.parsed->isImported)
        collect(in.parsed->decls);
  }
  // {fmt}'s formatters of the program's types (FileConverter::fmtFormatterShape) are their appendTo: after the member
  // function a formatter's value is (`t.base()`), each class it formats gets `void appendTo(std::String &out) const { out
  // << this->base(); }`, the class a specialization names (`fmt::formatter<Label>`) or each class whose own members meet
  // the concept its parameter is constrained by (OpenTTD's `template <ConvertibleThroughBase T, typename Char>`: PoolID,
  // StrongType::Typedef, BaseBitSet, OverflowSafeInt, DestinationID), a class template's for all its instances. The value
  // is a number or a text, which kpp's text writes as {fmt} does, or of a type a parameter of the class gives, a number in
  // each instance the program names (numberAt). A class that declares no such function, const and taking no argument, or
  // an appendTo of its own, gets none, and printing one stays the error it was ("has no appendTo"). A formatter goes where
  // it gave a class its appendTo, the enumerations' one always (fmtKindOf writes an enumeration's field as its number).
  std::map<const Decl*, std::string> fmtTextMembers;
  std::set<const Decl*> fmtFormatters;
  const Decl* fmtEnumerationsFormatter = nullptr; // (becomes fmtText, which a field of a value of unknown type calls)
  // The concepts of the formatters that go (`template <ConvertibleThroughBase T, typename Char>`) and the member function
  // whose value each writes (`base`): fmtText of a value its concept takes is the fmtText of that member's value, its
  // number, as {fmt} wrote it through the formatter (FileConverterDeclarations).
  std::vector<std::pair<std::string, std::string>> fmtTextConcepts;
  {
    std::vector<const ClassDecl*> classes;
    std::vector<FileConverter::FmtFormatter> formatters;
    std::map<uint32_t, const VariableDecl*> concepts; // by name; null where two share it
    std::function<void(Span<Decl*>)> collect = [&](Span<Decl*> decls)
    {
      for (Decl* d : decls)
        if (d->kind == NodeKind::NamespaceDecl)
          collect(static_cast<NamespaceDecl*>(d)->decls);
        else if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isDefinition)
        {
          auto* c = static_cast<ClassDecl*>(d);
          if (FileConverter::FmtFormatter f; FileConverter::fmtFormatterShape(c, symbols, f))
            formatters.push_back(f);
          else
          {
            classes.push_back(c);
            collect(c->members);
          }
        }
        else if (auto* v = static_cast<VariableDecl*>(d); d->kind == NodeKind::VariableDecl && d->isTemplate && !v->type && v->init &&
                                                          v->name.parts.size() == 1 && v->name.last().symbol != UINT32_MAX)
        {
          auto [it, added] = concepts.emplace(v->name.last().symbol, v);
          if (!added && it->second != v)
            it->second = nullptr;
        }
    };
    for (const ConvertInput& in : inputs)
      if (in.parsed && !in.parsed->isImported && !in.c)
        collect(in.parsed->decls);
    // Whether each instance of class template c the program names has a number at c's parameter p: {fmt} wrote the value
    // of a type p gives by that type's formatter, an enumeration's as its number (OpenTTD's formatter of every
    // enumeration), and kpp's text of an enumeration is its name. Each use of c names a number there, through aliases,
    // or a template's parameter: c's own (its code), a partial specialization's (whose uses name its arguments), a
    // function template's (deduced from the types its arguments name; one given explicitly, `f<E>()`, is not looked at),
    // or a class or alias template's whose uses give it a number, checked so.
    std::map<Decl*, std::vector<const NamedType*>> templateUses;
    std::map<const Decl*, std::pair<Decl*, int>> parameterOwners;
    bool usesRead = false;
    std::set<std::pair<Decl*, int>> numberAtVisiting;
    std::function<bool(Decl*, int)> numberAt;
    std::function<bool(const Node*, Decl*, int)> numberArgument = [&](const Node* a, Decl* c, int depth) -> bool
    {
      if (!a || depth > 8)
        return false;
      if (a->kind == NodeKind::BuiltinType || a->kind == NodeKind::ConstType)
        return FileConverter::fmtNumberType(static_cast<const Type*>(a), symbols);
      if (a->kind != NodeKind::NamedType)
        return false;
      auto* t = static_cast<const NamedType*>(a);
      if (FileConverter::fmtNumberType(t, symbols))
        return true;
      Decl* d = t->resolved;
      if (d && d->kind == NodeKind::UsingAliasDecl && d->templateParams.empty())
        return numberArgument(static_cast<UsingAliasDecl*>(d)->type, c, depth + 1);
      if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return numberArgument(static_cast<VariableDecl*>(d)->type, c, depth + 1);
      if (!d || d->kind != NodeKind::TemplateParamDecl)
        return false;
      auto owner = parameterOwners.find(d);
      if (owner == parameterOwners.end())
        return false;
      Decl* o = owner->second.first;
      if (Decl* definition = o->kind == NodeKind::ClassDecl ? global.definitionOf(o) : nullptr)
        o = definition;
      if (o == c || o->kind == NodeKind::FunctionDecl ||
          (o->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(o)->name.empty() && static_cast<ClassDecl*>(o)->name.last().hasTemplateArgs))
        return true;
      return (o->kind == NodeKind::ClassDecl || o->kind == NodeKind::UsingAliasDecl) && numberAt(o, owner->second.second);
    };
    numberAt = [&](Decl* c, int p) -> bool
    {
      if (!usesRead)
      {
        usesRead = true;
        for (const ConvertInput& in : inputs)
          if (in.parsed && !in.parsed->isImported && !in.c)
            forEachNode(in.parsed->decls, [&](Node* n)
            {
              if (n->kind == NodeKind::ClassDecl || n->kind == NodeKind::FunctionDecl || n->kind == NodeKind::UsingAliasDecl ||
                  n->kind == NodeKind::VariableDecl)
              {
                auto* d = static_cast<Decl*>(n);
                for (uint32_t k = 0; k < d->templateParams.size(); ++k)
                  parameterOwners.emplace(d->templateParams[k], std::pair<Decl*, int>(d, int(k)));
              }
              if (n->kind != NodeKind::NamedType)
                return;
              auto* t = static_cast<NamedType*>(n);
              if (!t->resolved || t->name.empty() || !t->name.last().hasTemplateArgs ||
                  (t->resolved->kind != NodeKind::ClassDecl && t->resolved->kind != NodeKind::UsingAliasDecl))
                return;
              Decl* definition = t->resolved->kind == NodeKind::ClassDecl ? global.definitionOf(t->resolved) : nullptr;
              templateUses[definition ? definition : t->resolved].push_back(t);
            });
      }
      if (!numberAtVisiting.insert({c, p}).second)
        return true; // (a cycle: the other uses decide)
      bool numbers = true;
      if (auto found = templateUses.find(c); found != templateUses.end())
        for (const NamedType* t : found->second)
          if (p >= int(t->name.last().templateArgs.size()) || !numberArgument(t->name.last().templateArgs[p], c, 0))
          {
            numbers = false;
            break;
          }
      numberAtVisiting.erase({c, p});
      return numbers;
    };
    for (const FileConverter::FmtFormatter& f : formatters)
    {
      if (f.enumerations)
      {
        fmtFormatters.insert(f.specialization);
        fmtEnumerationsFormatter = f.specialization;
        continue;
      }
      std::vector<const ClassDecl*> covered;
      if (f.conceptName != UINT32_MAX)
      {
        if (auto found = concepts.find(f.conceptName); found != concepts.end() && found->second)
          for (const ClassDecl* c : classes)
            if (FileConverter::fmtMeetsConcept(c, found->second, symbols))
              covered.push_back(c);
      }
      else
      {
        // (the class the subject names, through aliases)
        const Type* t = f.subject;
        for (int depth = 0; t && t->kind == NodeKind::NamedType && depth < 8; ++depth)
        {
          Decl* d = static_cast<const NamedType*>(t)->resolved;
          if (d && d->kind == NodeKind::UsingAliasDecl)
            t = static_cast<UsingAliasDecl*>(d)->type;
          else if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
            t = static_cast<VariableDecl*>(d)->type;
          else
          {
            if (d && d->kind == NodeKind::ClassDecl)
              if (Decl* def = global.definitionOf(d); def && def->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(def)->isDefinition)
                covered.push_back(static_cast<ClassDecl*>(def));
            break;
          }
        }
      }
      bool written = false;
      for (const ClassDecl* c : covered)
      {
        auto named = [&](Decl* m, std::string_view name)
        {
          auto* fn = static_cast<FunctionDecl*>(m);
          return m->kind == NodeKind::FunctionDecl && fn->name.parts.size() == 1 && fn->name.last().special == 0 &&
                 fn->name.last().symbol != UINT32_MAX && symbols.name(fn->name.last().symbol) == name;
        };
        // (a class's own appendTo stays its text)
        if (std::any_of(c->members.begin(), c->members.end(), [&](Decl* m) { return named(m, "appendTo"); }))
          continue;
        for (Decl* m : c->members)
        {
          auto* fn = static_cast<FunctionDecl*>(m);
          if (!named(m, f.member) || (m->flags & DF_Static) || !(m->flags & DF_Const) ||
              std::any_of(fn->params.begin(), fn->params.end(),
                          [](Decl* p) { return p->kind != NodeKind::ParamDecl || !static_cast<ParamDecl*>(p)->defaultValue; }))
            continue;
          // (its value a text or a number, as kpp's text and {fmt} write them alike, or of a type a parameter of c gives,
          // a number in each instance of c the program names)
          int parameter = -1;
          bool number = FileConverter::fmtNumberOrParameter(fn->returnType, c, symbols, &parameter) &&
                        (parameter < 0 || numberAt(const_cast<ClassDecl*>(c), parameter));
          if (!number && !FileConverter::fmtTextType(fn->returnType, symbols))
            continue;
          fmtTextMembers.emplace(m, "void appendTo(std::String &out) const { out << this->" + f.member + "(); }");
          written = true;
          break;
        }
      }
      if (written)
        fmtFormatters.insert(f.specialization);
      if (written && f.conceptName != UINT32_MAX)
        fmtTextConcepts.emplace_back(std::string(symbols.name(f.conceptName)), f.member);
    }
  }
  // The files left out below, for the classes defined only there (FileConverter::leftOutFiles).
  std::set<const ParsedFile*> leftOutFiles;
  for (const ConvertInput& in : inputs)
  {
    std::string rel = relativeTo(in.path, roots);
    if (in.parsed && (fileForOtherPlatform(rel) || (inputByPath.count(pathKey(in.path)) && !reached[&in - inputs.data()]) ||
                      filesNotBuilt.count((in.path.parent_path().filename() / in.path.filename()).generic_string())))
      leftOutFiles.insert(in.parsed);
  }
  // (the interface headers first: the constants they make are written by name in the other files)
  std::vector<const ConvertInput*> converted;
  for (const ConvertInput& in : inputs)
    if (in.c && cScopeHeaders.count(in.path.filename().string()))
      converted.push_back(&in);
  for (const ConvertInput& in : inputs)
    if (!(in.c && cScopeHeaders.count(in.path.filename().string())))
      converted.push_back(&in);
  for (const ConvertInput* convertedInput : converted)
  {
    const ConvertInput& in = *convertedInput;
    if (!in.parsed || in.parsed->isImported || in.path.string().rfind("<", 0) == 0)
      continue;
    std::string ext = in.path.extension().string();
    // A .c file is converted as the C++ the game compiles it as (Lua's, fbuild.bff's `/TP`).
    if (ext != ".cpp" && ext != ".hpp" && ext != ".h" && ext != ".cc" && ext != ".inl" && ext != ".c")
      continue;
    std::string rel = relativeTo(in.path, roots);
    if (fileForOtherPlatform(rel))
    {
      total.add("files of other platforms left out");
      continue;
    }
    if (filesNotBuilt.count((in.path.parent_path().filename() / in.path.filename()).generic_string()))
    {
      total.add("files the build leaves out");
      continue;
    }
    if (inputByPath.count(pathKey(in.path)) && !reached[&in - inputs.data()])
    {
      total.add("headers no file includes left out");
      continue;
    }
    // (A header given alone that the library's defines configure otherwise than its import holds a
    // header-only library's implementation, fontstash.h's under FONTSTASH_IMPLEMENTATION: converted,
    // without what its import declares. zlib.h, given to minizip's conversion, stays C.)
    std::string interfaceText;
    if (cInterfaceHeaders.count(in.path.filename().string()))
    {
      size_t index = size_t(&in - inputs.data());
      const Preprocessed* full = configuration && givenCHeaders.count(index) ? configuration->impl->of(index) : nullptr;
      if (full)
        interfaceText = configuration->impl->interfaceConfigured(index);
      // (By the lines each keeps: the parse's blanking, `FAR` in zconf.h's typedefs, is no branch.)
      auto keptLines = [](const std::string& t)
      {
        std::vector<bool> kept;
        bool any = false;
        for (char c : t)
          if (c == '\n')
          {
            kept.push_back(any);
            any = false;
          }
          else if (!isspace((unsigned char)c))
            any = true;
        kept.push_back(any);
        return kept;
      };
      if (!full || keptLines(interfaceText) == keptLines(full->configured))
      {
        total.add("the C library's interface headers kept as C (c-headers.txt)");
        continue;
      }
    }
    std::string key = rel.substr(0, rel.size() - ext.size()) + ".kpp";
    FileConverter fc(in, global, symbols);
    fc.cInterfaceHeaders = &cInterfaceHeaders;
    fc.cInterfaceNames = &cInterfaceNames;
    fc.cGivenHeader = givenCHeaders.count(size_t(&in - inputs.data())) > 0;
    if (!interfaceText.empty())
      fc.cInterfaceText = &interfaceText;
    if (configuration)
      fc.cPrivateNames = &configuration->impl->cPrivateNames;
    if (auto renames = cStaticRenames.find(&in); renames != cStaticRenames.end())
      fc.cStaticRenames = &renames->second;
    if (auto own = cPrivate.find(&in); own != cPrivate.end())
      fc.cPrivate = &own->second;
    fc.cConfiguredImports = &cConfiguredImports;
    fc.cWrittenOutMacros = &cWrittenOutMacros;
    fc.cScopeHeaders = &cScopeHeaders;
    fc.cScopeConstants = &cScopeConstants;
    fc.scopedLibraryNames = &scopedLibraryNames;
    fc.scopedLibraries = &scopedLibraries;
    fc.scopedHeaders = &scopedHeaders;
    fc.scopedHeaderImports = &scopedHeaderImports;
    fc.leftOutFiles = &leftOutFiles;
    fc.functionMacroNames = &functionMacroNames;
    fc.varyingNames = &varyingNames;
    fc.declaredFunctionNames = &declaredFunctionNames;
    fc.definedFunctions = &definedFunctions;
    fc.namespaceFunctions = &namespaceFunctions;
    fc.variableTemplateNames = &variableTemplateNames;
    fc.fmtFormatFunctions = &fmtFormatFunctions;
    fc.fmtFormatFunctionNames = &fmtFormatFunctionNames;
    fc.classesByName = &classesByName;
    fc.fmtTextMembers = &fmtTextMembers;
    fc.fmtFormatters = &fmtFormatters;
    fc.fmtEnumerationsFormatter = fmtEnumerationsFormatter;
    fc.fmtTextConcepts = &fmtTextConcepts;
    fc.leftOutTests = &leftOutTests;
    fc.leftOutTestsFound = &leftOutTestsFound;
    if (auto dropped = implicitDropped.find(key); dropped != implicitDropped.end())
    {
      fc.implicitDropped = &dropped->second;
      fc.implicitDroppedFound = &implicitDroppedFound[key];
    }
    fc.suitesConverted = &suitesConverted;
    if (auto kept = keptCLibraries.find(in.path.parent_path().filename().string()); kept != keptCLibraries.end())
      fc.keptCLibraries = &kept->second;
    fc.scopeNames = &scopeNames;
    fc.namespaceDirectives = &namespaceDirectives;
    fc.libraryTypes = &libraryTypes;
    fc.opaqueKept = &opaqueKept;
    fc.programNames = &programNames;
    if (auto overloads = privateOverloads.find(&in); overloads != privateOverloads.end())
      fc.privateOverloads = overloads->second;
    if (auto shared = headerSharedNames.find(&in); shared != headerSharedNames.end())
      fc.headerSharedNames = shared->second;
    fc.macroClasses = &macroClasses;
    fc.bitfieldMacro = &bitfieldMacro;
    fc.braceableClasses = &braceableClasses;
    fc.inlineBodies = &inlineBodies;
    fc.superAliases = &superAliases;
    fc.headerMacros = &headerMacros;
    fc.headerAliases = &headerAliases;
    if (auto renames = fileAliasRenames.find(&in); renames != fileAliasRenames.end())
      fc.fileAliasRenames = renames->second;
    if (configuration)
      fc.preprocessed = configuration->impl->find(in.path);
    if (configuration && in.c)
      fc.cMacros = &configuration->impl->cMacros;
    if (auto ip = inputByPath.find(pathKey(in.path)); ip != inputByPath.end())
    {
      fc.includedMacros = visibleMacros(ip->second);
      if (const MacroMap* context = includerContext(ip->second))
        fc.includedMacros.push_back(context);
      fc.objectMacros = visibleObjectMacros(ip->second);
      // (and the object-like ones a shared header gets: pool_type.hpp's EMPTY_BASES, readCommonMacros)
      if (!in.c && sharedHeader(ip->second))
        for (const auto& [name, file] : commonMacrosOf(ip->second))
          if (auto o = ownObjects[file].find(name); o != ownObjects[file].end())
            fc.objectMacros.emplace(name, o->second);
      if (!in.c)
        fc.valueMacros = visibleValueMacros(ip->second);
      // C++: a string macro the build defines (buildDefines: a -D flag, OpenTTD's `-DPERSONAL_DIR=".openttd"`, given
      // in --convert-predefines' file) holds in every file, written out at its uses as a header's string macro is (a
      // header's definition of the name stands). The implementation's (`__VERSION__ "Clang 19.1.5"`, `__INT64_FMTd__`,
      // names reserved to it) are the C++ compiler's, which kpp is not: a use of one stays an error.
      if (!in.c)
        for (const auto& [name, body] : buildDefines())
          if (isStringLiterals(body) && !(name.size() > 1 && name[0] == '_' && (name[1] == '_' || isupper((unsigned char)name[1]))))
            fc.objectMacros.emplace(name, body);
      // The converter's own rewrite of a name stands over a header's definition of it, which may
      // differ by configuration: AlwaysInline.hpp's ALWAYS_INLINE is nothing in DEBUG and
      // __forceinline in Release, [[forceinline]] in both (design.md 12).
      if (!in.c)
        for (const auto& [name, value] : knownMacros)
          fc.objectMacros.erase(name);
      // C: a header holds in the files that include it, with what they define before it (trees.h's
      // tables are D_CODES long, deflate.h's macro, which trees.c includes first).
      if (in.c && fc.isHeader())
        for (size_t k = 0; k < inputs.size(); ++k)
          if (k != ip->second && std::find(includedInputs[k].begin(), includedInputs[k].end(), ip->second) != includedInputs[k].end())
            for (const auto& [name, body] : visibleObjectMacros(k))
              fc.objectMacros.emplace(name, body);
      // C: a define of the library's that is a name holds in every file, written out at its uses
      // (stb_image_write's `STBIW_ZLIB_COMPRESS(data, data_len, out_len, quality)`)
      if (in.c && configuration)
        for (const auto& [name, body] : configuration->impl->cNameDefines)
          fc.objectMacros.emplace(name, body);
      fc.siblingIncludes = &siblingIncludes[ip->second];
      fc.includedElsewhere = includedElsewhere[ip->second];
      for (const auto& [name, body] : headerObjects)
        if (!knownMacros.count(name)) // the converter's own rewrite (SDL_PRIs64) stands
          fc.objectMacros.emplace(name, body);
    }
    fc.variants = &variants;
    fc.carriedDefaults = &carriedDefaults;
    fc.carriedTemplateDefaults = &carriedTemplateDefaults;
    if (OverrideFile* ov = overrideFor(key))
    {
      fc.overrides = &ov->keys;
      fc.memberOverrides = &ov->memberClasses;
    }
    Piece piece;
    piece.text = fc.run();
    piece.counts = fc.counts;
    piece.todos = fc.todos;
    piece.cImports = fc.cImports;
    piece.source = in.path.string();
    piece.header = ext != ".cpp" && ext != ".cc" && ext != ".c";
    piece.scopeInterface = in.c && cScopeHeaders.count(in.path.filename().string());
    piece.scopeFunctions = fc.scopeFunctions;
    piece.catchTests = fc.catchTests;
    outputs[key].push_back(std::move(piece));
    for (auto& [k, v] : fc.counts.values)
      total.add(k, v);
  }
  // (A conversion without the tests, the headline's, has none to find.)
  for (const auto& [test, why] : leftOutTests)
    if (!suitesConverted.empty() && !leftOutTestsFound.count(test))
      fprintf(stderr, "convert: %s: no converted test is %s\n", (overridesDir / "left-out-tests.txt").generic_string().c_str(), test.c_str());
  // (An entry of a file converted here whose mark is not: one a platform or configuration of its own
  // declares, or gone with the game's source. Its mark is written where it comes back.)
  for (const auto& [file, keys] : implicitDropped)
    if (outputs.count(file))
      for (const std::string& k : keys)
        if (!implicitDroppedFound[file].count(k))
          total.add("implicit-dropped.txt entries of a converted file that found no mark");
  // Where a file is written: below its root's name (its key, by which its overrides are found), or
  // with --convert-base, at its root's path below that directory, so that the output mirrors the
  // source tree (C:/Factorio/libraries/Lua/lapi.c as libraries/Lua/lapi.kpp).
  std::map<std::string, std::string> rootPaths;
  if (!baseDir.empty())
  {
    std::error_code ec;
    std::filesystem::path base = std::filesystem::absolute(baseDir, ec).lexically_normal();
    for (const auto& root : roots)
    {
      std::filesystem::path r = std::filesystem::absolute(root, ec).lexically_normal();
      if (!std::filesystem::is_directory(r, ec))
        r = r.parent_path();
      std::filesystem::path rel = r.lexically_relative(base);
      if (!rel.empty() && rel.native()[0] != '.')
        rootPaths[r.filename().generic_string()] = rel.generic_string();
    }
  }
  auto outputKey = [&](const std::string& key) -> std::string
  {
    size_t slash = key.find('/');
    if (slash != std::string::npos)
      if (auto it = rootPaths.find(key.substr(0, slash)); it != rootPaths.end())
        return it->second + key.substr(slash);
    return key;
  };
  // The configured imports' headers (c-headers.txt), beside the library's converted files.
  for (const auto& [header, configured] : cConfiguredImports)
  {
    std::string text;
    if (!readFile(overridesDir / configured, text))
    {
      fprintf(stderr, "convert: %s: no %s for c-headers.txt's `%s %s`\n", overridesDir.generic_string().c_str(), configured.c_str(), header.c_str(),
              configured.c_str());
      continue;
    }
    std::error_code ec;
    // (beside the header it configures: zstd.h's directory)
    std::vector<std::filesystem::path> beside;
    for (const ConvertInput& in : inputs)
      if (in.path.filename().string() == header)
        beside.push_back(in.path.parent_path());
    for (const auto& root : roots)
      beside.push_back(root);
    for (const auto& directory : beside)
      if (std::filesystem::is_directory(directory, ec))
      {
        std::filesystem::path outPath = outDir / outputKey(relativeTo(directory / configured, roots));
        std::filesystem::create_directories(outPath.parent_path(), ec);
        writeConvertedFile(outPath, text);
        total.add("configured imports written (c-headers.txt)");
        break;
      }
  }
  std::string report = "# Conversion report\n\n";
  size_t files = 0;
  // Each library's (each root's) C imports, in its files' include order, and the names its files use
  // of the headers C++'s standard headers bring in (writeLibraryImports).
  struct LibraryImports
  {
    std::vector<std::string> imports;
    std::map<std::string, std::set<std::string>> used; // padding header -> names
  };
  std::map<std::string, LibraryImports> libraryImports;
  // The namespaces some file holds something in (withoutEmptyNamespaces keeps a file's empty one
  // that is the only declaration of its namespace): the converted files, their hand-written parts and
  // the added files.
  std::set<std::string> holdingNamespaces;
  for (const auto& [key, pieces] : outputs)
    for (const Piece& p : pieces)
      noteNamespacesHolding(p.text, holdingNamespaces);
  for (const auto& [key, ov] : overrideFiles)
    if (ov) // (a key without an override file has none)
      noteNamespacesHolding(ov->appended, holdingNamespaces);
  if (!overridesDir.empty())
  {
    std::error_code ec;
    if (std::filesystem::is_directory(overridesDir / "added", ec))
      for (const auto& entry : std::filesystem::recursive_directory_iterator(overridesDir / "added", ec))
        if (std::string addedText; entry.is_regular_file(ec) && readFile(entry.path(), addedText))
          noteNamespacesHolding(addedText, holdingNamespaces);
  }
  auto rootOf = [](const std::string& key) { return key.find('/') == std::string::npos ? std::string() : key.substr(0, key.find('/')); };
  auto noteLibraryText = [&](const std::string& root, const std::string& text)
  {
    LibraryImports& library = libraryImports[root];
    std::set<std::string> identifiers = identifiersOf(text);
    for (const auto& [header, names] : paddingHeaderNames())
      for (const std::string& name : identifiers)
        if (names.count(name))
          library.used[header].insert(name);
  };
  // Each output file's text: its pieces joined, a header's first, and each body defined below its declaration moved to
  // it. Then what every file's text holds of the not-equal operators of a class defined in another file
  // (NotEqualsAcross), before each file's are dropped.
  std::map<std::string, std::string> joinedTexts;
  for (auto& [key, pieces] : outputs)
  {
    std::stable_sort(pieces.begin(), pieces.end(), [](const Piece& a, const Piece& b) { return a.header && !b.header; });
    // (no line naming the sources: the file reads as the program's own, kovarex 2026-11-04;
    // CONVERSION.md lists what each file was converted from)
    std::string text;
    // (the line kpp --convert-library finds a library's interface files by: scopedNamesOf)
    if (std::any_of(pieces.begin(), pieces.end(), [](const Piece& p) { return p.scopeInterface; }))
    {
      text += std::string(scopeInterfaceLine) + "\n";
      // (its functions, whose declarations go: their definitions are in the library's files)
      std::vector<std::string> functions;
      for (const Piece& p : pieces)
        functions.insert(functions.end(), p.scopeFunctions.begin(), p.scopeFunctions.end());
      std::string line = scopeFunctionsLine;
      bool first = true;
      for (const std::string& name : functions)
      {
        if (line.size() + name.size() + 2 > 110)
        {
          text += line + ",\n";
          line = "//  ";
          first = true;
        }
        line += (first ? " " : ", ") + name;
        first = false;
      }
      if (!functions.empty())
        text += line + "\n";
      text += "\n";
    }
    for (const Piece& p : pieces)
    {
      text += std::string_view(p.text).substr(byteOrderMarkLength(p.text));
      if (text.empty() || text.back() != '\n')
        text += '\n';
      text += '\n';
    }
    joinedTexts[key] = resolveInlineBodies(std::move(text), total);
  }
  NotEqualsAcross notEqualsAcross;
  for (const auto& [key, text] : joinedTexts)
    noteNotEqualsAcross(text, notEqualsAcross);
  for (auto& [key, pieces] : outputs)
  {
    std::filesystem::path outPath = outDir / outputKey(key);
    std::error_code ec;
    std::filesystem::create_directories(outPath.parent_path(), ec);
    OverrideFile* ov = overrideFor(key);
    std::string text = std::move(joinedTexts[key]);
    std::vector<std::string> notEqualReview;
    text = withNotEqualsDropped(text, total, notEqualReview, &notEqualsAcross);
    text = withSuiteHeadersResolved(std::move(text), total);
    // (before the long lines are split: a test's name may be a long string)
    bool catchTests = std::any_of(pieces.begin(), pieces.end(), [](const Piece& p) { return p.catchTests; });
    if (catchTests)
      text = withCatchTestsResolved(std::move(text), total);
    // (a conversion the configurations merge gets them in convertMerge, the last step, with the empty
    // lines: here, around an #if group's marks, the texts of two configurations would differ; so do its
    // long lines, StyleLongLines.inl)
    if (!convertMarks)
      text = withOneLiners(withLongLinesSplit(text));
    // (Catch2's CHECK is `check`: a function that calls it is a test one too, and no `check` is renamed)
    if (catchTests)
      text = withTestDeclarationsMarked(std::move(text), total, true);
    else if (convertNativeTests && key.rfind("tests/", 0) == 0)
      text = withTestDeclarationsMarked(withLocalChecksRenamed(std::move(text), total), total);
    if (ov)
    {
      // The hand-written part: appended, its definitions replaced the converted ones above.
      text += "// --- Hand-written, from " + (overridesDir / key).generic_string() + " ---\n\n" + ov->appended;
      if (text.back() != '\n')
        text += '\n';
      total.add("files with overrides");
      for (const auto& [name, m] : ov->memberClasses)
        if (!m.used)
        {
          // Members for a class this file does not define would be lost: say so.
          fprintf(stderr, "convert: %s: the members of %s have no class to join\n", (overridesDir / key).generic_string().c_str(), name.c_str());
          total.add("hand-written members with no class");
        }
    }
    size_t namespacesRemoved = 0, namespacesKept = 0;
    text = withoutEmptyNamespaces(text, holdingNamespaces, namespacesRemoved, namespacesKept);
    total.add("empty namespaces removed", namespacesRemoved);
    total.add("empty namespaces kept: the program's only declaration of their namespace", namespacesKept);
    size_t blankLinesRemoved = 0;
    text = withTidyBlankLines(text, blankLinesRemoved);
    total.add("blank lines removed (runs, at the start and end, inside braces)", blankLinesRemoved);
    for (const Piece& p : pieces)
      for (const std::string& header : p.cImports)
        if (std::vector<std::string>& imports = libraryImports[rootOf(key)].imports; std::find(imports.begin(), imports.end(), header) == imports.end())
          imports.push_back(header);
    noteLibraryText(rootOf(key), text);
    if (writeConvertedFile(outPath, text))
      ++files;
    report += "## " + outputKey(key) + "\n";
    for (const Piece& p : pieces)
    {
      report += "- " + std::filesystem::path(p.source).filename().string() + ":";
      for (auto& [k, v] : p.counts.values)
        report += " " + k + " " + std::to_string(v) + ";";
      report += "\n";
      for (const std::string& t : p.todos)
        report += "  - TODO " + t + "\n";
    }
    for (const std::string& t : notEqualReview)
      report += "- TODO " + t + "\n";
  }
  // Hand-written files with no C++ counterpart (overrides/added/...), written into the output at
  // their path below added/: the DirectX backend's COM interfaces and CComPtr.
  if (!overridesDir.empty())
  {
    std::error_code ec;
    std::filesystem::path added = overridesDir / "added";
    if (std::filesystem::is_directory(added, ec))
      for (const auto& entry : std::filesystem::recursive_directory_iterator(added, ec))
        if (entry.is_regular_file(ec))
        {
          std::string addedKey = entry.path().lexically_relative(added).generic_string();
          // (only for a library this conversion converts: Linux's leaves StackWalker out; a C
          // library's added files are named by their path below the base, libraries/NAME/...)
          std::string addedRoot = addedKey.substr(0, addedKey.find('/'));
          if (addedRoot != "libraries" && std::none_of(roots.begin(), roots.end(), [&](const std::filesystem::path& r) { return r.filename().generic_string() == addedRoot; }))
            continue;
          std::filesystem::path rel = outputKey(addedKey);
          std::filesystem::path target = outDir / rel;
          std::string addedText;
          if (!readFile(entry.path(), addedText))
            continue;
          noteLibraryText(rootOf(addedKey), addedText);
          std::filesystem::create_directories(target.parent_path(), ec);
          if (writeConvertedFile(target, addedText))
          {
            ++files;
            total.add("hand-written files added");
            report += "## " + rel.generic_string() + "\n- added from " + entry.path().generic_string() + "\n";
          }
        }
  }
  // Each library's C imports, once, in its c-imports.kpp: an import is the program's wherever it is
  // written (design.md 5), so its files start with their code. In the include order of its files,
  // not sorted: a Windows header may need another before it (dbghelp.h and psapi.h windows.h). The
  // C headers that C++'s standard headers bring in (stdlib.h, string.h, stdio.h: <string> and
  // <memory> include them) are imported only where a file uses a name of theirs it includes no
  // header for, with those names in a comment.
  for (const auto& [root, library] : libraryImports)
  {
    std::string lines;
    size_t count = 0;
    for (const auto& [header, names] : library.used)
      if (std::find(library.imports.begin(), library.imports.end(), header) == library.imports.end())
      {
        std::string shown;
        size_t n = 0;
        for (const std::string& name : names)
          if (n++ < 4)
            shown += (shown.empty() ? "" : ", ") + name;
        lines += "extern \"C\" import \"" + header + "\"; // " + shown + (names.size() > 4 ? ", ..." : "") + " (C++'s headers brought it in)\n";
        ++count;
        total.add("C imports for names C++'s headers brought in (c-imports.kpp)");
      }
    for (const std::string& header : library.imports)
    {
      lines += "extern \"C\" import \"" + header + "\";\n";
      ++count;
    }
    if (!count)
      continue;
    std::string text = "// The C headers this library imports, written once by kpp --convert from its files' #includes:\n"
                       "// an import is the whole program's wherever it is written (design.md 5), so the files start with\n"
                       "// their code. In the include order of the files (a Windows header may need another before it).\n\n" +
                       lines;
    std::filesystem::path outPath = outDir / outputKey(root.empty() ? std::string("c-imports.kpp") : root + "/c-imports.kpp");
    std::error_code ec;
    std::filesystem::create_directories(outPath.parent_path(), ec);
    if (writeConvertedFile(outPath, text))
      ++files;
    total.add("library C import files written (c-imports.kpp)");
    total.add("C imports written (c-imports.kpp)", count);
    report += "## " + outputKey(root.empty() ? std::string("c-imports.kpp") : root + "/c-imports.kpp") + "\n- the library's C imports: " + std::to_string(count) + "\n";
  }
  std::string summary = "Files written: " + std::to_string(files) + "\n\n";
  for (auto& [k, v] : total.values)
    summary += "- " + k + ": " + std::to_string(v) + "\n";
  report.insert(strlen("# Conversion report\n\n"), summary + "\n");
  writeConvertedFile(outDir / "CONVERSION.md", report);
  return summary;
}

// --- the game's two configurations made one (design.md 12, "The game's DEBUG as config::debug") ---

