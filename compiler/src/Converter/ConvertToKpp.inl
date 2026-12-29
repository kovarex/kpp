// ConvertToKpp.inl: convertToKpp: every file converted and written.
// Part of convert.cpp, included where it stood (a file of its own since 2026-11-05, moved without a change).

std::string convertToKpp(const std::vector<ConvertInput>& inputs, GlobalScope& global, SymbolTable& symbols,
                         const std::vector<std::filesystem::path>& roots, const std::filesystem::path& outDir,
                         const std::filesystem::path& overridesDir, const SourceConfiguration* configuration,
                         const std::filesystem::path& libraryDir, const std::filesystem::path& baseDir)
{
  useTheBuildsWindowsNames(); // (LoadLibraryW ... in a build that defines UNICODE)
  // A file's key is its root's name and its path below it (relativeTo): its overrides are found by it, and it is written
  // at it, or with --convert-base below the path of the root of that name (outputKey). Roots that the keys cannot tell
  // apart are an error, and nothing is written: with --convert-base, of two roots of one name the last one's path was
  // taken for both, so the files of the other were written below it, and two files of one key were one output, silently
  // (Unreal's TargetPlatform/Public and DerivedDataCache/Public, 2026-12-02). A file given alone is named by as many of
  // its directories as tell it from the other roots (convertRoots), and a root inside a directory given before it names
  // nothing, so neither is compared by its directory's name alone.
  convertErrors = 0;
  const ConvertRoots rootKeys = convertRoots(roots); // (the names the roots' files are keyed below: relativeTo)
  {
    std::error_code ec;
    std::filesystem::path base = std::filesystem::absolute(baseDir, ec).lexically_normal();
    auto belowBase = [&](const std::filesystem::path& r)
    {
      std::filesystem::path rel = r.lexically_relative(base);
      return !baseDir.empty() && !rel.empty() && rel.native()[0] != '.';
    };
    std::map<std::string, std::filesystem::path> rootNamed; // a root's name -> its directory (a file's, given alone)
    for (size_t i = 0; i < roots.size(); ++i)
    {
      const std::filesystem::path& root = roots[i];
      const std::filesystem::path& r = rootKeys.directories[i];
      const std::string& name = rootKeys.names[i];
      if (!rootKeys.naming[i])
        continue;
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
    std::map<std::string, const ConvertInput*> keyed, pathed;
    for (const ConvertInput& in : inputs)
      if (!convertErrors && in.parsed && !in.parsed->isImported && in.path.string().rfind("<", 0) != 0)
      {
        // (Two files whose paths differ only in the case of letters, which Linux tells apart: pathKeyOf, by which a file is
        // found here, takes them for one, as Windows does, and one of them was left out of the conversion, silently.)
        auto [same, first] = pathed.emplace(pathKeyOf(in.path), &in);
        if (std::error_code ec;
            !first && same->second->path != in.path && !std::filesystem::equivalent(same->second->path, in.path, ec))
        {
          fprintf(stderr,
                  "%s: error: the path of this file and that of %s differ only in the case of letters, and the converter takes "
                  "them for one, as Windows does: one of the two would be left out; rename one, or leave it out (--exclude)\n",
                  in.path.generic_string().c_str(), same->second->path.generic_string().c_str());
          ++convertErrors;
          continue;
        }
        auto [other, added] = keyed.emplace(relativeTo(in.path, rootKeys), &in);
        if (!added && pathKeyOf(other->second->path) != pathKeyOf(in.path))
        {
          fprintf(stderr,
                  "%s: error: this file and %s are both %s, below roots the keys do not tell apart: a converted file is written at its "
                  "key, its root's name and its path below it, by which its overrides are found, so the two would be one; give a "
                  "directory above or below one of the roots\n",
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
    bool callsToStringAsStd = false;
    std::vector<std::string> todos;
    std::string source;
    bool header;
    bool scopeInterface = false; // converted from an interface header (overrides/interface.txt)
    std::vector<std::string> scopeFunctions; // and its functions
    std::optional<InterfaceHeaderMacros> interfaceMacros; // and its macros
    bool catchTests = false; // its file includes Catch2's header (CatchTests.inl)
    bool googleTests = false; // it includes GoogleTest's (GoogleTests.inl)
    bool c = false;          // a C source or header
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
  // and those a line gives by a path, the end of the header's (`include/SDL3/SDL_dialog.h`): where another file of the
  // conversion has its name (cInterfaceInputs), `/` between the directories; and those a line gives by the name alone
  std::set<std::string> cInterfacePaths, cInterfaceBareNames;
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
          if (header.find_first_of("/\\") != std::string::npos)
          {
            std::replace(header.begin(), header.end(), '\\', '/');
            cInterfacePaths.insert(header);
            header = header.substr(header.rfind('/') + 1);
          }
          else
            cInterfaceBareNames.insert(header);
          cInterfaceHeaders.insert(header);
          if (space != std::string::npos)
            cConfiguredImports[header] = entry.substr(entry.find_first_not_of(" \t", space));
        }
      }
  }
  // A scoped C library's interface (overrides/interface.txt, a header a line, by its name or the end of
  // its path: zstd's zstd.h and zstd_errors.h, design.md 16): headers converted into the library's scope,
  // their number macros its constants, which every file's uses write by name (cScopeConstants, filled as
  // the headers are converted, before the other files).
  std::set<std::string> cScopeHeaders;
  std::map<std::string, std::string> cScopeConstants;
  // The scoped libraries the program uses (--convert-library): their names, by library.
  std::map<std::string, std::string> scopedLibraryNames;
  std::map<std::string, uint8_t> scopedNameKinds; // and what each is (NameKind)
  MacroArguments macroArguments;
  std::set<std::string> scopedLibraries;
  std::map<std::string, std::string> scopedHeaders; // their interface headers, as their users include them -> their library
  // What an include of a scoped library's header still imports, by the library: its C imports (its
  // c-imports.kpp's). A user took C's headers through the library's header (Lua's override_printf.h
  // included trio.h, and with it limits.h's UCHAR_MAX), and keeps them when the header itself is the
  // library's.
  std::map<std::string, std::vector<std::string>> scopedHeaderImports;
  for (const auto& [library, dir] : convertLibraries)
  {
    scopedLibraries.insert(library);
    std::set<std::string> headers;
    for (const auto& [name, kinds] : scopedNamesOf(library, dir, headers, macroArguments))
      if (scopedLibraryNames.emplace(name, library).second)
        scopedNameKinds.emplace(name, kinds);
    for (const std::string& header : headers)
      scopedHeaders.emplace(header, library);
    std::vector<std::string> imports;
    if (std::string text; readFile(dir / "c-imports.kpp", text))
      for (size_t at = text.find("import \""); at != std::string::npos; at = text.find("import \"", at + 1))
      {
        size_t start = at + 8, end = text.find('"', start);
        if (end != std::string::npos)
          imports.push_back(text.substr(start, end - start));
      }
    scopedHeaderImports[library] = imports;
  }
  // (a name the program or its C imports declare is theirs, as a bare name resolves: Windows' BYTE,
  // which zstd's mem.h declares too; the library's is reached qualified only)
  // (but the library's own interface headers given to parse with a C library that uses it: minizip's
  // zlib.h, whose names are zlib's)
  // A scoped library whose interface header an input has written in place (in-place-includes.txt: imgui_draw.cpp's
  // stb_truetype.h, which is fontstash's) is that input's own copy, static to it in C++ (STBTT_STATIC): its names
  // there are the file's, neither the library's in it nor, declared by it, the program's elsewhere, where the game
  // calls fontstash's (FontStashFactorio.cpp's stbtt_ScaleForPixelHeight). Converted beside fontstash, imgui's
  // stb_truetype was written calling fontstash's: 283 of its names qualified (fontstash::stbtt_uint8).
  auto ownCopiesOf = [&](const ConvertInput& in)
  {
    std::set<std::string> libraries;
    if (auto placed = convertInPlaceHeaders.find(pathKeyOf(in.path)); placed != convertInPlaceHeaders.end())
      for (const std::string& header : placed->second)
        if (const std::string* library = scopedLibraryOfHeader(scopedHeaders, header))
          libraries.insert(*library);
    return libraries;
  };
  if (!scopedLibraryNames.empty())
    for (const ConvertInput& in : inputs)
      if (in.parsed && !scopedLibraryOfHeader(scopedHeaders, in.path.generic_string()))
      {
        std::set<std::string> own = ownCopiesOf(in);
        auto erase = [&](const std::string& name)
        {
          if (auto found = scopedLibraryNames.find(name); found != scopedLibraryNames.end() && !own.count(found->second))
            scopedLibraryNames.erase(found);
        };
        for (Decl* d : in.parsed->decls)
        {
          if (redeclaresScoped(d, symbols, scopedLibraryNames, in.c))
            continue; // (the library's, removed where the file is converted)
          const QualifiedName* name = d->kind == NodeKind::FunctionDecl ? &static_cast<FunctionDecl*>(d)->name
                                      : d->kind == NodeKind::ClassDecl  ? &static_cast<ClassDecl*>(d)->name
                                      : d->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(d)->name
                                      : d->kind == NodeKind::EnumDecl     ? &static_cast<EnumDecl*>(d)->name
                                                                          : nullptr;
          if (name && name->parts.size() == 1 && name->last().symbol != UINT32_MAX)
            erase(std::string(symbols.name(name->last().symbol)));
          else if (d->kind == NodeKind::UsingAliasDecl)
            erase(std::string(symbols.name(static_cast<UsingAliasDecl*>(d)->name)));
          if (d->kind == NodeKind::EnumDecl)
            for (Decl* e : static_cast<EnumDecl*>(d)->enumerators)
              erase(std::string(symbols.name(static_cast<EnumeratorDecl*>(e)->name)));
        }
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
        // (`written-out HEADER`: a header of the conversion's own, whose macros the texts had written out before anything
        // read them, writeOutHeaderMacros; Blender's fork gives Python's `Py_None`, `PyObject_HEAD` so)
        else if (entry.rfind("written-out ", 0) == 0)
          continue;
        else
          headers.push_back(entry);
      }
      headerMacros = readHeaderMacros(headers, nullptr, &headerAliases, &headerObjects);
      eraseMacrosOfNothing(headerMacros);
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
  // C: the files that are the library's interface headers (c-headers.txt): those of a line's name, or the one of a line's
  // path. A name that two files of the conversion have takes a path: SDL3's src/dialog/SDL_dialog.h, which its dialog
  // drivers include, declares their function, beside its interface's include/SDL3/SDL_dialog.h, and was imported.
  std::set<size_t> cInterfaceInputs;
  std::vector<std::string> cInterfaceErrors;
  auto endsWith = [](const std::string& path, const std::string& end)
  {
    return path.size() >= end.size() && path.compare(path.size() - end.size(), end.size(), end) == 0 &&
           (path.size() == end.size() || path[path.size() - end.size() - 1] == '/');
  };
  auto nameOfSeveral = [&](const std::string& list, const std::string& name, const std::vector<size_t>& files)
  {
    std::string error = list + "'s " + name + " is the name of " + std::to_string(files.size()) + " files of the conversion (";
    for (size_t f = 0; f < files.size(); ++f)
      error += (f ? ", " : "") + relativeTo(inputs[files[f]].path, rootKeys);
    cInterfaceErrors.push_back(error + "): name the interface header by its path, or its path's end");
  };
  {
    std::map<std::string, std::vector<size_t>> byName;
    for (const auto& [key, k] : inputByPath)
      if (std::string name = inputs[k].path.filename().string(); cInterfaceHeaders.count(name))
        byName[name].push_back(k);
    for (const auto& [name, files] : byName)
    {
      std::vector<std::string> paths;
      for (const std::string& path : cInterfacePaths)
        if (endsWith(path, name))
          paths.push_back(path);
      if (paths.empty() && files.size() > 1)
      {
        nameOfSeveral("c-headers.txt", name, files);
        continue;
      }
      for (size_t k : files)
      {
        std::string path = inputs[k].path.generic_string();
        if (paths.empty() || std::any_of(paths.begin(), paths.end(), [&](const std::string& p) { return endsWith(path, p); }))
          cInterfaceInputs.insert(k);
      }
    }
  }
  // C: the files that are the scoped library's interface, one for each line of interface.txt, by its path where another
  // file has its name (OpenSSL's include/openssl/evp.h, beside its include/crypto/evp.h). A line that names no file, whose
  // header's names the library's scope would lack, is an error, and so is one that names two.
  std::set<size_t> cScopeInputs;
  for (const std::string& line : cScopeHeaders)
  {
    std::vector<size_t> files;
    for (const auto& [key, k] : inputByPath)
      if (inputs[k].c && endsWith(inputs[k].path.generic_string(), line))
        files.push_back(k);
    if (files.empty())
      cInterfaceErrors.push_back("interface.txt's " + line + " names no file of the conversion");
    else if (files.size() > 1)
      nameOfSeveral("interface.txt", line, files);
    else
      cScopeInputs.insert(files[0]);
  }
  const std::vector<std::filesystem::path> cIncludes = cIncludeDirectories(overridesDir, roots); // (C libraries)
  // C: the system headers the library's C build finds (system-macros-PLATFORM.txt's), as an #include names them
  std::set<std::string> cSystemIncludes;
  if (configuration && configuration->impl->systemHeaders())
    for (const auto& [header, found] : configuration->impl->cSystem->found)
      cSystemIncludes.insert(header);
  std::vector<std::vector<size_t>> includedInputs(inputs.size());
  // Where a file's text, as the configuration keeps it, first includes each converted file (C: objectMacrosBefore), and
  // where each of its #include lines of it start (C: the macros its includers give a header, includerGiven)
  std::vector<std::map<size_t, size_t>> includedAt(inputs.size());
  std::vector<std::map<size_t, std::vector<size_t>>> includeSites(inputs.size());
  std::vector<std::set<std::string>> externalIncludes(inputs.size()); // the file names of the other includes
  // The includes written as a file of the including file's own directory that is converted too (Lua's
  // `#include "lua.h"` in lapi.c): the converted file, never an import, whatever its name.
  std::vector<std::set<std::string>> siblingIncludes(inputs.size());
  std::vector<std::set<uint32_t>> inputIncludes(inputs.size()); // (the offsets of the #include lines that name an input)
  std::vector<std::set<uint32_t>> unreadIncludes(inputs.size()); // (and those of a file that is there but no input, nor a header)
  // C: the includes of an interface header that its import spells otherwise, by how they are written (cImportSpellings)
  std::vector<std::map<std::string, std::string>> importSpellings(inputs.size());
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
      if (relativeTo(inputs[k].path, rootKeys) == forced)
        header = k;
    if (header != SIZE_MAX)
      for (const auto& [key, k] : inputByPath)
        if (k != header && relativeTo(inputs[k].path, rootKeys).rfind(project, 0) == 0)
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
      // (the header's name with its < > or " ", a computed include's as its macro names it there: `#include
      // BLI_SYSTEM_PID_H`, Preprocessed::computedIncludes)
      std::string_view spelled;
      size_t open = t.find_first_of("<\"\n", at + 7);
      if (open != std::string_view::npos && t[open] != '\n')
      {
        size_t close = t.find(t[open] == '<' ? '>' : '"', open + 1);
        if (close == std::string_view::npos || t.substr(open, close - open).find('\n') != std::string_view::npos)
          continue;
        spelled = t.substr(open, close + 1 - open);
      }
      else if (decided && decided->computedIncludes.count(uint32_t(lineStart)))
        spelled = decided->computedIncludes.at(uint32_t(lineStart));
      else
        continue;
      std::filesystem::path name(std::string(spelled.substr(1, spelled.size() - 2)));
      // (C: the library's include directories before the roots, as SourceConfiguration's resolve finds the file; a C
      // library's `#include <header>` never beside the file, and under the roots that are directories only)
      bool cAngled = inputs[k].c && spelled[0] == '<';
      std::vector<std::filesystem::path> candidates = {inputs[k].path.parent_path() / name};
      if (inputs[k].c)
        for (const auto& directory : cIncludes)
          candidates.push_back(directory / name);
      for (const auto& root : roots)
        if (std::error_code ec; !cAngled || std::filesystem::is_directory(root, ec))
        {
          candidates.push_back(root / name);
          candidates.push_back(root.parent_path() / name);
        }
      bool converted = false;
      for (const auto& c : candidates)
        if (auto it = inputByPath.find(pathKey(c)); it != inputByPath.end())
        {
          if (cAngled && &c == &candidates[0])
            continue;
          // (the paths are compared as Windows does, without regard to case: an interface header, c-headers.txt's, is no
          // converted file whose name has other capitals: audaspace's `#include <sndfile.h>`, libsndfile's, in the folder
          // of its own SndFile.h, was that file until 2026-12-22, and nothing imported libsndfile's names)
          if (cInterfaceHeaders.count(name.filename().string()) && inputs[it->second].path.filename() != name.filename())
            continue;
          if (it->second == k)
          {
            // (a header's `#include "NAME"` of itself, which C finds beside it and its guard makes nothing, SDL3's
            // SDL_x11toolkit.h's: the converted file, as another one beside it is; `<NAME>` looks elsewhere)
            if (&c == &candidates[0] && spelled[0] == '"')
            {
              siblingIncludes[k].insert(name.string());
              converted = true;
              break;
            }
            continue;
          }
          includedInputs[k].push_back(it->second);
          inputIncludes[k].insert(uint32_t(lineStart));
          includedAt[k].emplace(it->second, lineStart);
          includeSites[k][it->second].push_back(lineStart);
          converted = true;
          // A converted file beside it (C: any converted file of the library, by whatever name: zstd's "zstd_internal.h",
          // which the game's rule would take for zstd's interface by its prefix), but an interface header of the library
          // (c-headers.txt), which stays C and is imported, whatever file of the conversion has its name too. And in C++ a
          // converted file that the include names by a path: Blender's include tree writes Cycles' includes as
          // "intern/cycles/util/windows.h", a header of its own, which until 2026-12-07 was imported as Windows'
          // windows.h (by its name), and Blender's whole C import failed on Linux.
          if (!cInterfaceInputs.count(it->second) && (&c == &candidates[0] || name.has_parent_path() || inputs[k].c))
            siblingIncludes[k].insert(name.string());
          // (C: an interface header that the file includes by a path from its own directory that no include directory of
          // the library gives, SDL3's "./khronos/vulkan/vulkan.h" and "../../video/khronos/vulkan/vulkan.h": imported by
          // its path from the libraries' directory, as the game's own import names it, "SDL3/src/video/khronos/vulkan/
          // vulkan.h", which the game's cInclude("libraries") finds; the includer's directory and `..` are nothing to
          // the program's import)
          if (inputs[k].c && &c == &candidates[0] && cInterfaceInputs.count(it->second))
          {
            std::filesystem::path header = std::filesystem::absolute(inputs[it->second].path).lexically_normal();
            bool given = std::any_of(cIncludes.begin(), cIncludes.end(), [&](const std::filesystem::path& directory)
                                     { return (std::filesystem::absolute(directory) / name).lexically_normal() == header; });
            for (std::filesystem::path at = header; !given && at.has_parent_path() && at.parent_path() != at;
                 at = at.parent_path())
              if (at.parent_path().filename() == "libraries")
              {
                importSpellings[k][name.string()] = header.lexically_relative(at.parent_path()).generic_string();
                break;
              }
          }
          break;
        }
      if (!converted)
      {
        externalIncludes[k].insert(name.filename().string());
        // (a file of no header's or source's extension, `#include "bluenoise.inc"`: a table or declarations that C++ reads there)
        static const std::set<std::string> known = {"", ".h", ".hh", ".hpp", ".hxx", ".inl", ".c", ".cc", ".cpp", ".cxx"};
        if (spelled[0] == '"' && !known.count(name.extension().string()) &&
            std::any_of(candidates.begin(), candidates.end(), [](const std::filesystem::path& c)
            {
              std::error_code ec;
              return std::filesystem::is_regular_file(c, ec);
            }))
          unreadIncludes[k].insert(uint32_t(lineStart));
      }
    }
  }
  // The files that see GoogleTest's macros (GoogleTests.inl): its header's includers, themselves or through others (Blender's
  // tests include their own testing/testing.h, which includes it), and a header that uses one and leaves the #include to the
  // files that include it (its vk_render_graph_test_types.hh).
  std::vector<bool> googleTestFiles(inputs.size(), false);
  std::vector<bool> besideGoogleTest(inputs.size(), false); // (the headers that such a file includes, also through others)
  std::set<std::string> ownTestMacros; // (of GoogleTest's names, those that the program defines itself)
  auto usesGoogleTest = [&](const ConvertInput& in)
  {
    const auto& macros = googleTestMacros(true);
    for (size_t t = 0; t + 1 < in.tokens->size(); ++t)
    {
      const Token& name = (*in.tokens)[t];
      if (name.getKind() != TokenKind::Identifier || !(*in.tokens)[t + 1].is(P::LParen) ||
          !isupper((unsigned char)in.text[name.offset]))
        continue;
      const std::string spelled(in.text.substr(name.offset, name.length));
      if (macros.count(spelled) && !ownTestMacros.count(spelled))
        return true;
    }
    return false;
  };
  for (bool more = true, first = true; more; first = false)
  {
    more = false;
    for (size_t k = 0; k < inputs.size(); ++k)
      if (!googleTestFiles[k] && !inputs[k].c &&
          (std::any_of(externalIncludes[k].begin(), externalIncludes[k].end(), isGoogleTestHeader) ||
           std::any_of(includedInputs[k].begin(), includedInputs[k].end(),
                       [&](size_t header) { return googleTestFiles[header] || isGoogleTestHeader(inputs[header].path.filename().string()); })))
        googleTestFiles[k] = more = true;
    if (first && more)
      for (const ConvertInput& in : inputs)
        forEachMacroLine(in.text, [&](std::string_view name, std::string_view, bool undefines)
        {
          if (!undefines && googleTestMacros(true).count(std::string(name)))
            ownTestMacros.emplace(name);
        });
    for (size_t k = 0; k < inputs.size(); ++k)
      if (googleTestFiles[k] || besideGoogleTest[k])
        for (size_t header : includedInputs[k])
          if (!besideGoogleTest[header] && !googleTestFiles[header] && !inputs[header].c)
          {
            besideGoogleTest[header] = more = true;
            if (usesGoogleTest(inputs[header]))
              googleTestFiles[header] = true;
          }
  }
  // An includer macro header (includerMacroHeaders) comes first in the header that relies on it, once
  // every file that includes that header has been seen to include the macro header before it.
  for (const auto& [user, provider] : includerMacroHeaders)
  {
    size_t header = SIZE_MAX, macros = SIZE_MAX;
    for (const auto& [key, k] : inputByPath)
    {
      std::string path = relativeTo(inputs[k].path, rootKeys);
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
                relativeTo(inputs[k].path, rootKeys).c_str(), user.c_str(), provider.c_str());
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
  // from the text, those in dropped #if branches too, so no header that may be included goes. A header written in place
  // that no input includes any more is not reached where given alone either (convertInPlaceOnly).
  std::vector<bool> reached(inputs.size(), false);
  {
    std::vector<size_t> work;
    auto reach = [&](size_t k)
    {
      if (!reached[k] && !convertInPlaceOnly.count(pathKeyOf(inputs[k].path)))
      {
        reached[k] = true;
        work.push_back(k);
      }
    };
    for (const auto& [key, k] : inputByPath)
    {
      const std::filesystem::path& path = inputs[k].path;
      std::string ext = path.extension().string();
      std::string rel = relativeTo(path, rootKeys);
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
  for (const std::string& error : cInterfaceErrors)
  {
    fprintf(stderr, "error: %s\n", error.c_str());
    ++convertErrors;
  }
  // C: a library's file that does not parse fails the conversion, its errors written already (the front end's): kpp's
  // parse of C refuses what the conversion has no kpp for, the address of a compound literal (C's lives to the end of
  // its block, kpp's `T{...}` to the end of its full expression), so that each is an error, not kpp of another meaning.
  for (const ConvertInput& input : inputs)
    if (input.c && input.parsed)
      convertErrors += int(input.parsed->diagnostics.size());
  // C: an #if name that nothing defines is undefined only where the library's undefined.txt says
  // the C build leaves it so; any other is an error, an #if the conversion may answer otherwise than C.
  // (Not in a file this platform's build leaves out, minizip's iowin32.c off Windows, nor in a header it does not
  // reach, curl's config-win32.h off Windows: none of their #if lines reach the conversion.)
  // (Until 2026-12-08 a copy of this check, left from before it skipped those files, ran before `reached` too: its
  // reports of their names were errors that did not fail the conversion, and tools/ports/convert.py stopped at them,
  // kpp-minizip's Linux conversion at iowin32.c's INVALID_HANDLE_VALUE. cppinput/c_if_name_of_a_header_nothing_includes)
  // (The errors of the configuration's files: a C library's defines.txt and system-macros-PLATFORM.txt, and a C++
  // conversion's system-macros-PLATFORM.txt, without which the conversion would read no system header.)
  if (configuration)
    for (const std::string& error : configuration->impl->cDefineErrors)
    {
      fprintf(stderr, "error: %s\n", error.c_str());
      ++convertErrors;
    }
  if (configuration && configuration->impl->cBuild)
  {
    std::map<std::string, std::string> unknown; // name -> where first
    for (size_t k = 0; k < inputs.size(); ++k)
      if (inputs[k].c && configuration->impl->results[k] && reached[k] &&
          !fileForOtherPlatform(relativeTo(inputs[k].path, rootKeys)))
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
      auto fallback = configuration->impl->cFallbacks.find(name);
      if (fallback != configuration->impl->cFallbacks.end())
        fprintf(stderr,
                "%s: error: an #if tests %s, which only a fallback defines (%s, a #define taken only while %s is undefined), and the "
                "library's undefined.txt does not list: the C build takes a fallback only where no header it reads, a C runtime's too, "
                "defines the name first\n",
                where.c_str(), name.c_str(), fallback->second.c_str(), name.c_str());
      else if (cOptimizationMacros.count(name) || (configuration->impl->cSystem && configuration->impl->cSystem->optimization.count(name)))
        fprintf(stderr,
                "%s: error: an #if tests %s, %s, and the library's undefined.txt does not list: its conversion is one for every "
                "configuration\n",
                where.c_str(), name.c_str(),
                name == "__OPTIMIZE__"    ? "which the C build defines in release and final (-O2) and not in debug (-O0)"
                : name == "__NO_INLINE__" ? "which the C build defines in debug (-O0) and not in release and final (-O2)"
                                          : ("which the library's system headers define otherwise in debug (-O0) than in release and final (-O2) (" +
                                             configuration->impl->cSystem->file + ")")
                                              .c_str());
      else
        fprintf(stderr, "%s: error: an #if tests %s, which nothing the conversion reads defines and the library's undefined.txt does not list\n",
                where.c_str(), name.c_str());
      ++convertErrors;
    }
  }
  // An #if or #elif the evaluator did not read to its end, or whose value it would guess (IfEval::unread: an operand
  // missing, a token it does not know, text after the expression, a macro whose body is no expression; a character
  // constant past '\x7f', a division by 0, a shift past 63): its branch would be a guess, which C's preprocessor does
  // not make, so it is an error, in C and C++ alike. (Not in a file this platform's build leaves out or does not
  // reach, as above.)
  if (configuration)
    for (size_t k = 0; k < inputs.size(); ++k)
      if (const Preprocessed* p = configuration->impl->find(inputs[k].path);
          p && reached[k] && !fileForOtherPlatform(relativeTo(inputs[k].path, rootKeys)))
        for (const auto& [at, line] : p->unread)
        {
          size_t offset = std::min<size_t>(at, inputs[k].text.size());
          long long lineNumber = 1 + std::count(inputs[k].text.begin(), inputs[k].text.begin() + offset, '\n');
          std::string shown; // (on one line: each run of spaces and line ends one space)
          for (char ch : line)
            if (!isspace((unsigned char)ch))
              shown += ch;
            else if (!shown.empty() && shown.back() != ' ')
              shown += ' ';
          fprintf(stderr,
                  "%s:%lld: error: the converter cannot evaluate `%s` as the compilers do (it reads integers, character "
                  "constants to '\\x7f', defined, __has_include(<header>), macros and C's operators, and no division by 0 or "
                  "shift past 63), so its branch would be a guess\n",
                  inputs[k].path.string().c_str(), lineNumber, shown.c_str());
          ++convertErrors;
        }
  // A program's #if that asks its build's compiler a feature test's query (`__has_cpp_attribute(likely)`, of a test its
  // system headers say the compiler defines) whose answer they do not list: the converter does not know the branch the
  // build takes, so it is an error, once a query, at its first #if (IfEval notes it where it is evaluated).
  if (configuration && !configuration->impl->cBuild && configuration->impl->cSystem && !configuration->impl->cSystem->featureTests.empty())
  {
    const SystemHeaders& system = *configuration->impl->cSystem;
    std::map<std::string, std::string> unanswered; // query -> where first
    for (size_t k = 0; k < inputs.size(); ++k)
      if (const Preprocessed* p = configuration->impl->find(inputs[k].path);
          p && !inputs[k].c && reached[k] && !fileForOtherPlatform(relativeTo(inputs[k].path, rootKeys)))
        for (size_t n = 0; n < p->noteNames.size() && n < p->notes.size(); ++n)
          for (const std::string& name : p->noteNames[n])
            if (size_t open = name.find('('); open != std::string::npos && system.featureTests.count(name.substr(0, open)) && !unanswered.count(name))
            {
              size_t at = std::min<size_t>(p->notes[n].first, inputs[k].text.size());
              unanswered[name] = inputs[k].path.string() + ":" + std::to_string(1 + std::count(inputs[k].text.begin(), inputs[k].text.begin() + at, '\n'));
            }
    for (const auto& [query, where] : unanswered)
    {
      fprintf(stderr,
              "%s: error: an #if asks %s, a feature test of the build's compiler whose answer its system headers (%s) do not "
              "list: the converter does not know which branch the build takes\n",
              where.c_str(), query.c_str(), system.file.c_str());
      ++convertErrors;
    }
  }
  // (`uses`: those of the lines of code that use a macro, the first of each macro's, once it is known what the places give
  // them, findGivenMacros)
  auto tellIncluderErrors = [&](size_t k, const Preprocessed& p, bool uses)
  {
    std::set<std::string> told;
    for (const Preprocessed::IncluderError& error : p.includerErrors)
    {
      if (error.macro.empty() == uses ||
          scopedLibraryOfHeader(scopedHeaders, std::filesystem::path(error.header).generic_string()))
        continue;
      if (uses && ((error.configured && !configuration->impl->macrosByPlace.count(error.macro)) ||
                   !told.insert(error.macro).second))
        continue;
      size_t offset = std::min<size_t>(error.at, inputs[k].text.size());
      long long lineNumber = 1 + std::count(inputs[k].text.begin(), inputs[k].text.begin() + offset, '\n');
      fprintf(stderr, "%s:%lld: error: %s\n", inputs[k].path.string().c_str(), lineNumber, error.message.c_str());
      ++convertErrors;
    }
  };
  // A C library's #include of a system header its C build does not find on the platform, or of one whose macros
  // depend on a macro the library defines otherwise before it than where they were made (Preprocessed::systemErrors:
  // its system-macros-PLATFORM.txt, SystemHeaders): the converter does not know what the build's header defines there.
  // (Not in a header this platform's build does not reach: curl's config-win32.h includes <ws2tcpip.h>, which Linux's
  // build does not find, and Linux's build includes no config-win32.h.)
  if (configuration)
    for (size_t k = 0; k < inputs.size(); ++k)
      if (const Preprocessed* p = configuration->impl->find(inputs[k].path);
          p && reached[k] && !fileForOtherPlatform(relativeTo(inputs[k].path, rootKeys)))
      {
        for (const auto& [at, message] : p->systemErrors)
        {
          size_t offset = std::min<size_t>(at, inputs[k].text.size());
          long long lineNumber = 1 + std::count(inputs[k].text.begin(), inputs[k].text.begin() + offset, '\n');
          fprintf(stderr, "%s:%lld: error: %s\n", inputs[k].path.string().c_str(), lineNumber, message.c_str());
          ++convertErrors;
        }
        // (a header C preprocesses otherwise at an #include than the converter did, so that it would convert it
        // otherwise; not a scoped library's, which its own conversion converts: imgui_draw.cpp's stb_rect_pack.h,
        // with its implementation there)
        tellIncluderErrors(k, *p, false);
      }
  // (C++: the headers preprocessed with their includers' macros, SourceConfiguration's headersAsIncluded)
  if (configuration && !configuration->impl->givenIncludersMacros.empty())
  {
    total.add("headers preprocessed with a macro as every #include of them has it", int(configuration->impl->givenIncludersMacros.size()));
    total.add("files preprocessed again for them, as they include them, directly or not", configuration->impl->filesPreprocessedAgain);
    total.add("passes of that preprocessing", configuration->impl->includerPasses);
  }
  // The names of macros that the conversion writes by name which are the program's own (OwnMacros.inl), in input k: the
  // configuration found those that its files define as macros; with those that they declare, and with overrides/own-
  // macros.txt's, a header's macros that the conversion is told of (`FILE: NAME NAME ...` per line, # starts a comment),
  // its own in it and in the files read after it. FILE is the input whose path ends with it (an entry whose FILE is no
  // input of this conversion is skipped, as in-place-includes.txt's are); a NAME the conversion does not write by name, or
  // that FILE does not #define, is an error.
  auto ownMacrosIn = [&](size_t k) { return configuration ? configuration->impl->ownMacrosOf(inputs[k].path) : nullptr; };
  auto ownMacroIn = [&](size_t k, const std::string& name)
  {
    const std::set<std::string>* own = ownMacrosIn(k);
    return own && own->count(name) != 0;
  };
  if (configuration)
    configuration->impl->findDeclaredNames(inputs, symbols);
  if (std::string list; configuration && !overridesDir.empty() && readFile(overridesDir / "own-macros.txt", list))
  {
    using NameAt = SourceConfiguration::Impl::NameAt;
    SourceConfiguration::Impl::NamesAt listed;
    std::string listPath = (overridesDir / "own-macros.txt").generic_string();
    auto lower = [](std::string s)
    {
      for (char& c : s)
        c = char(std::tolower((unsigned char)c));
      return s;
    };
    // (whether a line of the text is `#define NAME`, `# define NAME(`, ...)
    auto defines = [](std::string_view text, const std::string& name)
    {
      for (size_t at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1))
      {
        size_t end = at + name.size();
        if (end < text.size() && (isIdentChar(text[end]) || at == 0 || isIdentChar(text[at - 1])))
          continue;
        size_t k = at;
        while (k > 0 && (text[k - 1] == ' ' || text[k - 1] == '\t'))
          --k;
        if (k < 6 || text.compare(k - 6, 6, "define") != 0)
          continue;
        k -= 6;
        while (k > 0 && (text[k - 1] == ' ' || text[k - 1] == '\t'))
          --k;
        if (k == 0 || text[k - 1] != '#')
          continue;
        --k;
        while (k > 0 && (text[k - 1] == ' ' || text[k - 1] == '\t'))
          --k;
        if (k == 0 || text[k - 1] == '\n')
          return true;
      }
      return false;
    };
    int lineNumber = 0;
    for (size_t pos = 0; pos < list.size();)
    {
      size_t end = list.find('\n', pos);
      if (end == std::string::npos)
        end = list.size();
      std::string line = list.substr(pos, end - pos);
      pos = end + 1;
      ++lineNumber;
      size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
      if (a == std::string::npos || line[a] == '#')
        continue;
      line = line.substr(a, b - a + 1);
      size_t colon = line.find(": ");
      if (colon == std::string::npos || colon == 0 || line.find_first_not_of(" \t", colon + 1) == std::string::npos)
      {
        fprintf(stderr, "%s:%d: error: `%s` is not `FILE: NAME NAME ...`\n", listPath.c_str(), lineNumber, line.c_str());
        ++convertErrors;
        continue;
      }
      std::string file = line.substr(0, colon), suffix = lower("/" + file);
      size_t header = SIZE_MAX;
      for (const auto& [key, k] : inputByPath)
      {
        std::error_code ec;
        std::string path = lower("/" + std::filesystem::absolute(inputs[k].path, ec).lexically_normal().generic_string());
        if (path.size() >= suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0)
          header = k;
      }
      if (header == SIZE_MAX)
        continue;
      std::vector<std::string> names;
      for (size_t at = line.find_first_not_of(" \t", colon + 1); at != std::string::npos; at = line.find_first_not_of(" \t", at))
      {
        size_t nameEnd = std::min(line.find_first_of(" \t", at), line.size());
        names.push_back(line.substr(at, nameEnd - at));
        at = nameEnd;
      }
      for (const std::string& name : names)
        if (!writtenByName(name))
        {
          fprintf(stderr, "%s:%d: error: %s is no macro the conversion writes by name\n", listPath.c_str(), lineNumber, name.c_str());
          ++convertErrors;
        }
        else if (!defines(inputs[header].text, name))
        {
          fprintf(stderr, "%s:%d: error: %s does not #define %s\n", listPath.c_str(), lineNumber, file.c_str(), name.c_str());
          ++convertErrors;
        }
        else if (size_t i = configuration->impl->indexOf(inputs[header].path); i != SIZE_MAX)
          listed[i].push_back({UINT32_MAX - 1, name, NameAt::Is::Own}); // (at its end: not in the headers that it includes)
    }
    if (!listed.empty())
      configuration->impl->addOwnNames(listed);
  }
  // The macros that the program's files give each other by place (GivenMacros.inl).
  if (configuration)
  {
    const SourceConfiguration::Impl& impl = *configuration->impl;
    configuration->impl->findGivenMacros();
    for (size_t k = 0; k < inputs.size(); ++k)
      if (const Preprocessed* p = impl.find(inputs[k].path);
          p && reached[k] && !fileForOtherPlatform(relativeTo(inputs[k].path, rootKeys)))
        tellIncluderErrors(k, *p, true);
    // (a header that C++ reads with one text of a macro at one #include and with another at another; C's object-like ones are
    // told with the values that its includers give a header, below)
    for (const SourceConfiguration::Impl::ReadTwoWays& way : impl.macrosReadTwoWays)
    {
      using Reading = SourceConfiguration::Impl::ReadTwoWays::Reading;
      const std::string define = "#define " + way.name;
      auto functionLike = [&](const Reading& reading) { return reading.line.starts_with(define + "("); };
      if (auto input = inputByPath.find(pathKey(impl.paths[way.file])); input != inputByPath.end() && inputs[input->second].c &&
                                                              !functionLike(way.one) && !functionLike(way.other))
        continue;
      auto shown = [&](const Reading& reading)
      {
        if (reading.line.empty())
          return shownMacro(std::nullopt);
        return shownMacro(reading.line.substr(functionLike(reading) ? define.size() - way.name.size() : define.size() + 1));
      };
      auto where = [&](const Reading& reading)
      {
        const std::string unit = relativeTo(impl.paths[reading.unit], rootKeys);
        if (reading.includer == SIZE_MAX)
          return unit + " is compiled by itself";
        const std::string_view t = impl.texts[reading.includer];
        return relativeTo(impl.paths[reading.includer], rootKeys) + " includes " + impl.paths[way.file].filename().string() +
               " at line " + std::to_string(1 + std::count(t.begin(), t.begin() + reading.at, '\n')) +
               (reading.includer == reading.unit ? std::string() : ", which " + unit + " reads");
      };
      fprintf(stderr,
              "error: %s: its code uses %s, which is %s where %s and %s where %s: the converter converts a header once, with one "
              "text of it (in-place-includes.txt writes the header at each #include, as it is read there)\n",
              relativeTo(impl.paths[way.file], rootKeys).c_str(), way.name.c_str(), shown(way.one).c_str(),
              where(way.one).c_str(), shown(way.other).c_str(), where(way.other).c_str());
      ++convertErrors;
    }
  }
  // The macros of the `included` headers, each directory's together, and which directory each
  // header's file name belongs to.
  std::map<std::string, MacroMap> includedHeaderMacros;
  std::map<std::string, std::string> includedHeaderDirectory;
  for (const auto& [directory, paths] : includedHeaders)
  {
    includedHeaderMacros[directory] = readHeaderMacros(paths, nullptr, nullptr);
    eraseMacrosOfNothing(includedHeaderMacros[directory]);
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
  // And the names of the object-like ones that the files give two or more texts, in any of their #if branches: a header's
  // macro constant in a namespace goes before the namespace, as a constant of the program, where its name has one text
  // (macroNamesOfSeveralTexts).
  std::map<std::string, std::string> objectMacroTexts;
  std::set<std::string> macroNamesOfSeveralTexts, headerMacroNames;
  std::set<std::string, std::less<>> externMacros; // (those with a text that says `extern`, collectOwnConstants)
  std::map<size_t, std::vector<ObjectMacroLine>> objectMacroLines; // (by input)
  // (and what their texts declare that takes std::in_place_type_t itself, Variants::inPlaceClasses)
  std::set<std::string> macroInPlaceTakers;
  for (const auto& [key, k] : inputByPath)
  {
    std::string_view t = inputs[k].text;
    const std::string extension = inputs[k].path.extension().string();
    const bool headerFile = extension != ".cpp" && extension != ".cc" && extension != ".c";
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
      {
        functionMacroNames.insert(std::string(t.substr(n, e - n)));
        collectInPlaceTakersOfMacro(t.substr(e, logicalLineEnd(t, hash - 1, false) - e), macroInPlaceTakers);
      }
      else if (size_t line = t.find_last_not_of(" \t", hash - 2);
               e > n && (e == t.size() || !isIdentChar(t[e])) && (hash == 1 || line == std::string_view::npos || t[line] == '\n'))
      {
        // (a directive's, `#` first on its line, not a comment's `#define` in a sentence; its text: the rest of the line and
        // of the lines it continues on, without comments, its spaces one)
        std::string body;
        for (size_t i = e; i < t.size() && t[i] != '\n';)
          if (t[i] == '\\' && (t.compare(i + 1, 1, "\n") == 0 || t.compare(i + 1, 2, "\r\n") == 0))
          {
            i = t.find('\n', i) + 1;
            body += ' ';
          }
          else if (size_t literal = quotedEnd(t, i); literal != std::string::npos)
          {
            body.append(t, i, literal - i);
            i = literal;
          }
          else if (t.compare(i, 2, "/*") == 0)
          {
            size_t c = t.find("*/", i + 2);
            i = c == std::string_view::npos ? t.size() : c + 2;
            body += ' ';
          }
          else if (t.compare(i, 2, "//") == 0)
            break;
          else
            body += t[i] == '\t' || t[i] == '\r' ? ' ' : t[i], ++i;
        size_t a = body.find_first_not_of(' '), b = body.find_last_not_of(' ');
        std::string text = a == std::string::npos ? std::string() : collapsedSpaces(body.substr(a, b - a + 1));
        if (auto [it, added] = objectMacroTexts.emplace(std::string(t.substr(n, e - n)), text); !added && it->second != text)
          macroNamesOfSeveralTexts.insert(it->first);
        objectMacroLines[k].push_back({uint32_t(at), std::string(t.substr(n, e - n)), text});
        if (FileConverter::containsWord(text, "extern"))
          externMacros.insert(std::string(t.substr(n, e - n)));
        if (headerFile)
          headerMacroNames.insert(std::string(t.substr(n, e - n)));
      }
    }
  }
  // Those of the headers whose one text is a value of literals and of such macros' names (literalMacroConstants): constants
  // of the program.
  std::set<std::string> literalMacroConstants, macrosRead;
  std::function<bool(const std::string&)> literalMacro = [&](const std::string& name)
  {
    // (one read before is a constant or none; one that its own text names, by others' texts too, is none)
    if (!macrosRead.insert(name).second)
      return literalMacroConstants.count(name) != 0;
    auto macro = objectMacroTexts.find(name);
    if (macro == objectMacroTexts.end() || macro->second.empty() || macroNamesOfSeveralTexts.count(name) || !headerMacroNames.count(name) ||
        (configuration && configuration->impl->macrosByPlace.count(name)) ||
        !isValueOfLiterals(macro->second, literalMacro))
      return false;
    literalMacroConstants.insert(name);
    return true;
  };
  for (const auto& [name, macro] : objectMacroTexts)
    literalMacro(name);
  // The names of the values the converted files declare that may differ between an object-like macro's definition and a
  // use, or from one use to the next: a variable that is no constant, a local (each call's, a const one too), a data
  // member (each object's), a parameter, a binding, a template's constant parameter. A macro whose body names one is
  // written out at its uses (namesVaryingValue), not made a constant read once when the program starts. A constant is a
  // variable of a namespace's scope or a class's static one that is constexpr or const.
  std::set<std::string> varyingNames;
  // (and a macro that the program's files give more than one text by place, GivenMacros.inl)
  if (configuration)
    varyingNames = configuration->impl->macrosByPlace;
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
  // C++: by input, the object-like macros whose text names what only the code that uses them sees: written out there. And
  // those of the #if lines that name what no code has.
  std::vector<std::set<std::string>> namesOfOtherPlaces =
    macrosOfOtherPlaces(inputs, symbols, includedInputs, objectMacroLines, objectMacroTexts, macroNamesOfSeveralTexts, functionMacroNames, varyingNames);
  addMacrosOfConditions(inputs, symbols, objectMacroLines, functionMacroNames,
                        [&](size_t k, uint32_t at)
                        {
                          const Preprocessed* p = configuration ? configuration->impl->find(inputs[k].path) : nullptr;
                          return !p || p->configured.compare(at, 6, "define") == 0;
                        },
                        namesOfOtherPlaces);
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
  std::map<std::string, std::pair<size_t, size_t>, std::less<>> fmtMemberFormatFunctionNames;
  std::set<std::string, std::less<>> fmtFormatFunctionsOverloaded, otherFunctionNames;
  std::map<std::string, uint64_t, std::less<>> fmtRuntimeParameters; // (FileConverter::fmtRuntimeParameters)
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
          std::string own(symbols.name(f->name.last().symbol));
          if (f->parent && f->parent->kind == NodeKind::ClassDecl)
          {
            // (a member function's calls are found by its class; its name, for the calls the walk does not see)
            auto [named, first] = fmtMemberFormatFunctionNames.insert({own, {formatIndex, least}});
            if (!first && named->second != std::pair<size_t, size_t>(formatIndex, least))
              named->second.first = SIZE_MAX;
          }
          else if (auto [named, first] = fmtFormatFunctionNames.insert({own, qualified}); !first && named->second != qualified)
            named->second.clear();
        }
        else if (!f->name.empty() && f->name.last().symbol != UINT32_MAX && f->name.last().special == 0)
          otherFunctionNames.insert(global.qualifiedName(f));
        if (!f->name.empty() && f->name.last().symbol != UINT32_MAX && f->name.last().special == 0)
          if (uint64_t bits = FileConverter::fmtRuntimeParameterBits(f, symbols))
            if (auto [it, added] = fmtRuntimeParameters.insert({std::string(symbols.name(f->name.last().symbol)), bits}); !added)
              it->second &= bits;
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
  // (a format function of a qualified name that a function of another shape has: ErrorMessages' `add(std::string)`)
  for (const auto& [qualified, shape] : fmtFormatFunctions)
    if (otherFunctionNames.count(qualified))
      fmtFormatFunctionsOverloaded.insert(qualified);
  // (a parameter of {fmt}'s run-time format in every function of its name: the others of the name too, member functions'
  // and those that take none)
  auto narrowFmtRuntimeParameters = [&](auto& self, Span<Decl*> decls) -> void
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
        self(self, static_cast<NamespaceDecl*>(d)->decls);
      else if (d->kind == NodeKind::ClassDecl)
        self(self, static_cast<ClassDecl*>(d)->members);
      else if (d->kind == NodeKind::FunctionDecl)
      {
        auto* f = static_cast<FunctionDecl*>(d);
        if (!f->name.empty() && f->name.last().symbol != UINT32_MAX)
          if (auto found = fmtRuntimeParameters.find(symbols.name(f->name.last().symbol)); found != fmtRuntimeParameters.end())
            found->second &= FileConverter::fmtRuntimeParameterBits(f, symbols);
      }
  };
  if (!fmtRuntimeParameters.empty())
    for (const ConvertInput& input : inputs)
      if (input.parsed)
        narrowFmtRuntimeParameters(narrowFmtRuntimeParameters, input.parsed->decls);
  std::erase_if(fmtRuntimeParameters, [](const auto& entry) { return entry.second == 0; });
  // C: the functions the library's code calls of its system headers, as kpp's C import declares them, which the code
  // compiles against (system-macros-PLATFORM.txt's `declare` lines, parsed as C): by name, FileConverter's
  // cSystemDeclarations. And the library's own functions, and its variables of a function pointer type, by name, all the
  // declarations of each (FileConverter::cLibraryCallees): what a call written out from a macro's body calls (curl's
  // `#define memrchr(x,y,z) Curl_memrchr((x),(y),(z))`, its `#define malloc(size) Curl_cmalloc(size)`), and its typedefs
  // (FileConverter::cLibraryTypedefs): what a macro constant's expansion casts to (SDL_egl.h's `#define EGL_NO_CONTEXT
  // EGL_CAST(EGLContext,0)`, `((EGLContext) (0))`).
  // And the system headers' typedefs, enumerations, structs and unions that the library's code names, and those the
  // functions' declarations and they themselves name (`declare` lines too), by name, an enumeration's by its tag, a
  // struct's or union's by its tag as "struct TAG" (C has one namespace of their tags, apart from the typedefs'), and the
  // enumerators, by name: FileConverter's cSystemTypes and cSystemEnumerators (glibc's `typedef enum __rlimit_resource
  // __rlimit_resource_t`, X11's `typedef unsigned char CARD8`, PulseAudio's `struct pa_sample_spec { pa_sample_format_t
  // format; ... }`). A name that is a typedef's and another's enumeration tag is none of them (C keeps the two apart, the
  // lookup by name cannot), but the typedef of an enumeration of its own name, `typedef enum X X`, the tag's.
  std::map<std::string, FunctionDecl*> cSystemDeclarations;
  std::map<std::string, Decl*> cSystemTypes;
  std::map<std::string, EnumDecl*> cSystemEnumerators;
  std::map<std::string, std::vector<Decl*>> cLibraryCallees, cLibraryTypedefs;
  std::string cSystemDeclarationText;
  LexResult cSystemDeclarationTokens;
  ParsedFile cSystemDeclarationFile;
  if (configuration && configuration->impl->systemHeaders() && !configuration->impl->cSystem->declarations.empty())
  {
    const SystemHeaders& system = *configuration->impl->cSystem;
    for (const std::string& declaration : system.declarations)
      cSystemDeclarationText += declaration + "\n";
    cSystemDeclarationTokens = lex(cSystemDeclarationText, symbols);
    cSystemDeclarationFile.path = system.file;
    parseFile(cSystemDeclarationTokens.tokens, cSystemDeclarationText, symbols, cSystemDeclarationFile, Dialect::C);
    for (const Diagnostic& d : cSystemDeclarationFile.diagnostics)
    {
      uint32_t at = d.token < cSystemDeclarationTokens.tokens.size() ? cSystemDeclarationTokens.tokens[d.token].offset : 0;
      size_t line = std::count(cSystemDeclarationText.begin(), cSystemDeclarationText.begin() + at, '\n');
      fprintf(stderr, "error: %s: its declaration `%s` does not parse: %s\n", system.file.c_str(),
              line < system.declarations.size() ? system.declarations[line].c_str() : "", d.message);
      ++convertErrors;
    }
    // (each line declares a function, a typedef, an enumeration, a struct or a union of a name no other line declares)
    std::vector<bool> declaring(system.declarations.size());
    std::set<std::string> twice, typedefs, tags, enumeratorsTwice;
    auto lineOf = [&](const Decl* d)
    {
      uint32_t at = d->token < cSystemDeclarationTokens.tokens.size() ? cSystemDeclarationTokens.tokens[d->token].offset : 0;
      return size_t(std::count(cSystemDeclarationText.begin(), cSystemDeclarationText.begin() + at, '\n'));
    };
    auto declare = [&](auto& names, const std::string& name, auto* d)
    {
      if (!names.emplace(name, d).second)
        twice.insert(name);
      if (size_t line = lineOf(d); line < declaring.size())
        declaring[line] = true;
    };
    for (Decl* d : cSystemDeclarationFile.decls)
    {
      auto* f = d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
      auto* e = d->kind == NodeKind::EnumDecl ? static_cast<EnumDecl*>(d) : nullptr;
      auto* t = d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef) ? static_cast<VariableDecl*>(d) : nullptr;
      auto* c = d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d) : nullptr;
      const QualifiedName* name = f ? &f->name : e ? &e->name : t ? &t->name : c ? &c->name : nullptr;
      if (!name || name->parts.size() != 1 || name->last().symbol == UINT32_MAX || (f && !f->returnType))
        continue;
      std::string spelled(symbols.name(name->last().symbol));
      if (f)
        declare(cSystemDeclarations, spelled, f);
      else if (e)
      {
        tags.insert(spelled);
        declare(cSystemTypes, spelled, static_cast<Decl*>(e));
        for (Decl* enumerator : e->enumerators)
          if (enumerator->kind == NodeKind::EnumeratorDecl)
          {
            std::string named(symbols.name(static_cast<EnumeratorDecl*>(enumerator)->name));
            if (!cSystemEnumerators.emplace(named, e).second)
              enumeratorsTwice.insert(named);
          }
      }
      else if (c)
      {
        // (`struct X { ... }` by its tag, the structs it defines among its members too, whose tags C has at file scope;
        // `typedef struct { ... } N`, which the parse names N, by N, as a typedef)
        size_t line = lineOf(c);
        if (line < system.declarations.size() && system.declarations[line].rfind("typedef ", 0) == 0)
        {
          typedefs.insert(spelled);
          declare(cSystemTypes, spelled, static_cast<Decl*>(c));
          continue;
        }
        auto declareTags = [&](auto& self, ClassDecl* tagged) -> void
        {
          if (!tagged->name.empty() && tagged->name.parts.size() == 1 && tagged->name.last().symbol != UINT32_MAX)
            declare(cSystemTypes, "struct " + std::string(symbols.name(tagged->name.last().symbol)), static_cast<Decl*>(tagged));
          for (Decl* member : tagged->members)
            if (member->kind == NodeKind::ClassDecl)
              self(self, static_cast<ClassDecl*>(member));
        };
        declareTags(declareTags, c);
      }
      else
      {
        auto* named = t->type && t->type->kind == NodeKind::NamedType ? static_cast<NamedType*>(t->type) : nullptr;
        bool ofItsTag =
          named && !named->elaborated && named->name.parts.size() == 1 && named->name.last().symbol == name->last().symbol;
        if (ofItsTag) // (`typedef enum X X`: the enumeration's)
        {
          if (size_t line = lineOf(t); line < declaring.size())
            declaring[line] = true;
          continue;
        }
        typedefs.insert(spelled);
        declare(cSystemTypes, spelled, static_cast<Decl*>(t));
      }
    }
    for (const std::string& name : twice)
    {
      if (typedefs.count(name) && tags.count(name))
      {
        cSystemTypes.erase(name); // (a typedef's name and another's tag)
        continue;
      }
      fprintf(stderr, "error: %s: two of its declare lines declare %s\n", system.file.c_str(), name.c_str());
      ++convertErrors;
    }
    for (const std::string& name : enumeratorsTwice) // (an enumerator of two enumerations: of neither)
      cSystemEnumerators.erase(name);
    for (size_t line = 0; line < declaring.size() && cSystemDeclarationFile.diagnostics.empty(); ++line)
      if (!declaring[line])
      {
        fprintf(stderr, "error: %s: its declaration `%s` declares no function or type of a name of its own\n",
                system.file.c_str(), system.declarations[line].c_str());
        ++convertErrors;
      }
  }
  for (const ConvertInput& in : inputs)
    if (in.c && in.parsed)
      for (Decl* d : in.parsed->decls)
      {
        const QualifiedName* name = d->kind == NodeKind::FunctionDecl   ? &static_cast<FunctionDecl*>(d)->name
                                    : d->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(d)->name
                                                                        : nullptr;
        if (name && !name->empty() && name->last().symbol != UINT32_MAX)
        {
          bool typedefDecl = d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef);
          (typedefDecl ? cLibraryTypedefs : cLibraryCallees)[std::string(symbols.name(name->last().symbol))].push_back(d);
        }
      }
  // C: the typedefs, variables and functions that the library's function-like macros declare at file scope where its
  // texts use them, which the parse reads as macros' uses (cFileScopeMacroDeclarations: SDL_x11dyn.h's SDL_X11_SYM,
  // `typedef rc(*SDL_DYNX11FN_##fn) params; extern SDL_DYNX11FN_##fn X11_##fn;`), each expansion parsed as C on its own:
  // by name, FileConverter's cMacroDeclarations, which a call of X11_XrmGetResource converts its arguments by. A name
  // that two expansions declare otherwise is none of them, and an expansion that does not parse declares nothing.
  std::map<std::string, Decl*> cMacroDeclarations;
  std::deque<std::string> cMacroDeclarationTexts;
  std::deque<LexResult> cMacroDeclarationTokens;
  std::deque<ParsedFile> cMacroDeclarationFiles;
  if (configuration)
  {
    std::vector<const std::string*> texts;
    std::vector<std::map<std::string, std::string>> wordsOf;
    for (const ConvertInput& in : inputs)
      if (const Preprocessed* decided = in.c ? configuration->impl->find(in.path) : nullptr)
      {
        texts.push_back(&decided->configured);
        wordsOf.push_back(configuration->impl->systemTypesOf(configuration->impl->indexOf(in.path)));
      }
    std::map<std::string, std::string> declaredBy; // (the expansion that declares each name)
    std::set<std::string> otherwise;
    const std::set<std::string>& emptyMacros = configuration->impl->cMacros.empty;
    for (const std::vector<std::string>& expansions : cFileScopeMacroDeclarations(texts, wordsOf, emptyMacros))
      for (const std::string& expansion : expansions)
      {
        const std::string& text = cMacroDeclarationTexts.emplace_back(expansion);
        LexResult& tokens = cMacroDeclarationTokens.emplace_back(lex(text, symbols));
        cKeywordsAsNames(tokens.tokens, text, symbols);
        ParsedFile& file = cMacroDeclarationFiles.emplace_back();
        parseFile(tokens.tokens, text, symbols, file, Dialect::C);
        if (!file.diagnostics.empty() || tokens.errorCount)
        {
          total.add("C declarations of macros' expansions at file scope that do not parse (not read)");
          continue;
        }
        for (Decl* d : file.decls)
        {
          const QualifiedName* name = d->kind == NodeKind::FunctionDecl   ? &static_cast<FunctionDecl*>(d)->name
                                      : d->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(d)->name
                                                                          : nullptr;
          if (!name || name->parts.size() != 1 || name->last().symbol == UINT32_MAX)
            continue;
          std::string spelled(symbols.name(name->last().symbol));
          if (auto [at, added] = declaredBy.emplace(spelled, expansion); added)
            cMacroDeclarations[spelled] = d;
          else if (at->second != expansion)
            otherwise.insert(spelled);
        }
      }
    for (const std::string& name : otherwise)
      cMacroDeclarations.erase(name);
    if (!cMacroDeclarations.empty())
      total.add("C declarations of macros' expansions at file scope read", int(cMacroDeclarations.size()));
  }
  // The functions the converted files define at a named namespace's scope with external linkage, by their qualified name
  // (FileConverter::definedFunctions): a declaration of one through its function type's alias, in any file, is its forward
  // declaration (FileConverter::functionDeclaredByType; OpenTTD's airport_cmd.h, `CommandCallback CcBuildAirport;`). The C
  // files' too (OpenSSL's provider_core.c, `OSSL_FUNC_BIO_new_file_fn ossl_core_bio_new_file;`, ossl_core_bio.c's).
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
    if (input.parsed)
      collectDefinedFunctions(collectDefinedFunctions, input.parsed->decls);
  // The functions the converted C++ files declare at a namespace's scope (templates too), by their qualified name
  // (FileConverter::namespaceFunctions): a bare call of a name a namespace around it declares is the program's
  // function, as C++ looks it up, not the library's of that name (OpenTTD's `template <typename T> constexpr T abs(const
  // T a)`, which `abs(money)` calls).
  std::set<std::string> namespaceFunctions;
  std::map<std::string, std::vector<const FunctionDecl*>> namespaceFunctionDecls; // (their declarations)
  std::map<std::string, std::vector<const FunctionDecl*>> namespaceOperators; // (FileConverter::namespaceOperators)
  // The files that declare each function of the global namespace's, by name (FileConverter::globalFunctionFiles): what a
  // translation unit declares, as namespaceNameFiles is a named namespace's.
  std::unordered_map<std::string, std::vector<uint32_t>> globalFunctionFiles;
  std::set<std::string> inlineNamespaces; // (ScopeNames keys: FileConverter::inlineNamespaces)
  std::set<const Decl*> outOfTheirBlocks; // (those defined out of their namespace's block, `int lib::f() {...}`)
  auto collectNamespaceFunctions = [&](auto& self, Span<Decl*> decls, const std::string& prefix, const Decl* around, uint32_t file) -> void
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        if (n->isInline && !name.empty())
          inlineNamespaces.insert(prefix + name + "::");
        self(self, n->decls, name.empty() ? prefix : prefix + name + "::", n, file); // (an anonymous namespace's are its namespace's)
      }
      else if (auto* f = static_cast<FunctionDecl*>(d); d->kind == NodeKind::FunctionDecl && !f->name.empty() &&
                                                          f->name.last().symbol != UINT32_MAX && f->name.last().special == 0)
      {
        std::string scope = prefix;
        if (definedOutOfItsBlock(f, around))
        {
          outOfTheirBlocks.insert(f);
          scope.clear();
          for (const std::string& space : namespaceNamesAround(f, symbols))
            scope += space.empty() ? space : space + "::";
        }
        std::string name = scope + nameText(f->name, symbols);
        namespaceFunctions.insert(name);
        namespaceFunctionDecls[name].push_back(f);
        if (scope.empty() && f->name.parts.size() == 1)
          if (std::vector<uint32_t>& files = globalFunctionFiles[name]; files.empty() || files.back() != file)
            files.push_back(file);
      }
      else if (d->kind == NodeKind::FunctionDecl && f->name.parts.size() == 1 && f->name.last().special == 2 && !definedOutOfItsBlock(f, around))
        namespaceOperators[prefix].push_back(f);
  };
  for (const ConvertInput& input : inputs)
    if (input.parsed && !input.c)
      collectNamespaceFunctions(collectNamespaceFunctions, input.parsed->decls, "", nullptr, uint32_t(&input - inputs.data()));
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
              f->name.last().special != 0 || outOfTheirBlocks.count(f))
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
  // C++: a source file's own names, its `static` functions and variables, its using-declarations and what its anonymous
  // namespaces declare, at the global namespace's scope and in named namespaces' blocks, that a header only it includes names
  // (FileConverter::headerSharedNames). C++ compiles the header's text in the file; in kpp the header is a file of its
  // own, from which the file's private names are hidden (design.md 15). So they stay global, as the header's own
  // statics do, where no other input spells them: no other file's lookup can find them then, or overload them with its
  // own. (OpenTTD's table/settings.h, the settings table that settings_table.cpp alone includes, declares and names its
  // callbacks, `static void TownFoundingChanged(int32_t new_value);`; table/newgrf_debug_data.h calls
  // newgrf_debug_gui.cpp's GetInspectWindowNumber.) A name another input spells stays private, and the header's use of
  // it an error; but one of a using-declaration in a named namespace's block is the program's then too, a name of that
  // namespace: its header is most often included in the block, after it.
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
    std::set<std::string, std::less<>> usingNames;                    // (those of using-declarations)
    std::set<std::string, std::less<>> namespaceUsingNames;           // (and of those in named namespaces' blocks)
    for (const auto& [k, headers] : ownHeaders)
    {
      std::set<std::string> own;
      auto add = [&](uint32_t symbol)
      {
        if (symbol != UINT32_MAX)
          own.insert(std::string(symbols.name(symbol)));
      };
      auto addUsing = [&](Decl* u, bool named)
      {
        const QualifiedName& name = static_cast<UsingNameDecl*>(u)->name;
        if (static_cast<UsingNameDecl*>(u)->isEnum || name.parts.empty() || name.last().special != 0 || name.last().symbol == UINT32_MAX)
          return;
        add(name.last().symbol); // (a using-declaration's name: the file's, convertDecls)
        usingNames.insert(std::string(symbols.name(name.last().symbol)));
        if (named)
          namespaceUsingNames.insert(std::string(symbols.name(name.last().symbol)));
      };
      // (at the global namespace's scope and in named namespaces' blocks, whose statics, using-declarations and unnamed
      // namespaces' names are private too, convertDecls)
      // (everything a named namespace in an unnamed one declares is the file's own as well)
      auto collectInUnnamed = [&](auto& self, Span<Decl*> decls) -> void
      {
        for (Decl* inner : decls)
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
          else if (inner->kind == NodeKind::UsingNameDecl)
            addUsing(inner, false);
          else if (inner->kind == NodeKind::NamespaceDecl)
            self(self, static_cast<NamespaceDecl*>(inner)->decls);
      };
      auto collectOwn = [&](auto& self, Span<Decl*> decls, bool named) -> void
      {
        for (Decl* d : decls)
        {
          if ((d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::VariableDecl) && (d->flags & DF_Static))
          {
            const QualifiedName& name =
              d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d)->name : static_cast<VariableDecl*>(d)->name;
            if (name.parts.size() == 1)
              add(name.last().symbol);
          }
          if (d->kind == NodeKind::UsingNameDecl)
            addUsing(d, named);
          auto* n = static_cast<NamespaceDecl*>(d);
          if (d->kind == NodeKind::NamespaceDecl && !n->isInline && (n->name != UINT32_MAX || !n->nested.empty()))
            self(self, n->decls, true);
          if (d->kind != NodeKind::NamespaceDecl || n->name != UINT32_MAX || !n->nested.empty() || n->isInline)
            continue;
          collectInUnnamed(collectInUnnamed, n->decls);
        }
      };
      collectOwn(collectOwn, inputs[k].parsed->decls, false);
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
      // (A header that declares a using-declaration's name in a named namespace, the one it names, does not name the
      // file's: the header of `namespace tracking { struct Marker ... }` beside `using tracking::Marker;`. Another file
      // that does still spells it.)
      auto namespaceDeclares = [&](size_t k, std::string_view name)
      {
        auto last = [](const QualifiedName& q) { return q.parts.empty() ? UINT32_MAX : q.last().symbol; };
        auto in = [&](auto& self, Span<Decl*> decls, bool named) -> bool
        {
          for (Decl* d : decls)
          {
            uint32_t symbol = UINT32_MAX;
            switch (d->kind)
            {
              case NodeKind::NamespaceDecl:
              {
                auto* n = static_cast<NamespaceDecl*>(d);
                if (self(self, n->decls, named || n->name != UINT32_MAX || !n->nested.empty()))
                  return true;
                continue;
              }
              case NodeKind::FunctionDecl: symbol = last(static_cast<FunctionDecl*>(d)->name); break;
              case NodeKind::VariableDecl: symbol = last(static_cast<VariableDecl*>(d)->name); break;
              case NodeKind::ClassDecl: symbol = last(static_cast<ClassDecl*>(d)->name); break;
              case NodeKind::EnumDecl: symbol = last(static_cast<EnumDecl*>(d)->name); break;
              case NodeKind::UsingAliasDecl: symbol = static_cast<UsingAliasDecl*>(d)->name; break;
              default: continue;
            }
            if (named && symbol != UINT32_MAX && symbols.name(symbol) == name)
              return true;
          }
          return false;
        };
        return inputs[k].parsed && in(in, inputs[k].parsed->decls, false);
      };
      for (const auto& [name, files] : owners)
      {
        if (files.size() != 1)
          continue;
        const std::set<size_t>& headers = ownHeaders[files[0]];
        bool inHeader = false, elsewhere = false;
        for (size_t k : spelledBy[name])
          if (headers.count(k))
            inHeader = inHeader || !(usingNames.count(name) && namespaceDeclares(k, name));
          else if (k != files[0])
            elsewhere = true;
        if (inHeader && (!elsewhere || namespaceUsingNames.count(name)))
          headerSharedNames[&inputs[files[0]]].insert(name);
      }
    }
  }
  // C++: a source file's class or enumeration at a namespace's scope that another source file defines too, of the same
  // name in the same namespace (an inline namespace's names its enclosing one's), and that no header declares: C++ keeps
  // each in its translation unit, two classes (or a violation of the one-definition rule), kpp's top level holds both in
  // one scope, where each file's use of the name is ambiguous. Each is its file's own, written private
  // (FileConverter::ownTypes), as an anonymous namespace's is: its file's name hides any other of its spelling there
  // (design.md 15). (Blender's sculpt brushes: multiplane_scrape.cc's `struct LocalData` in namespace
  // blender::ed::sculpt_paint::brushes beside 24 other brushes' own, each in an inline namespace of its file,
  // `inline namespace topology_slide_cc { struct LocalData { ... }; }`: 134 errors of kpp's check of its conversion.)
  // A class a header declares stays the program's: a source file's definition of it can be the header's.
  // So is an enumeration of a source file, one without a name too, that no header declares and whose enumerators, names of
  // the scope around it ([dcl.enum] 10), have a name another file declares there: Unreal's CQTestConvertTests.cpp has `enum
  // UnscopedEnumNoOperator { One = 1, Two = 2 };`, PropertyPathHelpersTest.h `enum EPropertyPathTestEnum : int { One, Two,
  // Three, Four };`, whose uses took the other's One, 50 errors.
  std::set<const Decl*> ownTypes;
  {
    auto isSource = [&](const ConvertInput& in)
    {
      std::string ext = in.path.extension().string();
      return !in.c && in.parsed && !in.parsed->isImported && (ext == ".cpp" || ext == ".cc" || ext == ".cxx");
    };
    // "a::b::Name" -> its source files' definitions
    std::map<std::string, std::vector<std::pair<const Decl*, const ConvertInput*>>> defined;
    std::set<std::string> declaredInHeaders;
    // (its enumerators' names there, and the files that declare each name of a scope)
    struct OwnEnumeration { const Decl* decl; const ConvertInput* in; std::string qualified; std::vector<std::string> enumerators; };
    std::vector<OwnEnumeration> enumerations;
    std::map<std::string, std::set<const ConvertInput*>> declaring;
    auto collect = [&](auto& self, Span<Decl*> decls, const std::string& key, const ConvertInput& in, bool source) -> void
    {
      for (Decl* d : decls)
      {
        const QualifiedName* name = nullptr;
        bool definition = false;
        switch (d->kind)
        {
          case NodeKind::NamespaceDecl:
          {
            auto* n = static_cast<NamespaceDecl*>(d);
            if (n->name == UINT32_MAX && n->nested.empty())
            {
              if (!source) // (an anonymous namespace's in a source file: private already)
                self(self, n->decls, key, in, source);
              continue;
            }
            std::string inner = !n->nested.empty() ? nameText(n->nested, symbols) : std::string(symbols.name(n->name));
            self(self, n->decls, n->isInline ? key : key + inner + "::", in, source);
            continue;
          }
          case NodeKind::ClassDecl:
            name = &static_cast<ClassDecl*>(d)->name;
            definition = static_cast<ClassDecl*>(d)->isDefinition;
            break;
          case NodeKind::EnumDecl:
            name = &static_cast<EnumDecl*>(d)->name;
            definition = static_cast<EnumDecl*>(d)->isDefinition;
            if (auto* e = static_cast<EnumDecl*>(d); definition && !e->isClass && !(d->flags & DF_ExternC))
            {
              std::vector<std::string> names;
              for (Decl* v : e->enumerators)
                if (uint32_t symbol = static_cast<EnumeratorDecl*>(v)->name; symbol != UINT32_MAX)
                {
                  names.push_back(key + std::string(symbols.name(symbol)));
                  declaring[names.back()].insert(&in);
                }
              if (source)
                enumerations.push_back({d, &in, name->parts.size() == 1 && name->last().symbol != UINT32_MAX ? key + std::string(symbols.name(name->last().symbol)) : "", names});
            }
            break;
          // (a static's and a definition's of a class's member are no names another file sees there)
          case NodeKind::FunctionDecl:
          case NodeKind::VariableDecl:
          {
            const QualifiedName& own = d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d)->name : static_cast<VariableDecl*>(d)->name;
            if (own.parts.size() == 1 && own.last().symbol != UINT32_MAX && !(d->flags & DF_Static))
              declaring[key + std::string(symbols.name(own.last().symbol))].insert(&in);
            continue;
          }
          case NodeKind::UsingAliasDecl:
            if (uint32_t symbol = static_cast<UsingAliasDecl*>(d)->name; symbol != UINT32_MAX)
              declaring[key + std::string(symbols.name(symbol))].insert(&in);
            continue;
          default: continue;
        }
        if (name->parts.size() != 1 || name->last().symbol == UINT32_MAX || name->last().hasTemplateArgs || (d->flags & DF_ExternC))
          continue;
        std::string qualified = key + std::string(symbols.name(name->last().symbol));
        declaring[qualified].insert(&in);
        if (!source)
          declaredInHeaders.insert(qualified);
        else if (definition)
          defined[qualified].push_back({d, &in});
      }
    };
    for (const ConvertInput& in : inputs)
      if (!in.c && in.parsed && !in.parsed->isImported)
        collect(collect, in.parsed->decls, "", in, isSource(in));
    for (const auto& [qualified, definitions] : defined)
    {
      if (declaredInHeaders.count(qualified))
        continue;
      std::set<const ConvertInput*> files;
      for (const auto& [d, in] : definitions)
        files.insert(in);
      if (files.size() > 1)
        for (const auto& [d, in] : definitions)
          ownTypes.insert(d);
    }
    for (const OwnEnumeration& e : enumerations)
      if (!declaredInHeaders.count(e.qualified) && std::any_of(e.enumerators.begin(), e.enumerators.end(), [&](const std::string& name)
          { const auto& files = declaring[name]; return files.size() > 1; }))
        ownTypes.insert(e.decl);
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
  // C: the enumerators of an unnamed enumeration defined in a struct or a union with a name, at file scope or inside
  // one there, by that class's name (a typedef's for an unnamed one, which takes it): C declares them in the scope
  // around the outermost class, the file's, kpp in the class's, so a use outside the class is written qualified by it
  // (cQualifyStructEnumerators). curl's urldata.h has `enum { TRNSPRT_TCP = 3, ... } transport;` in struct connectdata
  // (`connectdata::TRNSPRT_TCP`), its ftplistparser.c `typedef struct { enum { PL_UNIX_TOTALSIZE_INIT = 0, ... }
  // total_dirsize; ... } pl_unix_substate;`. Another enumeration in a class, one with a tag or one in an unnamed class
  // (SDL3's evdev code has `struct { enum { EVDEV_TOUCH_SLOTDELTA_NONE = 0, ... } delta; ... } *slots;` in one), is
  // written at file scope (FileConverter's cNestedFileScope), as a class with a tag in one, whose own are its.
  std::map<std::string, std::string> cStructEnumerators;
  for (const ConvertInput& in : inputs)
  {
    if (!in.c || !in.parsed)
      continue;
    auto collect = [&](auto& self, const ClassDecl* c) -> void
    {
      bool named = FileConverter::cHasTag(c->name, symbols);
      for (Decl* m : c->members)
        if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->isDefinition)
          self(self, static_cast<ClassDecl*>(m));
        else if (named && m->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(m)->isClass &&
                 !FileConverter::cHasTag(FileConverter::cTagOf(m), symbols))
          for (Decl* e : static_cast<EnumDecl*>(m)->enumerators)
            cStructEnumerators.emplace(std::string(symbols.name(static_cast<EnumeratorDecl*>(e)->name)),
                                       nameText(c->name, symbols));
    };
    for (Decl* d : in.parsed->decls)
      if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isDefinition)
        collect(collect, static_cast<ClassDecl*>(d));
  }
  // C: the values of the library's enumerators that its literals give, written or counted on from the one before
  // (SDL_shaders_gpu.h's `VERT_SHADER_INVALID = -1, VERT_SHADER_LINEPOINT, ...`), by name, for an array designator's
  // index (cArrayDesignators). One the conversion does not evaluate has none, nor have those counted on from it or from
  // a macro's enumerators. A value may name an enumerator of its own enumeration before it (`LAST = BLUE`), which no
  // macro can be (C would paste the macro over the enumerator's declaration too). A name has none where two enumerations
  // give it two values, or where an enumeration in a function gives it (C scopes that one to its block).
  std::map<std::string, int64_t> cEnumeratorValues;
  {
    std::set<std::string> twice;
    std::set<const Node*> fileScope; // (the enumerations collected)
    for (const ConvertInput& in : inputs)
    {
      if (!in.c || !in.parsed || !in.tokens)
        continue;
      std::function<void(Span<Decl*>)> collect = [&](Span<Decl*> decls)
      {
        for (Decl* d : decls)
          if (d->kind == NodeKind::EnumDecl)
          {
            fileScope.insert(d);
            std::map<std::string, int64_t> own;
            std::optional<int64_t> next = 0;
            for (Decl* e : static_cast<EnumDecl*>(d)->enumerators)
            {
              if (e->kind != NodeKind::EnumeratorDecl) // (enumerators a macro writes, curl.h's CURLOPT(...): of no value known)
              {
                next.reset();
                continue;
              }
              auto* enumerator = static_cast<EnumeratorDecl*>(e);
              if (enumerator->value)
                next = cIntegerConstant(enumerator->value, *in.tokens, in.text, own);
              if (!next)
                continue;
              std::string name(symbols.name(enumerator->name));
              own.emplace(name, *next);
              if (!twice.count(name))
                if (auto [at, added] = cEnumeratorValues.emplace(name, *next); !added && at->second != *next)
                {
                  cEnumeratorValues.erase(at);
                  twice.insert(name);
                }
              ++*next;
            }
          }
          else if (d->kind == NodeKind::ClassDecl)
            collect(static_cast<ClassDecl*>(d)->members);
      };
      collect(in.parsed->decls);
    }
    for (const ConvertInput& in : inputs)
      if (in.c && in.parsed)
        forEachNode(in.parsed->decls, [&](Node* n)
        {
          if (n->kind == NodeKind::EnumDecl && !fileScope.count(n))
            for (Decl* e : static_cast<EnumDecl*>(n)->enumerators)
              if (e->kind == NodeKind::EnumeratorDecl)
                cEnumeratorValues.erase(std::string(symbols.name(static_cast<EnumeratorDecl*>(e)->name)));
        });
  }
  // C: the struct, union and enum tags that a variable or a function of the library also names at file scope (curl's
  // vtls.h, `struct Curl_ssl { ... };` and `extern const struct Curl_ssl *Curl_ssl;`): C keeps tags apart from other
  // names, kpp has one name for both, so the tag is written with its keyword after it, `struct Curl_ssl_struct`
  // (cRenameTags). (A typedef of the name names the tag's type, as kpp's two names of one type do: no clash.) The tags
  // defined in a struct that C declares at file scope (cNestedFileScope) are file scope ones.
  std::set<std::string> cRenamedTags;
  {
    std::set<std::string> tags, others;
    for (const ConvertInput& in : inputs)
      if (in.c && in.parsed)
        for (Decl* d : in.parsed->decls)
        {
          if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isDefinition)
          {
            std::vector<Decl*> nested;
            FileConverter::cNestedFileScope(static_cast<ClassDecl*>(d), symbols, nested);
            for (Decl* n : nested)
              if (FileConverter::cHasTag(FileConverter::cTagOf(n), symbols))
                tags.insert(nameText(FileConverter::cTagOf(n), symbols));
          }
          if ((d->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(d)->name.empty()) ||
              (d->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(d)->name.empty()))
            tags.insert(nameText(d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d)->name : static_cast<EnumDecl*>(d)->name, symbols));
          else if (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef) && !static_cast<VariableDecl*>(d)->name.empty())
            others.insert(nameText(static_cast<VariableDecl*>(d)->name, symbols));
          else if (d->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(d)->name.empty())
            others.insert(nameText(static_cast<FunctionDecl*>(d)->name, symbols));
        }
    std::set_intersection(tags.begin(), tags.end(), others.begin(), others.end(), std::inserter(cRenamedTags, cRenamedTags.end()));
  }
  std::map<std::string, std::set<size_t>> cInterfaceNames; // the functions the C interface headers declare: their parameter counts
  // (and a header-only library's: the declarations of a C header given alone, which holds its
  // implementation, stb_image.hpp's and fontstash.h's, which the game imports as C)
  // (A header that a .c file of the library includes, through other headers too, is part of that file's text, not a
  // header given alone, wherever the list of the library's files names it: SDL3's names each of its files, headers too.)
  std::set<size_t> givenCHeaders;
  {
    std::set<size_t> includedByC;
    std::vector<size_t> work;
    for (size_t k = 0; k < inputs.size(); ++k)
      if (inputs[k].c && inputs[k].path.extension() == ".c")
        work.push_back(k);
    while (!work.empty())
    {
      size_t k = work.back();
      work.pop_back();
      for (size_t header : includedInputs[k])
        if (includedByC.insert(header).second)
          work.push_back(header);
    }
    for (const auto& root : roots)
      if (auto given = inputByPath.find(pathKey(root)); given != inputByPath.end() && inputs[given->second].c &&
                                                       inputs[given->second].path.extension() != ".c" &&
                                                       !includedByC.count(given->second))
        givenCHeaders.insert(given->second);
  }
  // C: what each .c file keeps to itself, written `private` (design.md 15): its statics (C's
  // file-level static: cover.c's and fastcover.c's g_displayLevel), the types it defines that no
  // header of the library declares (trio's math.c ieee_double_shape_type, beside Lua's
  // lmathlib.c's), its anonymous enums ("" in the set), and the functions whose declarations name
  // such a type. A C header given alone (a header-only library's implementation, stb_truetype.h):
  // its statics (its fallback packer's stbrp_init_target); its types may be its C interface's.
  std::map<const ConvertInput*, std::set<std::string>> cPrivate;
  // And the statics of a .c file that a header it includes names (vorbisenc.c's _map_nominal, which its
  // modes/residue_44.h's tables point to): in C the header is part of the .c file's text; in kpp it is a
  // file of its own, which a private name would not reach. They are the program's.
  std::map<const ConvertInput*, std::set<std::string>> cSharedStatics;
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
    // the names of the data members and parameters declarations declare, in classes and functions at any depth
    auto declaredMembers = [&](auto& self, Span<Decl*> decls, std::set<std::string>& out) -> void
    {
      for (Decl* d : decls)
        if (d->kind == NodeKind::ClassDecl)
        {
          for (Decl* m : static_cast<ClassDecl*>(d)->members)
            if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)))
            {
              if (std::string name = declName(m); !name.empty())
                out.insert(name);
            }
            else if (m->kind == NodeKind::ClassDecl)
              self(self, Span<Decl*>{&m, 1}, out);
        }
        else if (d->kind == NodeKind::FunctionDecl)
          for (Decl* p : static_cast<FunctionDecl*>(d)->params)
            if (p->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(p)->name != UINT32_MAX)
              out.insert(std::string(symbols.name(static_cast<ParamDecl*>(p)->name)));
    };
    for (size_t i = 0; i < inputs.size(); ++i)
    {
      const ConvertInput& in = inputs[i];
      bool given = givenCHeaders.count(i) > 0;
      if (!in.c || !in.parsed || (in.path.extension() != ".c" && !given))
        continue;
      std::set<std::string>& own = cPrivate[&in];
      std::set<std::string> types;
      // (the names the headers it reaches spell, not after `.` or `->`, and of those the ones they declare as a struct's
      // member or a parameter, which name no static: curl.h's curl_version_info_data has `const char * const
      // *protocols;`, beside version.c's and url.c's static tables of protocols, which were the program's, one name twice)
      std::set<std::string> namedByHeaders, declaredByHeaders;
      if (!given)
      {
        std::set<size_t> seen;
        std::function<void(size_t)> visit = [&](size_t h)
        {
          if (!seen.insert(h).second)
            return;
          if (h != i && inputs[h].c && inputs[h].tokens)
          {
            const std::vector<Token>& tokens = *inputs[h].tokens;
            for (size_t t = 0; t < tokens.size(); ++t)
              if (tokens[t].getKind() == TokenKind::Identifier && !(t > 0 && (tokens[t - 1].is(P::Dot) || tokens[t - 1].is(P::Arrow))))
                namedByHeaders.insert(std::string(inputs[h].text.substr(tokens[t].offset, tokens[t].length)));
            if (inputs[h].parsed)
              declaredMembers(declaredMembers, inputs[h].parsed->decls, declaredByHeaders);
          }
          for (size_t inc : includedInputs[h])
            visit(inc);
        };
        visit(i);
      }
      std::set<uint32_t> privateDefinitions; // the first tokens of the declarations of its private classes and enumerations
      for (Decl* d : in.parsed->decls)
      {
        std::string name = declName(d);
        if ((d->flags & DF_Static) && (d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::VariableDecl) && !name.empty())
          (namedByHeaders.count(name) && !declaredByHeaders.count(name) ? cSharedStatics[&in] : own).insert(name);
        else if (!given && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl ||
                            (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))))
        {
          if (!name.empty() && !headerNames.count(name))
          {
            own.insert(FileConverter::cWrittenTag(d, name, &cRenamedTags));
            types.insert(name);
            if (d->kind != NodeKind::VariableDecl)
              privateDefinitions.insert(d->token);
            // (and the tags defined in it that C declares at file scope, which the conversion writes there, private too)
            std::vector<Decl*> nested;
            if (d->kind == NodeKind::ClassDecl)
              FileConverter::cNestedFileScope(static_cast<ClassDecl*>(d), symbols, nested);
            for (Decl* n : nested)
              if (FileConverter::cHasTag(FileConverter::cTagOf(n), symbols))
                types.insert(nameText(FileConverter::cTagOf(n), symbols));
          }
          else if (name.empty() && d->kind == NodeKind::EnumDecl)
          {
            own.insert("");
            privateDefinitions.insert(d->token);
          }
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
      // And a variable the declaration of a private class or enumeration declares (its first token the class's), which
      // no other file can declare without the type: SDL3's e_exp.c's `union { Uint64 u64; double d; } inf_union = {...};`,
      // whose declaration the union's `private` begins, was `private extern "C"`. (A variable of such a type declared
      // apart from it keeps C's linkage: curl's `const struct Curl_ssl *Curl_ssl`, a header's extern declaration's.)
      for (Decl* d : in.parsed->decls)
        if (d->kind == NodeKind::VariableDecl && !(d->flags & (DF_Static | DF_Extern | DF_ExternC | DF_Typedef)) &&
            privateDefinitions.count(d->token) && !declName(d).empty())
          own.insert(declName(d));
    }
  }
  // C: every file each file of the conversion reads, itself and what it includes (computed at its first use, by
  // cDriverTags and cRenamedEnumerators below), and the translation units: the .c files and the headers given alone.
  std::vector<std::set<size_t>> cReads;
  auto cReadsOf = [&]() -> const std::vector<std::set<size_t>>&
  {
    if (!cReads.empty())
      return cReads;
    cReads.resize(inputs.size());
    for (size_t k = 0; k < inputs.size(); ++k)
    {
      std::vector<size_t> work = {k};
      while (!work.empty())
      {
        size_t f = work.back();
        work.pop_back();
        if (cReads[k].insert(f).second)
          for (size_t inc : includedInputs[f])
            work.push_back(inc);
      }
    }
    return cReads;
  };
  auto cUnit = [&](size_t k)
  { return inputs[k].c && reached[k] && (inputs[k].path.extension() == ".c" || givenCHeaders.count(k)); };
  // C: a struct that the library's core declares and each of its drivers defines in its own files (SDL3's SDL_WindowData:
  // SDL_sysvideo.h's `typedef struct SDL_WindowData SDL_WindowData;` and SDL_Window's `SDL_WindowData *internal;`, the X11
  // driver's in SDL_x11window.h, Wayland's in SDL_waylandwindow.h; joystick_hwdata, SDL_PrivateAudioData): C completes
  // the one name differently in each driver's translation units, kpp has one scope for the program. Each driver's struct
  // is named after its directory (x11_SDL_WindowData) in the files that see its definition, a .c file that includes it,
  // a header that includes it or that only such .c files include, and the core's stays declared, defined nowhere; where a
  // driver's code reads the core's pointer, the conversion casts (FileConverter's cDriverBaseCast, cDriverValueCast). A
  // file of the conversion's that sees two of them is an error, as C's is. Only the files of the build count: a header of
  // another platform's, which none of its files includes (curl's config-win32.h beside curl_config.h), is none of them.
  std::vector<std::map<std::string, FileConverter::CDriverTag>> cDriverTags(inputs.size());
  std::vector<std::set<std::string>> cDriverTagAliases(inputs.size()); // (the core's aliases of them, renamed so too)
  std::map<std::string, std::vector<size_t>> cDriverTagDefiners;
  std::unordered_map<const Decl*, size_t> cDeclFiles;
  {
    std::map<std::string, std::map<size_t, ClassDecl*>> definitions;
    for (size_t k = 0; k < inputs.size(); ++k)
    {
      if (!inputs[k].c || !inputs[k].parsed || cInterfaceInputs.count(k) || !reached[k])
        continue;
      auto own = cPrivate.find(&inputs[k]);
      for (Decl* d : inputs[k].parsed->decls)
      {
        auto* c = d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d) : nullptr;
        if (!c || !c->isDefinition || c->name.empty() || c->name.last().symbol == UINT32_MAX)
          continue;
        std::string tag = nameText(c->name, symbols);
        // (a .c file's own, `private`, which no other file names, and a tag another name of the library has too)
        if ((own != cPrivate.end() && own->second.count(tag)) || cRenamedTags.count(tag))
          continue;
        definitions[tag].emplace(k, c);
      }
    }
    for (auto it = definitions.begin(); it != definitions.end();)
      it = it->second.size() < 2 ? definitions.erase(it) : std::next(it);
    if (!definitions.empty())
    {
      const std::vector<std::set<size_t>>& reads = cReadsOf();
      auto unit = cUnit;
      for (const auto& [tag, definers] : definitions)
      {
        // the definition a file reads itself (SIZE_MAX: none; an error: several)
        auto seen = [&](size_t k) -> size_t
        {
          size_t found = SIZE_MAX;
          for (const auto& [definer, decl] : definers)
            if (reads[k].count(definer))
            {
              if (found != SIZE_MAX)
                return SIZE_MAX - 1;
              found = definer;
            }
          return found;
        };
        std::vector<size_t>& definerOf = cDriverTagDefiners[tag];
        definerOf.assign(inputs.size(), SIZE_MAX);
        std::vector<size_t> units(inputs.size(), SIZE_MAX); // a translation unit's
        for (size_t k = 0; k < inputs.size(); ++k)
          if (unit(k))
            units[k] = seen(k);
        for (size_t k = 0; k < inputs.size(); ++k)
        {
          if (!inputs[k].c || !inputs[k].parsed)
            continue;
          size_t own = seen(k);
          if (own == SIZE_MAX - 1)
          {
            std::string files;
            for (const auto& [definer, decl] : definers)
              if (reads[k].count(definer))
                files += (files.empty() ? "" : ", ") + relativeTo(inputs[definer].path, rootKeys);
            fprintf(stderr, "error: %s: reads the definitions of struct %s of %s, which the conversion names after each "
                    "driver's directory: one is C's\n", relativeTo(inputs[k].path, rootKeys).c_str(), tag.c_str(), files.c_str());
            ++convertErrors;
            continue;
          }
          if (own == SIZE_MAX && !unit(k))
          {
            // (a header that no definition's file includes, only translation units that read one: theirs)
            for (size_t u = 0; u < inputs.size(); ++u)
              if (units[u] != SIZE_MAX - 1 && reads[u].count(k) && u != k)
              {
                if (units[u] == SIZE_MAX || (own != SIZE_MAX && own != units[u]))
                {
                  own = SIZE_MAX;
                  break;
                }
                own = units[u];
              }
          }
          definerOf[k] = own;
        }
        // each definition's name: its directory's (x11_SDL_WindowData), its file's where two have one directory's name
        std::map<size_t, std::string> names;
        std::map<std::string, int> directories;
        for (const auto& [definer, decl] : definers)
          ++directories[inputs[definer].path.parent_path().filename().string()];
        for (const auto& [definer, decl] : definers)
        {
          std::string prefix = inputs[definer].path.parent_path().filename().string();
          if (prefix.empty() || directories[prefix] > 1)
            prefix = inputs[definer].path.stem().string();
          for (char& ch : prefix)
            if (!isIdentChar(ch))
              ch = '_';
          names[definer] = prefix + "_" + tag;
        }
        for (size_t k = 0; k < inputs.size(); ++k)
          if (definerOf[k] != SIZE_MAX)
          {
            cDriverTags[k][tag] = FileConverter::CDriverTag{names[definerOf[k]], definers.at(definerOf[k]), definerOf[k]};
            cStaticRenames[&inputs[k]][tag] = names[definerOf[k]];
          }
        // (and an alias of the core's for the struct, OpenSSL's recordmethod.h `typedef struct ossl_record_layer_st
        // OSSL_RECORD_LAYER;`, which the drivers' code names: the record layer methods' tls_common.c `static int
        // tls_free(OSSL_RECORD_LAYER *rl) { ... rl->rbuf ... }` and quic_tls.c's own: in a driver's files the driver's
        // struct too, else the core's struct, defined nowhere, "has no member" (621 errors of kpp's check of OpenSSL's
        // conversion). A typedef of the tag alone, no pointer, in a file of no driver's.)
        for (size_t f = 0; f < inputs.size(); ++f)
        {
          if (!inputs[f].c || !inputs[f].parsed || definerOf[f] != SIZE_MAX)
            continue;
          for (Decl* d : inputs[f].parsed->decls)
          {
            auto* v = d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : nullptr;
            if (!v || !(d->flags & DF_Typedef) || v->name.parts.size() != 1 || v->name.last().symbol == UINT32_MAX || !v->type ||
                v->type->kind != NodeKind::NamedType)
              continue;
            auto* named = static_cast<NamedType*>(v->type);
            if (named->name.parts.size() != 1 || named->name.parts[0].symbol == UINT32_MAX ||
                symbols.name(named->name.parts[0].symbol) != tag)
              continue;
            std::string alias(symbols.name(v->name.last().symbol));
            if (alias == tag)
              continue; // (SDL's `typedef struct SDL_WindowData SDL_WindowData;`: the tag's own rename)
            for (size_t k = 0; k < inputs.size(); ++k)
              if (definerOf[k] != SIZE_MAX)
              {
                cDriverTagAliases[k].insert(alias);
                cStaticRenames[&inputs[k]][alias] = names[definerOf[k]];
              }
          }
        }
      }
      auto declare = [&](auto& self, Span<Decl*> decls, size_t k) -> void
      {
        for (Decl* d : decls)
        {
          cDeclFiles.emplace(d, k);
          if (d->kind == NodeKind::ClassDecl)
            self(self, static_cast<ClassDecl*>(d)->members, k);
        }
      };
      for (size_t k = 0; k < inputs.size(); ++k)
        if (inputs[k].c && inputs[k].parsed)
          declare(declare, inputs[k].parsed->decls, k);
    }
  }
  // C: the enumerators that two of the library's headers' enumerations declare (SDL3's renderers: SDL_shaders_gl.h's
  // `typedef enum { SHADER_INVALID = -1, SHADER_NONE, SHADER_SOLID, ..., NUM_SHADERS } GL_Shader;` and
  // SDL_shaders_vulkan.h's `typedef enum { SHADER_SOLID, SHADER_RGB, ..., NUM_SHADERS } VULKAN_Shader;`, each of which
  // only its renderer's files include): C declares them in each translation unit that includes the header, kpp once for
  // the program. An enumeration of a header one of whose enumerators another header's enumeration declares has each of
  // its enumerators named after its header's directory (vulkan_SHADER_SOLID; after its file where two such headers have
  // one directory's name), as cDriverTags' structs are, in the files that read the header and in a header that only such
  // files read, a struct's array bound too (FileConverter's cRenamedEnumerators). All of its enumerators, so that a name
  // is written alike on each platform whose conversion has such headers: Windows' Direct3D renderers' declare
  // SHADER_NONE as OpenGL's does, Vulkan's does not. A file of the conversion that reads one name of two is an error, as
  // C's is.
  std::vector<std::set<std::string>> cRenamedEnumerators(inputs.size());
  {
    std::map<std::string, std::set<size_t>> declarers; // each enumerator of a header's enumeration: its headers
    std::map<size_t, std::vector<const EnumDecl*>> enumerations;
    for (size_t k = 0; k < inputs.size(); ++k)
    {
      if (!inputs[k].c || !inputs[k].parsed || cInterfaceInputs.count(k) || !reached[k] || cUnit(k))
        continue;
      for (Decl* d : inputs[k].parsed->decls)
        if (d->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(d)->isClass)
        {
          enumerations[k].push_back(static_cast<EnumDecl*>(d));
          for (Decl* e : static_cast<EnumDecl*>(d)->enumerators)
            if (e->kind == NodeKind::EnumeratorDecl)
              declarers[std::string(symbols.name(static_cast<EnumeratorDecl*>(e)->name))].insert(k);
        }
    }
    std::map<size_t, std::set<std::string>> renamed; // each header's enumerators named after it
    for (const auto& [k, enums] : enumerations)
      for (const EnumDecl* e : enums)
      {
        std::set<std::string> names;
        bool twice = false;
        for (Decl* d : e->enumerators)
          if (d->kind == NodeKind::EnumeratorDecl)
          {
            std::string name(symbols.name(static_cast<EnumeratorDecl*>(d)->name));
            twice = twice || declarers[name].size() > 1;
            names.insert(name);
          }
        if (twice)
          renamed[k].insert(names.begin(), names.end());
      }
    if (!renamed.empty())
    {
      const std::vector<std::set<size_t>>& reads = cReadsOf();
      std::map<size_t, std::string> prefixes;
      std::map<std::string, int> directories;
      for (const auto& [k, names] : renamed)
        ++directories[inputs[k].path.parent_path().filename().string()];
      for (const auto& [k, names] : renamed)
      {
        std::string prefix = inputs[k].path.parent_path().filename().string();
        if (prefix.empty() || directories[prefix] > 1)
          prefix = inputs[k].path.stem().string();
        for (char& ch : prefix)
          if (!isIdentChar(ch))
            ch = '_';
        prefixes[k] = prefix;
      }
      auto readHeaders = [&](size_t k)
      {
        std::set<size_t> read;
        for (const auto& [h, names] : renamed)
          if (reads[k].count(h))
            read.insert(h);
        return read;
      };
      std::vector<std::set<size_t>> unitHeaders(inputs.size());
      for (size_t u = 0; u < inputs.size(); ++u)
        if (cUnit(u))
          unitHeaders[u] = readHeaders(u);
      for (size_t k = 0; k < inputs.size(); ++k)
      {
        if (!inputs[k].c || !inputs[k].parsed)
          continue;
        std::set<size_t> headers = readHeaders(k);
        if (headers.empty() && !cUnit(k))
        {
          // (a header that includes none of them, which only translation units that read some read: the ones they all read)
          bool first = true;
          for (size_t u = 0; u < inputs.size(); ++u)
            if (u != k && cUnit(u) && reads[u].count(k))
            {
              std::set<size_t> both;
              for (size_t h : unitHeaders[u])
                if (first || headers.count(h))
                  both.insert(h);
              headers.swap(both);
              first = false;
            }
        }
        std::map<std::string, size_t> names;
        for (size_t h : headers)
          for (const std::string& name : renamed[h])
            if (auto [at, added] = names.emplace(name, h); !added)
            {
              fprintf(stderr, "error: %s: reads the enumerator %s of %s and of %s, which C declares twice there too\n",
                      relativeTo(inputs[k].path, rootKeys).c_str(), name.c_str(),
                      relativeTo(inputs[at->second].path, rootKeys).c_str(), relativeTo(inputs[h].path, rootKeys).c_str());
              ++convertErrors;
            }
        for (const auto& [name, h] : names)
        {
          cStaticRenames[&inputs[k]][name] = prefixes[h] + "_" + name;
          cRenamedEnumerators[k].insert(name);
        }
      }
    }
  }
  for (const ConvertInput& in : inputs)
    if (in.parsed && (cInterfaceInputs.count(size_t(&in - inputs.data())) || givenCHeaders.count(size_t(&in - inputs.data()))))
      for (Decl* d : in.parsed->decls)
        if (d->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(d)->name.empty() &&
            !(givenCHeaders.count(size_t(&in - inputs.data())) && static_cast<FunctionDecl*>(d)->body) &&
            static_cast<FunctionDecl*>(d)->name.last().symbol != UINT32_MAX)
          cInterfaceNames[std::string(symbols.name(static_cast<FunctionDecl*>(d)->name.last().symbol))].insert(static_cast<FunctionDecl*>(d)->params.size());
  // The functions a scoped library's interface declares (interface.txt's headers, converted into its
  // scope): C code that includes those headers calls them by their C names (sdl-mixer's decoder_vorbis.c
  // calls vorbisfile.h's ov_open_callbacks), so they have C linkage where they pass a struct by value too.
  std::set<std::string> cScopeInterfaceNames;
  std::set<std::string> cKppLinkage; // (but these: FileConverter::cKppLinkage)
  auto scopeInterfaceFunctions = [&](auto& self, Span<Decl*> decls) -> void
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::FunctionDecl && !(d->flags & DF_Static) && !static_cast<FunctionDecl*>(d)->name.empty() &&
          static_cast<FunctionDecl*>(d)->name.last().symbol != UINT32_MAX)
        cScopeInterfaceNames.insert(std::string(symbols.name(static_cast<FunctionDecl*>(d)->name.last().symbol)));
      else if (d->kind == NodeKind::NamespaceDecl) // (an `extern "C" { ... }` around them)
        self(self, static_cast<NamespaceDecl*>(d)->decls);
  };
  for (const ConvertInput& in : inputs)
    if (cScopeInputs.count(size_t(&in - inputs.data())))
      scopeInterfaceFunctions(scopeInterfaceFunctions, in.parsed->decls);
  std::map<size_t, MacroMap> ownMacros; // a header's macros it leaves defined, read once
  std::map<size_t, std::map<std::string, std::string>> ownObjects; // and its string and name macros
  std::map<size_t, std::map<std::string, std::string>> definedObjects; // every string or name macro it defines
  std::map<size_t, std::set<std::string>> ownValues, definedValues;  // and its macros that are values, left defined and all
  std::map<size_t, std::vector<MacroDirective>> macroDirectives;     // and its #define and #undef lines, in order
  std::map<size_t, std::map<std::string, std::string>> nameMacros;    // and a C++ file's that are another macro's name
  std::map<size_t, std::map<std::string, std::string>> definedNames;  // (all it defines, one it #undefs after its uses too)
  std::map<size_t, std::set<std::string>> severalTextsOf;             // a C++ file's object-like macros of several texts
  std::map<size_t, std::map<std::string, std::string>> objectTextsOf; // and the texts of the others it leaves defined
  // The names whose values may vary in a file's macros: varyingNames, and in the file that defines a macro of several
  // texts (severalTextsOf) that macro's name, whose text at each use is the one that holds there, so that a macro whose
  // text names it varies too (in its includers that one has the text the file leaves them).
  std::map<size_t, std::set<std::string>> varyingNamesIn;
  auto varyingOf = [&](size_t h) -> const std::set<std::string>*
  {
    auto several = severalTextsOf.find(h);
    if (several == severalTextsOf.end() || several->second.empty())
      return &varyingNames;
    auto [it, added] = varyingNamesIn.try_emplace(h);
    if (added)
    {
      it->second = varyingNames;
      it->second.insert(several->second.begin(), several->second.end());
    }
    return &it->second;
  };
  auto macrosOf = [&](size_t k) -> const MacroMap&
  {
    auto it = ownMacros.find(k);
    if (it == ownMacros.end())
    {
      it = ownMacros.emplace(k, readHeaderMacros({inputs[k].path}, configuration, nullptr, &ownObjects[k], &definedObjects[k], &functionMacroNames,
                                                 cWrittenOutMacros.empty() ? &namesOfOtherPlaces[k] : &cWrittenOutMacros, &ownValues[k], &definedValues[k], nullptr,
                                                 &varyingNames, &macroDirectives[k], inputs[k].c ? nullptr : &nameMacros[k],
                                                 inputs[k].c ? nullptr : &definedNames[k], inputs[k].c ? nullptr : &severalTextsOf[k],
                                                 inputs[k].c ? nullptr : &objectTextsOf[k], !inputs[k].c))
             .first;
      if (inputs[k].c)
        eraseMacrosOfNothing(it->second);
    }
    return it->second;
  };
  // A C header that its includers give another header's macros first (includer-headers.txt: HEADER PROVIDER):
  // the provider's macros, and those of the headers it reaches, are the header's too, in its code as in its #if
  // lines (opus's Inlines.h, which SigProc_FIX.h includes after its macros, calls silk_RSHIFT, silk_SMULWB, ...,
  // and includes no header).
  auto includerProvider = [&](size_t k) -> size_t
  {
    if (!configuration || !inputs[k].c)
      return SIZE_MAX;
    std::string name = configuration->impl->providerNameOf(inputs[k].path);
    if (name.empty())
      return SIZE_MAX;
    for (size_t p = 0; p < inputs.size(); ++p)
      if (p != k && inputs[p].path.filename().string() == name)
        return p;
    return SIZE_MAX;
  };
  // The inputs that define each function-like macro's name (macrosOf), in input order, read at the first lookup of
  // functionMacrosSeenFrom (every input's macros are read once a file is converted).
  std::unordered_map<std::string, std::vector<size_t>> functionMacroDefiners;
  bool functionMacroDefinersRead = false;
  // The function-like macros of the files seen (an input and the files it reaches, its own too), of the `included` headers'
  // directories they include and of the headers the conversion expands in every file, the first to define a name giving
  // its text, by which an object-like macro's text that calls one is read (callsMacroOfNoConstant).
  auto functionMacrosSeenFrom = [&](const std::set<size_t>& seen) -> FunctionMacroLookup
  {
    std::vector<const MacroMap*> others;
    std::set<std::string> directories;
    for (size_t h : seen)
      for (const std::string& name : externalIncludes[h])
        if (auto directory = includedHeaderDirectory.find(name);
            directory != includedHeaderDirectory.end() && directories.insert(directory->second).second)
          others.push_back(&includedHeaderMacros[directory->second]);
    others.push_back(&headerMacros);
    return [&, seen, others](const std::string& name) -> FunctionMacroText
    {
      if (!functionMacroDefinersRead)
      {
        functionMacroDefinersRead = true;
        for (size_t h = 0; h < inputs.size(); ++h)
          for (const auto& [macro, definition] : macrosOf(h))
            functionMacroDefiners[macro].push_back(h);
      }
      if (auto definers = functionMacroDefiners.find(name); definers != functionMacroDefiners.end())
        for (size_t h : definers->second)
          if (seen.count(h))
          {
            const auto& definition = macrosOf(h).at(name);
            return {&definition.first, &definition.second};
          }
      for (const MacroMap* macros : others)
        if (auto m = macros->find(name); m != macros->end())
          return {&m->second.first, &m->second.second};
      return {};
    };
  };
  // And the C++ inputs that leave each object-like macro's name defined, with the text of it that an input sees: the first
  // file's, of those it reaches, to define it.
  std::unordered_map<std::string, std::vector<size_t>> objectMacroDefiners;
  bool objectMacroDefinersRead = false;
  auto objectMacrosSeenFrom = [&](const std::set<size_t>& seen) -> ObjectMacroLookup
  {
    return [&](const std::string& name) -> const std::string*
    {
      if (!objectMacroDefinersRead)
      {
        objectMacroDefinersRead = true;
        for (size_t h = 0; h < inputs.size(); ++h)
          if (macrosOf(h); !inputs[h].c)
            for (const auto& [macro, text] : objectTextsOf[h])
              objectMacroDefiners[macro].push_back(h);
      }
      if (auto definers = objectMacroDefiners.find(name); definers != objectMacroDefiners.end())
        for (size_t h : definers->second)
          if (seen.count(h))
            return &objectTextsOf[h].at(name);
      return nullptr;
    };
  };
  // The string and name macros an input sees: all of its own (TestLuaTerritory.cpp #undefs its
  // NINE_CHUNKS at the end) and those the headers it reaches leave defined (the first to define a
  // name gives its text). functionMacros, where given, gets the function-like macros it sees (functionMacrosSeenFrom), by
  // which the file's #define lines tell what they are.
  // (and a C++ conversion's system headers' string macros, where it has those headers: readHeaderMacros')
  const std::map<std::string, std::string>* systemStrings =
    configuration && configuration->impl->includedSystemHeaders() ? &configuration->impl->cSystemStrings : nullptr;
  auto visibleObjectMacros = [&](size_t k, FunctionMacroLookup* functionMacros = nullptr)
  {
    std::map<std::string, std::string> out;
    std::set<size_t> seen;
    std::function<void(size_t)> visit = [&](size_t h)
    {
      if (!seen.insert(h).second)
        return;
      macrosOf(h);
      // (a name that the file itself defines has the file's own text, also one that other headers' macros say below)
      for (const auto& [name, body] : h == k ? definedObjects[h] : ownObjects[h])
        if (h == k || !definedNames[k].count(name))
          out.emplace(name, body);
      for (size_t inc : includedInputs[h])
        visit(inc);
    };
    visit(k);
    if (size_t provider = includerProvider(k); provider != SIZE_MAX)
      visit(provider);
    // (a C++ file's macro that is the name of one another header gives, whose text can be no constant: that text, written
    // out at its uses as the other's is; Blender's BKE_layer.hh `#define FOREACH_SELECTED_BASE_END ITER_END`, BLI_iterator.hh's
    // end of the blocks ITER_BEGIN opens, until 2026-12-07 `const auto FOREACH_SELECTED_BASE_END = } callback_end_func(...); }`
    // in BKE_layer.hh and its name standing in each loop of its includers' code, 17 files whose parse it broke). And a C++
    // file's macro whose text names such a macro, which the preprocessor rescans at each use (namesMacroOfNoConstant): its
    // own text, written out at its uses with the other's in it (Blender's UI_view2d.hh, `#define UI_TIME_SCRUB_MARGIN_Y
    // (23 * UI_SCALE_FAC)`, DNA_theme_types.h's UI_SCALE_FAC the preferences' scale; until 2026-12-08 a constant that read the
    // scale once, when the program started). The file's own are all it defines (definedNames), also one it #undefs after
    // its uses (Blender's interface.cc, `#define PREVIEW_TILE_PAD (0.225f * UI_UNIT_X)`). And a C++ file's macro whose text
    // calls a function-like macro whose text, the arguments in it, can be no constant (callsMacroOfNoConstant: libmv's
    // `#define LG VLOG(1)`, a glog message): the function-like macros of the files it reaches (its own too), of the
    // `included` headers' directories and of the headers the conversion expands in every file, the first to define a
    // name giving its text, as its #define lines see them (FileConverter::functionMacrosSeen).
    // And a C++ file's macro whose text is several names, of macros that are text C++ splices in (splicedNamesText:
    // abseil's `#define ABSL_CORD_INTERNAL_NO_SANITIZE ABSL_ATTRIBUTE_NO_SANITIZE_ADDRESS ABSL_ATTRIBUTE_NO_SANITIZE_MEMORY`).
    // And a C++ file's macro whose text is another header's string macro's name, or is string literals by the macros of other
    // headers (stringMacroText: Blender's UI_interface_c.hh `#define UI_MENU_ARROW_SEP
    // BLI_STR_UTF8_BLACK_RIGHT_POINTING_SMALL_TRIANGLE`, bpy_props.cc's `"... in [1, " STRINGIFY(PYRNA_STACK_ARRAY) "]. "`):
    // those literals, as one made of its own file's macros; until 2026-12-22 its name stood beside another literal.
    FunctionMacroLookup functions = functionMacrosSeenFrom(seen);
    ObjectMacroLookup objects = objectMacrosSeenFrom(seen);
    // (one that names a macro whose own names are not read yet waits for it)
    auto unresolved = [&](const std::string& name)
    {
      return !out.count(name) && std::any_of(seen.begin(), seen.end(), [&](size_t h) { return (h == k ? definedNames[h] : nameMacros[h]).count(name) != 0; });
    };
    for (bool more = true; more;)
    {
      more = false;
      for (size_t h : seen)
        for (const auto& [name, target] : h == k ? definedNames[h] : nameMacros[h])
        {
          if (out.count(name))
            continue;
          const std::set<std::string>* varying = varyingOf(h);
          if (!isPlainName(target))
          {
            if (std::string literals = inputs[h].c ? std::string() : stringMacroText(target, out, functions, systemStrings, 0, &objects);
                !literals.empty())
            {
              out.emplace(name, std::move(literals));
              more = true;
            }
            else if (namesMacroOfNoConstant(target, name, out, &functionMacroNames, varying, 0, &functions) ||
                callsMacroOfNoConstant(target, functions, out, &functionMacroNames, varying))
            {
              out.emplace(name, target);
              more = true;
            }
            else if (std::optional<std::string> spliced = splicedNamesText(target, out, unresolved, ownMacrosIn(k)))
            {
              out.emplace(name, std::move(*spliced));
              more = true;
            }
          }
          else if (auto text = out.find(target);
                   text != out.end() && (isStringLiterals(text->second) || isSplicedMacroBody(text->second) || isStreamInsertionBody(text->second) ||
                                         textCanBeNoConstant(text->second, out, &functionMacroNames, varying, 0, &functions)))
          {
            out.emplace(name, std::string(text->second));
            more = true;
          }
        }
      // (and at last one of strings with names beside them that no macro makes literals: no constant either, its text as it
      // stands, constantText)
      if (!more)
        for (size_t h : seen)
          if (!inputs[h].c)
            for (const auto& [name, target] : h == k ? definedNames[h] : nameMacros[h])
              if (mayBeStringLiterals(target) && !constantText(target, false).isValue())
                more = out.emplace(name, target).second || more;
    }
    if (functionMacros)
      *functionMacros = std::move(functions);
    return out;
  };
  // C: the names a file leaves undefined, those whose last #define or #undef in it gives no value (objectMacrosAt).
  std::map<size_t, std::vector<std::string>> undefinedBy;
  auto leftUndefined = [&](size_t i) -> const std::vector<std::string>&
  {
    auto [it, added] = undefinedBy.try_emplace(i);
    if (added)
    {
      std::map<std::string, bool> last; // (whether its last #define or #undef of a name gives a value)
      for (const MacroDirective& directive : macroDirectives[i])
        last[directive.name] = directive.object.has_value();
      for (const auto& [name, gives] : last)
        if (!gives && !ownObjects[i].count(name))
          it->second.push_back(name);
    }
    return it->second;
  };
  // C: the string and name macros a file sees at an offset of its text, as C reads the file to that line: the headers
  // it reads first (a forced one, an includer's provider), then each #include of a header that gives the macros the
  // header leaves defined, each #define its own (the value that #define gives) and each #undef, which leaves a name
  // undefined (nullopt; so does a #define of another kind, a function-like one's). `names`: only those, where given.
  auto objectMacrosAt = [&](size_t k, size_t offset, const std::set<std::string>* names)
  {
    std::map<std::string, std::optional<std::string>> out;
    auto wanted = [&](const std::string& name) { return !names || names->count(name); };
    macrosOf(k);
    std::set<size_t> seen = {k};
    // (a header read there: what it and the headers it reaches leave defined, its own first, as visibleObjectMacros has
    // them, over what the file had of the names, as C's redefinition)
    auto read = [&](size_t h)
    {
      std::map<std::string, std::optional<std::string>> left;
      std::function<void(size_t)> visit = [&](size_t i)
      {
        if (!seen.insert(i).second)
          return;
        macrosOf(i);
        for (const auto& [name, body] : ownObjects[i])
          if (wanted(name))
            left.emplace(name, body);
        // (and those it leaves undefined: SDL3's SDL_rect_impl.h #undefs its includer's RECTTYPE at its end)
        for (const std::string& name : leftUndefined(i))
          if (wanted(name))
            left.emplace(name, std::nullopt);
        for (size_t inc : includedInputs[i])
          visit(inc);
      };
      visit(h);
      for (auto& [name, body] : left)
        out[name] = std::move(body);
    };
    if (size_t provider = includerProvider(k); provider != SIZE_MAX)
      read(provider);
    std::multimap<size_t, size_t> includesAt; // (the converted files its lines include, by where each line starts)
    for (size_t inc : includedInputs[k])
      if (auto incAt = includedAt[k].find(inc); incAt == includedAt[k].end())
        read(inc);
      else if (incAt->second < offset)
        includesAt.emplace(incAt->second, inc);
    auto include = includesAt.begin();
    for (const MacroDirective& directive : macroDirectives[k])
    {
      if (directive.at >= offset)
        break;
      for (; include != includesAt.end() && include->first < directive.at; ++include)
        read(include->second);
      if (wanted(directive.name))
        out[directive.name] = directive.object;
    }
    for (; include != includesAt.end(); ++include)
      read(include->second);
    return out;
  };
  // C: the string and name macros a file sees where it first includes a header, which the header holds there
  // (objectMacrosAt). (Until 2026-12-01 a header held all an includer sees: SDL_hidapi.c includes SDL_udev.h, then
  // SDL_hidapi_linux.h, whose `#define udev_new udev_ctx->udev_new` C's SDL_udev.h never reads, and the converted
  // SDL_UDEV_Symbols declared its member `(*udev_ctx->udev_new)(void)`; and a name a file defines twice had the value
  // of its last #define there.) A header the text does not include (a forced one) holds all the file sees.
  auto objectMacrosBefore = [&](size_t k, size_t header)
  {
    auto at = includedAt[k].find(header);
    if (at == includedAt[k].end())
      return visibleObjectMacros(k);
    std::map<std::string, std::string> out;
    for (auto& [name, body] : objectMacrosAt(k, at->second, nullptr))
      if (body)
        out.emplace(name, std::move(*body));
    return out;
  };
  // C: the macros a header's code uses that its includers give it, by header: each name, and the one value every
  // #include of the header that C reads gives it there (nullopt: undefined). Such a name is one that its code uses (its
  // lines that are no directive, and the bodies of its own macros those use, as C expands them there), that some file
  // #defines, that the header does not #define nor #undef before that use (SDL3's SDL_rect_impl.h #undefs its
  // includer's RECTTYPE after its code), and that no header it reaches gives it (nor its provider,
  // includer-headers.txt). At an #include, it has the value its includer has there (objectMacrosAt), or, where the
  // includer, a header, neither sets it nor reads a header that does before that line, each value its own includers
  // give it (a source file has it undefined). A header with an include guard or `#pragma once` is read at a file's
  // first #include of it, unless an #include before that reaches it; an #include in a block comment is none. Two values
  // are an error: the converter converts a header once, with one value of each such name (in-place-includes.txt writes
  // the header at each #include instead, as C reads it there). (Until 2026-12-01 a header had the values that the files
  // including it have where they first include it, the first file's where two had a name, and a file's last #define of
  // a name was its value there: SDL3's SDL_rect.c defines RECTTYPE SDL_Rect and includes SDL_rect_impl.h, then
  // SDL_FRect and includes it again, and the converted header had SDL_FRect's functions alone, the link missing the int
  // ones; scale.h, which a.c includes with FACTOR 2 and b.c with 3, multiplied by 2 in b.c's code too, without an
  // error: cppinput's c_header_given_otherwise_by_its_includers.)
  std::map<size_t, std::map<std::string, std::optional<std::string>>> includerGiven;
  if (configuration)
  {
    auto textOf = [&](size_t k) -> std::string_view
    {
      const Preprocessed* p = configuration->impl->find(inputs[k].path);
      return p ? std::string_view(p->configured) : std::string_view(inputs[k].text);
    };
    auto isHeaderInput = [&](size_t k)
    {
      std::string ext = inputs[k].path.extension().string();
      return ext != ".cpp" && ext != ".cc" && ext != ".c";
    };
    // (each file's #include lines of each converted file but those in a block comment, which C does not read)
    std::map<size_t, std::map<size_t, std::vector<size_t>>> readIncludes;
    auto sitesOf = [&](size_t k) -> const std::map<size_t, std::vector<size_t>>&
    {
      auto [it, added] = readIncludes.try_emplace(k);
      if (!added || includeSites[k].empty())
        return it->second;
      std::string_view t = textOf(k);
      std::set<size_t> commented; // (the lines a block comment is open at the start of)
      bool open = false;
      for (size_t pos = 0; pos < t.size();)
      {
        if (open)
          commented.insert(pos);
        size_t end = logicalLineEnd(t, pos, open);
        open = blockCommentOpenAfter(t.substr(pos, end - pos), open);
        pos = end + 1;
      }
      for (const auto& [header, ats] : includeSites[k])
        for (size_t at : ats)
          if (!commented.count(at))
            it->second[header].push_back(at);
      return it->second;
    };
    std::vector<std::vector<size_t>> includersOf(inputs.size());
    for (size_t k = 0; k < inputs.size(); ++k)
      for (const auto& [header, ats] : includeSites[k])
        if (header != k && inputs[k].c)
          includersOf[header].push_back(k);
    // (whether C reads a place of a file at the first #include of it only: the file has an include guard or
    // `#pragma once`, or the place is in a group that one holds, guardGroups)
    std::map<size_t, std::vector<std::pair<size_t, size_t>>> guardedIn;
    auto guardedAt = [&](size_t k, size_t offset)
    {
      auto [it, added] = guardedIn.try_emplace(k);
      const Preprocessed* p = added ? configuration->impl->find(inputs[k].path) : nullptr;
      size_t index = added ? configuration->impl->indexOf(inputs[k].path) : SIZE_MAX;
      if (p && (!p->guard.empty() || p->pragmaOnce))
        it->second.push_back({0, SIZE_MAX});
      else if (index != SIZE_MAX)
        it->second = guardGroups(configuration->impl->texts[index]);
      for (const auto& [begin, end] : it->second)
        if (begin <= offset && offset < end)
          return true;
      return false;
    };
    std::map<size_t, std::vector<bool>> reach; // (the files a file's #include lines reach, itself too)
    auto reaches = [&](size_t from, size_t to)
    {
      auto [it, added] = reach.try_emplace(from);
      if (added)
      {
        it->second.assign(inputs.size(), false);
        for (std::vector<size_t> stack = {from}; !stack.empty();)
        {
          size_t i = stack.back();
          stack.pop_back();
          if (it->second[i])
            continue;
          it->second[i] = true;
          for (size_t inc : includedInputs[i])
            stack.push_back(inc);
        }
      }
      return bool(it->second[to]);
    };
    // (where file z's #include lines first reach a file with an include guard or `#pragma once`, which C reads there
    // only)
    std::map<std::pair<size_t, size_t>, size_t> firstReach;
    auto firstReaching = [&](size_t z, size_t g)
    {
      auto [it, added] = firstReach.try_emplace({z, g}, SIZE_MAX);
      if (added)
        for (const auto& [header, ats] : sitesOf(z))
          if (reaches(header, g))
            for (size_t at : ats)
              it->second = std::min(it->second, at);
      return it->second;
    };
    // The names each header's code uses that its includers may give it (as above, but for what reached headers give).
    const std::set<std::string>& defined = configuration->impl->defines;
    std::map<size_t, std::set<std::string>> candidates;
    std::map<size_t, std::set<std::string>> unguarded; // (those of them it uses where C reads it at every #include)
    std::set<std::string> anyCandidate;
    for (size_t h = 0; h < inputs.size(); ++h)
    {
      if (!inputs[h].c || !isHeaderInput(h) || includersOf[h].empty())
        continue;
      std::string_view t = textOf(h);
      std::map<std::string, size_t> used;           // (where it first uses each name)
      std::set<std::string> everywhere;             // (the names it uses where no guard holds, guardedAt)
      std::map<std::string, size_t> firstDirective; // (where its first #define or #undef of each name is)
      std::map<std::string, std::set<std::string>> bodies; // (the names each of its macros' bodies names)
      bool open = false;
      for (size_t pos = 0; pos < t.size();)
      {
        size_t end = logicalLineEnd(t, pos, open);
        size_t first = t.find_first_not_of(" \t\r", pos);
        if (!open && first < end && t[first] == '#')
        {
          size_t w = t.find_first_not_of(" \t", first + 1), we = w;
          while (we < end && isalpha((unsigned char)t[we]))
            ++we;
          std::string_view word = w < end ? t.substr(w, we - w) : std::string_view();
          size_t n = word == "define" || word == "undef" ? t.find_first_not_of(" \t", we) : end, ne = n;
          while (ne < end && isIdentChar(t[ne]))
            ++ne;
          if (n < ne)
          {
            std::string name(t.substr(n, ne - n));
            firstDirective.emplace(name, pos);
            if (word == "define")
            {
              std::set<std::string> parameters, &body = bodies[name];
              size_t from = ne;
              if (ne < end && t[ne] == '(')
                if (size_t close = t.find(')', ne); close < end)
                {
                  identifiersIn(t, ne + 1, close, false,
                                [&](const std::string& parameter, size_t) { parameters.insert(parameter); });
                  from = close + 1;
                }
              identifiersIn(t, from, end, false, [&](const std::string& use, size_t)
                            {
                              if (!parameters.count(use))
                                body.insert(use);
                            });
            }
          }
        }
        else
          identifiersIn(t, pos, end, open, [&](const std::string& use, size_t at)
                        {
                          used.emplace(use, at);
                          if (!everywhere.count(use) && !guardedAt(h, at))
                            everywhere.insert(use);
                        });
        open = blockCommentOpenAfter(t.substr(pos, end - pos), open);
        pos = end + 1;
      }
      for (bool grew = true; grew;)
      {
        grew = false;
        for (const auto& [macro, names] : bodies)
          if (auto use = used.find(macro); use != used.end())
            for (const std::string& name : names)
            {
              if (auto [at, added] = used.emplace(name, use->second); added || use->second < at->second)
              {
                at->second = use->second;
                grew = true;
              }
              if (everywhere.count(macro) && everywhere.insert(name).second)
                grew = true;
            }
      }
      std::set<std::string>& names = candidates[h];
      for (const auto& [name, at] : used)
        if ((defined.count(name) || configuration->impl->cFallbacks.count(name)) && !bodies.count(name))
          if (auto d = firstDirective.find(name); d == firstDirective.end() || d->second > at)
            names.insert(name);
      // (not what the headers it reaches give it, nor its provider and those that one reaches)
      std::set<size_t> reached;
      std::function<void(size_t)> visit = [&](size_t i)
      {
        if (!reached.insert(i).second)
          return;
        for (size_t inc : includedInputs[i])
          visit(inc);
      };
      visit(h);
      if (size_t provider = includerProvider(h); provider != SIZE_MAX)
        visit(provider);
      reached.erase(h);
      for (size_t i : reached)
      {
        if (names.empty())
          break;
        const MacroMap& functions = macrosOf(i);
        for (auto name = names.begin(); name != names.end();)
          if (ownObjects[i].count(*name) || functions.count(*name))
            name = names.erase(name);
          else
            ++name;
      }
      if (names.empty())
        candidates.erase(h);
      else
      {
        anyCandidate.insert(names.begin(), names.end());
        for (const std::string& name : names)
          if (everywhere.count(name))
            unguarded[h].insert(name);
      }
    }
    // (the values at an #include line of a file, of the names any header's code may be given, once)
    std::map<std::pair<size_t, size_t>, std::map<std::string, std::optional<std::string>>> atLines;
    auto valuesAtLine = [&](size_t k, size_t at) -> const std::map<std::string, std::optional<std::string>>&
    {
      auto [it, added] = atLines.try_emplace({k, at});
      if (added)
        it->second = objectMacrosAt(k, at, &anyCandidate);
      return it->second;
    };
    // (the values a name has where C reads file y, each with where: the #include lines from a source file's to y's.
    // `guard`: of the files from y to the header whose code uses the name, the one nearest that header that C reads at
    // the first #include of it only, there (guardedAt: at the #include of the next one, the header where it uses the
    // name), or none; an #include of y is a place that C reads them where it is the first #include of its file that
    // reaches that one: an #include before it reached it already, the guard then skipping it. A file that sets the name
    // before its #include of y is as far as they are followed.)
    using Hops = std::vector<std::pair<size_t, size_t>>; // (each file and its #include line's offset)
    using Values = std::map<std::optional<std::string>, Hops>;
    std::map<std::tuple<size_t, std::string, size_t>, Values> valuesMemo;
    std::set<std::tuple<size_t, std::string, size_t>> valuing;
    const Values none;
    std::function<const Values&(size_t, const std::string&, size_t)> valuesOf;
    valuesOf = [&](size_t y, const std::string& name, size_t guard) -> const Values&
    {
      std::tuple<size_t, std::string, size_t> key(y, name, guard);
      if (auto memo = valuesMemo.find(key); memo != valuesMemo.end())
        return memo->second;
      if (!valuing.insert(key).second)
        return none; // (an include cycle, which C's guard ends)
      Values out;
      if (!isHeaderInput(y))
        out.emplace(std::nullopt, Hops());
      for (size_t z : includersOf[y])
      {
        auto sites = sitesOf(z).find(y);
        if (sites == sitesOf(z).end())
          continue;
        for (size_t at : sites->second)
        {
          if (guard != SIZE_MAX && firstReaching(z, guard) != at)
            continue;
          const auto& here = valuesAtLine(z, at);
          if (auto value = here.find(name); value != here.end())
          {
            if (!out.count(value->second))
              out.emplace(value->second, Hops{{z, at}});
            continue;
          }
          for (const auto& [value, hops] : valuesOf(z, name, guard != SIZE_MAX ? guard : guardedAt(z, at) ? z : SIZE_MAX))
            if (!out.count(value))
            {
              Hops longer = hops;
              longer.push_back({z, at});
              out.emplace(value, std::move(longer));
            }
        }
      }
      valuing.erase(key);
      return valuesMemo.emplace(key, std::move(out)).first->second;
    };
    auto where = [&](const Hops& hops, size_t h)
    {
      std::string out;
      for (size_t n = 0; n < hops.size(); ++n)
      {
        auto [k, at] = hops[n];
        std::string_view t = textOf(k);
        std::string line = std::to_string(1 + std::count(t.begin(), t.begin() + std::min(at, t.size()), '\n'));
        std::string next = inputs[n + 1 < hops.size() ? hops[n + 1].first : h].path.filename().string();
        out += n == 0 ? relativeTo(inputs[k].path, rootKeys) + " includes " : std::string(", which includes ");
        out += next + " at line " + line;
      }
      return out;
    };
    for (const auto& [h, names] : candidates)
      for (const std::string& name : names)
      {
        const Values& values = valuesOf(h, name, unguarded[h].count(name) ? SIZE_MAX : h);
        if (values.size() == 1)
          includerGiven[h][name] = values.begin()->first;
        else if (values.size() > 1)
        {
          // (the two whose #include lines come first, by the files' order and the lines')
          std::vector<Values::const_iterator> byPlace;
          for (auto value = values.begin(); value != values.end(); ++value)
            byPlace.push_back(value);
          std::sort(byPlace.begin(), byPlace.end(), [](auto a, auto b) { return a->second < b->second; });
          fprintf(stderr,
                  "error: %s: its code uses %s, which is %s where %s and %s where %s: the converter converts a header "
                  "once, with one value of it (in-place-includes.txt writes the header at each #include, as C reads it there)\n",
                  relativeTo(inputs[h].path, rootKeys).c_str(), name.c_str(), shownMacro(byPlace[0]->first).c_str(),
                  where(byPlace[0]->second, h).c_str(), shownMacro(byPlace[1]->first).c_str(),
                  where(byPlace[1]->second, h).c_str());
          ++convertErrors;
        }
      }
  }
  // C: the system headers' function-like macros an input reaches (systemFunctionMacros), each input's once.
  std::map<size_t, SystemMacros> systemMacrosOfInput;
  auto systemMacrosOf = [&](size_t k) -> const SystemMacros&
  {
    auto [at, added] = systemMacrosOfInput.try_emplace(k);
    if (added && configuration)
      if (const Preprocessed* p = configuration->impl->find(inputs[k].path))
        at->second = configuration->impl->systemMacros(*p);
    return at->second;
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
    if (size_t provider = includerProvider(k); provider != SIZE_MAX && seen.insert(provider).second)
    {
      visit(provider);
      if (const MacroMap& m = macrosOf(provider); !m.empty())
        out.push_back(&m);
    }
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
  // reaching the header has read to its end before including the header first, or #undefined after the header's uses of it
  // (toml.hpp's TOML_PUSH_WARNINGS, which preprocessor.hpp defines, header_start.hpp uses and toml.hpp #undefs with the
  // library's other helpers at its end: until 2026-12-29 left a name, an error; SourceConfiguration's heldAtUses); an
  // object-like one where the converter writes it out at its uses (a constant made of one is a name every file sees). (What a
  // file defines before its line including the header and never #undefs is not looked at: includerContext reads a source
  // file's own for its one header.)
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
        if ((lineStart > 0 && (t[lineStart - 1] != '\n' || continuedAt(t, lineStart - 1))) || p == std::string_view::npos)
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
    std::set<std::string> heldSomewhere;
    if (configuration)
      for (const std::set<std::string>& held : configuration->impl->heldAtUses)
        heldSomewhere.insert(held.begin(), held.end());
    std::set<std::string, std::less<>> candidates;
    for (const auto& [name, count] : definitions)
      if (count == 1 && (!undefined.count(name) || heldSomewhere.count(name)) && !givenEverywhere(name) &&
          (!knownMacros.count(name) || ownMacroIn(definer.at(name), name)) && !headerObjects.count(name))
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
    for (const auto& [key, h] : inputByPath)
      for (size_t n = 0; n < commonHeld[h].size(); ++n)
        if (const std::string& name = commonCalled[h][n].first; undefined.count(name))
          commonHeld[h][n] = configuration->impl->isHeldAtUses(inputs[h].path, name);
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
  // C: the function-like macros of a file's headers that its own #defines before an #include make otherwise there than
  // the header alone does (Preprocessed::differing, which the configuration finds preprocessing the header there, as C
  // does), as C has them there: OpenSSL's crypto/des/fcrypt_b.c, `#define DES_FCRYPT` `#include "des_local.h"`, where
  // LOAD_DATA and LOAD_DATA_tmp salt each round's data, which des_local.h's D_ENCRYPT loads through them. The
  // conversion writes a header's function-like macros out at the file's uses, these first (seedHeaderMacros: the
  // first to define a name gives it), so that its own and the header's other macros take them too. (A macro that is
  // nothing either way goes as the C configuration's macros have it: preprocessText's error where the code uses it.)
  std::map<size_t, MacroMap> cConfiguredMacros;
  auto cIncluderConfiguredMacros = [&](size_t k, const Preprocessed* preprocessed) -> const MacroMap*
  {
    if (!preprocessed || !inputs[k].c)
      return nullptr;
    MacroMap& configured = cConfiguredMacros[k];
    for (const auto& [name, differing] : preprocessed->differing)
      if (cConfiguredFunctionMacro(differing) && !configuration->impl->macrosByPlace.count(name))
      {
        const std::string& entry = *differing.c;
        size_t mark = entry.find(functionMacroMark, 1);
        std::string body = entry.substr(mark + 1);
        std::replace(body.begin(), body.end(), '\n', ' '); // (a continued line's)
        configured[name] = functionMacroDefinition(entry.substr(1, mark - 1), body);
      }
    return configured.empty() ? nullptr : &configured;
  };
  // The string and name macros (objectMacros' kind) a C++ header's one includer, a source file, sees where it includes the
  // header, which its text is compiled with, as includerContext's macros are: the file's own before that line, then those
  // the headers it includes before it leave defined, depth first, each once (the first to define a name gives it).
  std::map<size_t, std::map<std::string, std::string>> includerObjectContexts;
  auto includerObjects = [&](size_t h) -> const std::map<std::string, std::string>&
  {
    auto [context, added] = includerObjectContexts.try_emplace(h);
    std::string extension = inputs[h].path.extension().string();
    if (!added || inputs[h].c || extension == ".cpp" || extension == ".cc" || extension == ".cxx" || sharedHeader(h))
      return context->second;
    size_t includer = includersOf[h][0];
    readHeaderMacros({inputs[includer].path}, configuration, nullptr, &context->second, nullptr, &functionMacroNames, nullptr, nullptr, nullptr,
                     &inputs[h].path, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, true);
    std::set<size_t> seen = {includer, h};
    std::function<void(size_t)> visit = [&](size_t k)
    {
      if (!seen.insert(k).second)
        return;
      for (size_t inc : includedInputs[k])
        visit(inc);
      macrosOf(k);
      for (const auto& [name, body] : ownObjects[k])
        context->second.emplace(name, body);
    };
    for (size_t inc : includedInputs[includer])
    {
      if (inc == h)
        break;
      visit(inc);
    }
    return context->second;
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
  const std::set<std::string> callerLocations = callerLocationAliases(inputs, symbols);
  {
    std::map<ParsedFile*, const ConvertInput*> inputOf;
    for (const ConvertInput& in : inputs)
      if (in.parsed)
        inputOf[in.parsed] = &in;
    // std:: names in carried text, mapped as the token pass maps them.
    auto mapStd = [&](std::string value) { return mapStdText(std::move(value), &callerLocations); };
    // The default a template's declaration gives its parameter i, as its file writes it (from the token after the
    // parameter's `=`), its std:: names mapped; none when it gives none or its end is not found.
    auto templateDefaultOf = [&](Decl* declaration, size_t i) -> std::optional<CarriedTemplateDefault>
    {
      auto it = inputOf.find(declaration->file);
      if (it == inputOf.end() || !it->second->tokens || i >= declaration->templateParams.size())
        return std::nullopt;
      const ConvertInput& in = *it->second;
      const std::vector<Token>& tk = *in.tokens;
      auto* p = static_cast<TemplateParamDecl*>(declaration->templateParams[i]);
      if (!p->defaultArg)
        return std::nullopt;
      // (from the token after the parameter's `=`, as its file writes the default: the default's node can stand inside
      // it, a call's at its parenthesis and an operation's at its operator, so that until 2026-12-14 `int Factor =
      // SCALED(3)` was carried as `(3)` and `int Offset = 2 + 3` as `+ 3`, silently; the `=` is the first at the
      // parameter's own depth, after a template template parameter's header and its defaults)
      uint32_t from = UINT32_MAX, brackets = 0, angles = 0;
      for (uint32_t k = p->token; k < p->defaultArg->token && k < tk.size(); ++k)
        if (tk[k].is(P::LParen) || tk[k].is(P::LBracket) || tk[k].is(P::LBrace))
          ++brackets;
        else if ((tk[k].is(P::RParen) || tk[k].is(P::RBracket) || tk[k].is(P::RBrace)) && brackets > 0)
          --brackets;
        else if (brackets == 0 && tk[k].is(P::Less))
          ++angles;
        else if (brackets == 0 && tk[k].is(P::Greater) && angles > 0)
          --angles;
        else if (brackets == 0 && tk[k].is(P::Shr) && angles > 0)
          angles -= std::min<uint32_t>(angles, 2);
        else if (brackets == 0 && angles == 0 && tk[k].is(P::Assign))
        {
          from = k + 1;
          break;
        }
      if (from == UINT32_MAX)
        return std::nullopt;
      uint32_t k = from;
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
        return std::nullopt;
      uint32_t a = tk[from].offset;
      uint32_t b = splitShr ? tk[k].offset + 1 : tk[k - 1].offset + tk[k - 1].length;
      CarriedTemplateDefault given{i, std::string(), declaration->file, a, b, size_t(&in - inputs.data()), {}};
      uint32_t copied = a;
      auto copyTo = [&](uint32_t offset)
      {
        given.text += mapStd(std::string(in.text.substr(copied, offset - copied)));
        copied = offset;
      };
      for (uint32_t n = from; n < k; ++n)
      {
        const std::string_view name = in.text.substr(tk[n].offset, tk[n].length);
        if (tk[n].getKind() != TokenKind::Identifier || name == "std" || tk[n - 1].is(P::ColonColon) || tk[n - 1].is(P::Dot) || tk[n - 1].is(P::Arrow) ||
            std::any_of(declaration->templateParams.begin(), declaration->templateParams.end(), [&](Decl* q)
                        { return static_cast<TemplateParamDecl*>(q)->name != UINT32_MAX && symbols.name(static_cast<TemplateParamDecl*>(q)->name) == name; }))
          continue;
        copyTo(tk[n].offset);
        given.names.push_back({std::string(name), given.text.size(), tk[n].offset});
      }
      copyTo(b);
      return given;
    };
    // A carried default's text without its spaces (two defaults are the same when these are), on one line, and its place.
    auto bareText = [](const std::string& text)
    {
      std::string bare;
      for (char ch : text)
        if (!isspace((unsigned char)ch))
          bare += ch;
      return bare;
    };
    auto lineText = [](const std::string& text)
    {
      std::string line;
      for (char ch : text)
        if (!isspace((unsigned char)ch))
          line += ch;
        else if (!line.empty() && line.back() != ' ')
          line += ' ';
      while (!line.empty() && line.back() == ' ')
        line.pop_back();
      return line;
    };
    auto placeOf = [&](const CarriedTemplateDefault& given)
    {
      auto it = inputOf.find(const_cast<ParsedFile*>(given.file));
      if (it == inputOf.end())
        return std::string("?");
      const ConvertInput& in = *it->second;
      size_t line = 1 + std::count(in.text.begin(), in.text.begin() + std::min<size_t>(given.begin, in.text.size()), '\n');
      return relativeTo(in.path, rootKeys) + ":" + std::to_string(line);
    };
    std::set<std::string> reportedTemplateDefaults; // (each two places once)
    // The defaults of a template's parameters on a declaration that goes, for the parameters of the one that stays (its
    // definition, or the declaration kept as its primary) that have none. A default given once is carried once, however
    // many declarations give it; another default of the same parameter is an error: C++ gives each file's uses the
    // default its own declarations say, and kpp's one template has one.
    auto carryTemplateDefaults = [&](Decl* declaration, Decl* def)
    {
      if (def->templateParams.size() != declaration->templateParams.size())
        return;
      for (size_t i = 0; i < declaration->templateParams.size(); ++i)
      {
        std::optional<CarriedTemplateDefault> given = templateDefaultOf(declaration, i);
        if (!given)
          continue;
        std::optional<CarriedTemplateDefault> first;
        if (static_cast<TemplateParamDecl*>(def->templateParams[i])->defaultArg)
          first = templateDefaultOf(def, i);
        else
          for (const CarriedTemplateDefault& carried : carriedTemplateDefaults[def])
            if (carried.index == i)
              first = carried;
        if (!first && !static_cast<TemplateParamDecl*>(def->templateParams[i])->defaultArg)
        {
          carriedTemplateDefaults[def].push_back(*given);
          continue;
        }
        if (!first || bareText(first->text) == bareText(given->text))
          continue;
        // (reported once for each two places, from the one that comes first, whichever way the carrying went)
        std::string here = placeOf(*given), there = placeOf(*first);
        std::string hereText = lineText(given->text), thereText = lineText(first->text);
        if (there < here)
        {
          std::swap(here, there);
          std::swap(hereText, thereText);
        }
        if (!reportedTemplateDefaults.insert(here + "\n" + there + "\n" + std::to_string(i)).second)
          continue;
        fprintf(stderr, "%s: error: %s's template parameter %zu defaults to `%s` here and to `%s` at %s: C++ gives each file's uses the "
                        "default its own declarations say, and kpp's one template has one\n",
                here.c_str(), global.qualifiedName(def).c_str(), i + 1, hereText.c_str(), thereText.c_str(), there.c_str());
        ++convertErrors;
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
      // (the converter's known macros in it written as the token pass writes them in code: imgui.h's `const char*
      // text_end = NULL`, carried to imgui.cpp's definitions, stayed NULL, C's `((void*)0)`, which kpp converts to no other
      // pointer, where the declaration's own text became `nullptr`)
      for (uint32_t k = fromTok; k < end; ++k)
      {
        if (k > fromTok)
          given.text += in.text.substr(tk[k - 1].offset + tk[k - 1].length, tk[k].offset - tk[k - 1].offset - tk[k - 1].length);
        std::string spelled(in.text.substr(tk[k].offset, tk[k].length));
        auto known = tk[k].getKind() == TokenKind::Identifier ? knownMacros.find(spelled) : knownMacros.end();
        given.text += known != knownMacros.end() && !ownMacroIn(size_t(&in - inputs.data()), spelled) ? known->second : spelled;
      }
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
    // The declarations of each class template that the program defines nowhere, or through its partial specializations
    // alone: one of them stays as its primary template (FileConverter, opaqueKept), whichever file is converted first,
    // and it takes the defaults the others give. Keyed by its name, and by its file in an anonymous namespace, where
    // each file keeps its own.
    std::map<std::string, std::vector<ClassDecl*>> primaryDeclarations;
    std::function<void(Span<Decl*>, const ParsedFile*)> scan = [&](Span<Decl*> decls, const ParsedFile* anonymousIn)
    {
      for (Decl* d : decls)
      {
        if (d->kind == NodeKind::NamespaceDecl)
        {
          auto* n = static_cast<NamespaceDecl*>(d);
          scan(n->decls, anonymousIn ? anonymousIn : n->name == UINT32_MAX && n->nested.empty() ? n->file : nullptr);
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
          // (Unreal's `template <typename FuncType, typename ThreadSafetyMode> class TDynamicDelegate;` in
          // Concepts/DynamicDelegate.h, kept, and the declaration giving ThreadSafetyMode its default in
          // DelegateSignatureImpl.inl, which went: "TDynamicDelegate takes 2 template arguments, 1 given", 712 times in Lyra)
          bool specializedOnly = defDecl && defDecl != c && defDecl->kind == NodeKind::ClassDecl &&
                                 !static_cast<ClassDecl*>(defDecl)->name.empty() && static_cast<ClassDecl*>(defDecl)->name.last().hasTemplateArgs;
          if (!defDecl || defDecl == c || specializedOnly)
          {
            std::string key = global.qualifiedName(c);
            if (anonymousIn)
              key = anonymousIn->path + "\n" + key;
            primaryDeclarations[key].push_back(c);
          }
          else if (defDecl->kind == NodeKind::ClassDecl)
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
                  oneLine(given->text).c_str(), oneLine(first->second.text).c_str(), relativeTo(first->second.in->path, rootKeys).c_str(),
                  lineAt(*first->second.in, first->second.offset));
          ++convertErrors;
        }
      }
    };
    for (const ConvertInput& in : inputs)
      if (in.parsed && !in.parsed->isImported)
        scan(in.parsed->decls, nullptr);
    // (each declaration takes the defaults of the others, so that the one kept has them all, as C++ merges them)
    for (const auto& [name, declarations] : primaryDeclarations)
      for (ClassDecl* kept : declarations)
        for (ClassDecl* other : declarations)
          if (other != kept)
            carryTemplateDefaults(other, kept);
  }
  ScopeNames scopeNames;
  ScopeNames scopeTypeNames; // (each scope's names of namespaces and types, what a name before `::` finds)
  ScopeNames usingDeclarationNames; // (each namespace's names of using-declarations: FileConverter::usingDeclaredAt)
  UsingDeclarationTargets usingDeclarationTargets; // (and what they name: the anonymous variants', FileConverter::hiddenFunctionFinding)
  std::set<std::string> opaqueKept;
  std::unordered_map<const Decl*, std::vector<const Ty*>> classInstances; // (FileConverter::overrideOfInstances)
  for (const Ty* t : global.types().classInstances())
    if (t->decl)
      classInstances[t->decl].push_back(t);
  // The classes the program names, by the resolver's reading of each type (a template's argument too), and the
  // last names of the types it did not resolve (a template's dependent code), which keep a class of the name.
  ProgramNames programNames;
  // (a value only a name in its class, or a qualified one, finds: a class's member, an enumerator of a scoped
  // enumeration or of one in a class, as Bullet's btSoftBody::eFeature::Link; no freeValueNames')
  auto memberValue = [](const Decl* d)
  {
    const Decl* p = d->parent;
    if (d->kind == NodeKind::EnumeratorDecl && p && p->kind == NodeKind::EnumDecl)
    {
      if (static_cast<const EnumDecl*>(p)->isClass)
        return true;
      p = p->parent;
    }
    return p && p->kind == NodeKind::ClassDecl;
  };
  auto addValue = [&](const Decl* d, uint32_t symbol)
  {
    std::string name(symbols.name(symbol));
    if (!memberValue(d))
      programNames.freeValueNames.insert(name);
    programNames.valueNames.insert(std::move(name));
  };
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
        {
          if (n->kind == NodeKind::VariableDecl && !(static_cast<Decl*>(n)->flags & DF_Typedef))
            addValue(static_cast<Decl*>(n), declared->last().symbol);
          else
            programNames.typeNames.insert(std::string(symbols.name(declared->last().symbol)));
        }
        if (n->kind == NodeKind::UsingAliasDecl && static_cast<UsingAliasDecl*>(n)->name != UINT32_MAX)
          programNames.typeNames.insert(std::string(symbols.name(static_cast<UsingAliasDecl*>(n)->name)));
        // (a class template's or an alias template's: `TMap < FString, TSharedPtr<FArchive>>` is its template-id)
        if (n->kind == NodeKind::ClassDecl && !static_cast<Decl*>(n)->templateParams.empty() && declared && !declared->empty() &&
            declared->last().symbol != UINT32_MAX)
          programNames.templateNames.insert(std::string(symbols.name(declared->last().symbol)));
        if (n->kind == NodeKind::UsingAliasDecl && !static_cast<Decl*>(n)->templateParams.empty() && static_cast<UsingAliasDecl*>(n)->name != UINT32_MAX)
          programNames.templateNames.insert(std::string(symbols.name(static_cast<UsingAliasDecl*>(n)->name)));
        if (n->kind == NodeKind::EnumeratorDecl && static_cast<EnumeratorDecl*>(n)->name != UINT32_MAX)
          addValue(static_cast<Decl*>(n), static_cast<EnumeratorDecl*>(n)->name);
        if (auto* e = static_cast<EnumDecl*>(n); n->kind == NodeKind::EnumDecl && !e->name.empty() && e->name.last().symbol != UINT32_MAX)
          for (Decl* v : e->enumerators)
            if (static_cast<EnumeratorDecl*>(v)->name != UINT32_MAX)
              programNames.enumerators[std::string(symbols.name(e->name.last().symbol))].insert(
                  std::string(symbols.name(static_cast<EnumeratorDecl*>(v)->name)));
        // (what a using-declaration names, which may be a class that the program only declares: until 2026-12-22 its
        // declaration went, as named by no type, and the using-declaration named nothing, Blender's `using
        // volume_grid::GVolumeGrid;` in a build without OpenVDB)
        if (auto* u = static_cast<UsingNameDecl*>(n); n->kind == NodeKind::UsingNameDecl && !u->isEnum && !u->name.empty() &&
                                                      u->name.last().symbol != UINT32_MAX)
          programNames.unresolved.insert(u->name.last().symbol);
        if (n->kind == NodeKind::NameExpr)
        {
          // (what an expression's name is, a value: a macro body of that name is no type's)
          auto* e = static_cast<NameExpr*>(n);
          Decl* r = e->resolved;
          if (r && !e->name.empty() && e->name.last().symbol != UINT32_MAX &&
              ((r->kind == NodeKind::VariableDecl && !(r->flags & DF_Typedef)) || r->kind == NodeKind::FunctionDecl ||
               r->kind == NodeKind::EnumeratorDecl || r->kind == NodeKind::ParamDecl))
            addValue(r, e->name.last().symbol);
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
  std::set<std::string> macroClasses = collectMacroClasses(inputs, ownMacroIn);
  std::string bitfieldMacro = collectBitfieldMacro(inputs);
  InlineBodies inlineBodies;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported && !in.c)
    {
      collectInlineBodies(in.parsed->decls, false, global, symbols, inlineBodies);
      collectNoreturn(in.parsed->decls, global, inlineBodies);
    }
  std::map<std::string, std::string> macrosOfStartup = startupMacros(objectMacroTexts);
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported)
      collectStartup(in.parsed->decls, global, macrosOfStartup, inlineBodies);
  std::set<std::string, std::less<>> weakNames;
  for (const ConvertInput& in : inputs)
  {
    const Preprocessed* decided = configuration ? configuration->impl->find(in.path) : nullptr; // (its text without the dropped branches)
    collectWeakNames(decided ? std::string_view(decided->configured) : in.text, weakNames);
  }
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported)
      collectWeak(in.parsed->decls, true, in.c, global, symbols, weakNames, inlineBodies);
  total.add("member function bodies written in their classes", inlineBodies.definitions.size());
  SuperAliases superAliases;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported && !in.c)
      collectSuperAliases(in.parsed->decls, in, symbols, superAliases);
  for (const auto& [why, n] : inlineBodies.kept)
    total.add("member function bodies kept outside their classes: " + why, n);
  std::set<std::string> braceableClasses, otherTypeNames, polymorphicClasses;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported && !in.c)
    {
      collectBraceableClasses(in.parsed->decls, global, symbols, braceableClasses, otherTypeNames);
      collectPolymorphicClasses(in.parsed->decls, global, polymorphicClasses);
    }
  // (and those of the library testing's that a test's fixture derives from, which no input declares: libmv's `struct
  // VectorTest : public testing::Test`)
  if (std::find(googleTestFiles.begin(), googleTestFiles.end(), true) != googleTestFiles.end())
    polymorphicClasses.insert({"testing::Test", "testing::TestWithParam", "testing::WithParamInterface"});
  Variants variants;
  std::map<std::string, ClassBases> classBases;
  // The files that declare each name of a namespace's scope, by the namespace's ScopeNames key and the name
  // ("blender::Layer": animrig's evaluation_internal.hh; "(global)Layer" a global one that is no function,
  // globalFunctionFiles): what a translation unit declares (FileConverter::unitDeclares).
  std::unordered_map<std::string, std::vector<uint32_t>> namespaceNameFiles;
  NamespaceFiles namespaceFiles;
  std::deque<std::string> cppMacroDeclarationTexts;
  std::deque<LexResult> cppMacroDeclarationTokens;
  std::deque<ParsedFile> cppMacroDeclarationFiles;
  std::set<std::string, std::less<>> externByMacros; // (the names that such uses declare `extern`, collectOwnConstants)
  std::set<std::string> macroNamespaceFunctions; // (the functions they declare in a namespace: FileConverter::macroNamespaceFunctions)
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported)
    {
      ScopeNames own, ownTypes;
      std::set<std::string> namespaces;
      collectScopeNames(in.parsed->decls, "", symbols, own, &namespaces, &ownTypes);
      // (C++: and those its function-like macros declare where it uses them at a namespace's scope, which the parse reads
      // as no declaration, each expansion parsed on its own: Eigen's Matrix2d, Matrix3d... of EIGEN_MAKE_TYPEDEFS, that
      // Blender's intern/slim names after `using namespace Eigen;`; until 2026-12-20 such a name stayed bare there, "'Matrix2d'
      // is not declared", where one written out is qualified)
      // (the text the configuration keeps, its dropped branches out)
      const Preprocessed* decided = configuration && !in.c ? configuration->impl->find(in.path) : nullptr;
      if (!in.c)
        for (const auto& [key, expansion] : cppNamespaceMacroDeclarations(decided ? decided->configured : std::string(in.text)))
        {
          const std::string& expansionText = cppMacroDeclarationTexts.emplace_back(expansion);
          LexResult& expansionTokens = cppMacroDeclarationTokens.emplace_back(lex(expansionText, symbols));
          cppKeywordsAsNames(expansionTokens.tokens, expansionText, symbols);
          ParsedFile& file = cppMacroDeclarationFiles.emplace_back();
          parseFile(expansionTokens.tokens, expansionText, symbols, file, Dialect::Cpp);
          if (!file.diagnostics.empty() || expansionTokens.errorCount)
          {
            total.add("C++ declarations of macros' expansions at a namespace's scope that do not parse (not read)");
            continue;
          }
          total.add("C++ declarations of macros' expansions at a namespace's scope read");
          collectScopeNames(file.decls, key, symbols, own, &namespaces, &ownTypes);
          for (Decl* d : file.decls)
            if (auto* v = static_cast<VariableDecl*>(d);
                d->kind == NodeKind::VariableDecl && (d->flags & DF_Extern) && !v->name.empty() && v->name.last().symbol != UINT32_MAX)
              externByMacros.insert(std::string(symbols.name(v->name.last().symbol)));
          for (Decl* d : file.decls)
            if (auto* f = static_cast<FunctionDecl*>(d); !key.empty() && d->kind == NodeKind::FunctionDecl && !f->params.empty() &&
                                                         f->name.parts.size() == 1 && f->name.last().symbol != UINT32_MAX)
              macroNamespaceFunctions.insert(key + std::string(symbols.name(f->name.last().symbol)));
          // (functions of the program like any other: gmpxx.h's `__GMP_DEFINE_UNARY_FUNCTION(abs, __gmp_abs_function)`, whose
          // abs a bare call names. Those of the global namespace ScopeNames leave out)
          for (Decl* d : file.decls)
            if (auto* f = static_cast<FunctionDecl*>(d); d->kind == NodeKind::FunctionDecl && f->name.parts.size() == 1 &&
                                                         f->name.last().symbol != UINT32_MAX && f->name.last().special == 0)
            {
              const std::string name(symbols.name(f->name.last().symbol));
              namespaceFunctions.insert(key + name);
              if (key.empty())
                globalFunctionFiles[name].push_back(uint32_t(&in - inputs.data()));
            }
        }
      for (const std::string& key : namespaces)
        namespaceFiles[key].push_back(uint32_t(&in - inputs.data()));
      for (auto& [key, names] : own)
      {
        if (namespaces.count(key) || key == "(global)")
          for (const std::string& name : names)
            namespaceNameFiles[key + name].push_back(uint32_t(&in - inputs.data()));
        scopeNames[key].insert(names.begin(), names.end());
      }
      for (auto& [key, names] : ownTypes)
        scopeTypeNames[key].insert(names.begin(), names.end());
      collectClassBases(in.parsed->decls, "", symbols, global, classBases);
      // (a source file's are its own, private: FileConverter::usingDeclaredNames)
      if (std::string ext = in.path.extension().string(); !in.c && ext != ".cpp" && ext != ".cc")
        collectUsingDeclarationNames(in.parsed->decls, "", symbols, usingDeclarationNames);
      if (!in.c && in.tokens)
        collectUsingDeclarationTargets(in.parsed->decls, "", symbols, *in.tokens, uint32_t(&in - inputs.data()), usingDeclarationTargets);
      if (in.tokens)
        collectVariants(in.parsed->decls, "", *in.tokens, in.text, symbols, variants);
    }
  // The source files' constants of their own, and the functions that no other file declares (FileConverter::ownConstants,
  // ownFunctions).
  const std::set<const Decl*> ownConstants = collectOwnConstants(inputs, includedInputs, symbols, externMacros, std::move(externByMacros));
  std::set<const Decl*> ownFunctions =
    collectOwnFunctions(inputs, includedInputs, namespaceFunctionDecls, outOfTheirBlocks, namespaceNameFiles, globalFunctionFiles, scopeNames, symbols);
  collectHidingTypes(inputs, includedInputs, namespaceFiles, namespaceNameFiles, globalFunctionFiles, symbols, ownTypes);
  const std::set<const Decl*> foundByArgument = collectFoundByArgument(inputs, includedInputs, namespaceFunctionDecls, ownTypes, symbols);
  // The names of the program's functions that the library has functions of too (FileConverter::functionsNamedAsLibrarys).
  std::unordered_set<std::string> functionsNamedAsLibrarys;
  auto noteNamedAsLibrarys = [&](const std::string& qualified)
  {
    const size_t colons = qualified.rfind("::");
    const std::string name = colons == std::string::npos ? qualified : qualified.substr(colons + 2);
    const auto known = stdNames.find(name);
    const std::string_view inKpp = known == stdNames.end() ? std::string_view() : known->second;
    const size_t colonsInKpp = inKpp.rfind("::");
    // (std's functions begin with a small letter in kpp, `std::lowerBound`, its types with a capital one)
    if (cStandardLibraryName(name) || !posixHeadersOf(name).empty() || (colonsInKpp != std::string_view::npos && islower((unsigned char)inKpp[colonsInKpp + 2])))
      functionsNamedAsLibrarys.insert(name);
  };
  // (not a declaration of C's own function, `extern "C" int printf(const char*, ...);`, which is no other one beside it)
  auto ofCsLibrary = [&](const std::string& qualified, const std::vector<const FunctionDecl*>& functions)
  {
    const size_t colons = qualified.rfind("::");
    const std::string name = colons == std::string::npos ? qualified : qualified.substr(colons + 2);
    return (cStandardLibraryName(name) || !posixHeadersOf(name).empty()) &&
           std::all_of(functions.begin(), functions.end(), [](const FunctionDecl* f) { return (f->flags & DF_ExternC) != 0; });
  };
  for (const auto& [name, functions] : namespaceFunctionDecls)
    if (!ofCsLibrary(name, functions))
      noteNamedAsLibrarys(name);
  for (const auto& name : macroNamespaceFunctions)
    noteNamedAsLibrarys(name);
  const std::unordered_set<std::string> namesDeclaredAround = collectNamesDeclaredAround(namespaceNameFiles, globalFunctionFiles, usingDeclarationTargets);
  const PrivateNames privateNames = collectPrivateNames(inputs, namesDeclaredAround, ownTypes, ownConstants, symbols);
  DefinitionDefaults definitionDefaults;
  collectDefinitionDefaults(namespaceFunctionDecls, global, definitionDefaults);
  for (const DefinitionDefaults::Clash& clash : definitionDefaults.clashes)
  {
    auto lineOf = [](const Decl* d)
    {
      uint32_t offset = (*d->file->tokens)[d->token].offset;
      return unsigned(1 + std::count(d->file->text.begin(), d->file->text.begin() + std::min<size_t>(offset, d->file->text.size()), '\n'));
    };
    const FunctionDecl* f = clash.definition;
    const std::vector<Token>& toks = *f->file->tokens;
    auto [assign, end] = writtenDefaultIn(toks, f->params[clash.parameter]);
    uint32_t name = static_cast<const ParamDecl*>(f->params[clash.parameter])->name;
    std::string function = nameText(f->name, symbols), place;
    if (clash.other->file && clash.other->file->tokens)
      place = " (" + relativeTo(clash.other->file->path, rootKeys) + ":" + std::to_string(lineOf(clash.other)) + ")";
    fprintf(stderr, "%s:%u: error: %s's parameter %s defaults to `%s` at the definition alone: a C++ call in another file that leaves it out is of the name's other function%s, and kpp's one function has its default arguments in every file\n",
            f->file->path.c_str(), lineOf(f), function.c_str(), name != UINT32_MAX ? std::string(symbols.name(name)).c_str() : std::to_string(clash.parameter + 1).c_str(),
            std::string(f->file->text.substr(toks[assign + 1].offset, toks[end - 1].offset + toks[end - 1].length - toks[assign + 1].offset)).c_str(), place.c_str());
    ++convertErrors;
  }
  std::unordered_set<std::string> declaredAndInherited;
  addInheritedNames(scopeNames, classBases, false, &declaredAndInherited);
  addInheritedNames(scopeTypeNames, classBases, true);
  variants.inPlaceClasses.insert(macroInPlaceTakers.begin(), macroInPlaceTakers.end());
  resolveInPlaceAliases(variants);
  // The files that every translation unit reading a file reads in full before it (a source file: none): their
  // declarations are the file's too, as C++'s translation units have them, where the file includes none of them
  // (FileConverter::unitDeclares). Freestyle's geometry/SweepLine.h names `real`, namespace Freestyle's typedef in
  // system/Precision.h, which it does not include, and the one file that includes it includes Geom.h before it, which
  // does: taken for a translation unit of its own, which declares no Freestyle::real, its `real` after a Freestyle
  // header's `using namespace std;` was written std::real (until 2026-12-13, when std's complex functions became std's
  // names to the converter: 7 "'real' is a function, not a type").
  std::vector<std::vector<uint32_t>> readBeforeInEveryUnit(inputs.size());
  {
    const size_t words = (inputs.size() + 63) / 64;
    std::vector<std::vector<uint64_t>> before(inputs.size()); // (empty: read by no translation unit yet)
    std::vector<uint64_t> done(words);
    std::vector<char> started(inputs.size());
    // (a file is read in full once the files it includes are, depth first in the includes' order, each once)
    std::function<void(size_t)> read = [&](size_t k)
    {
      started[k] = 1;
      if (before[k].empty())
        before[k] = done;
      else
        for (size_t w = 0; w < words; ++w)
          before[k][w] &= done[w];
      for (size_t inc : includedInputs[k])
        if (!started[inc])
          read(inc);
      done[k / 64] |= uint64_t(1) << (k % 64);
    };
    for (size_t unit = 0; unit < inputs.size(); ++unit)
    {
      std::string ext = inputs[unit].path.extension().string();
      if (!inputs[unit].parsed || inputs[unit].parsed->isImported || inputs[unit].c ||
          !(ext == ".cpp" || ext == ".cc" || ext == ".cxx"))
        continue;
      std::fill(done.begin(), done.end(), 0);
      std::fill(started.begin(), started.end(), 0);
      read(unit);
    }
    for (size_t k = 0; k < inputs.size(); ++k)
      for (size_t w = 0; w < before[k].size(); ++w)
        if (before[k][w] != 0)
          for (size_t bit = 0; bit < 64; ++bit)
            if ((before[k][w] >> bit) & 1)
              readBeforeInEveryUnit[k].push_back(uint32_t(w * 64 + bit));
  }
  // (A source file's directives are its own, as C++'s translation unit has them: no other file finds a name through
  // them, and the file converter removes them, FileConverter::collectDirectiveRanges. A header's in a namespace are every
  // file's; a header's at file scope, which this collects none of, is private to it and its readers, below.)
  std::map<std::string, std::set<std::string>> writtenDirectives;
  std::set<std::string> namespaceAliases; // (the program's other names of namespaces, `namespace fs = std::filesystem;`, by their keys)
  std::map<const ConvertInput*, std::map<std::string, std::set<std::string>>> sourceDirectives, headerDirectives;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported)
    {
      std::string ext = in.path.extension().string();
      bool source = ext == ".cpp" || ext == ".cc" || ext == ".c";
      std::map<std::string, std::set<std::string>>& written = source ? sourceDirectives[&in] : headerDirectives[&in];
      collectNamespaceDirectives(in.parsed->decls, "", symbols, written);
      if (!source)
        for (const auto& [scope, names] : written)
          writtenDirectives[scope].insert(names.begin(), names.end());
      // (a namespace's alias, whose names are the namespace's: `using namespace OIIO;` after `namespace OIIO =
      // OpenImageIO;`. A key of scopeNames too, where all of the namespace's names are its inline namespaces'.)
      if (std::map<std::string, std::set<std::string>> aliases; !in.c && in.tokens)
      {
        collectNamespaceAliases(in.parsed->decls, "", *in.tokens, symbols, aliases);
        for (const auto& [scope, names] : aliases)
        {
          scopeNames[scope];
          namespaceAliases.insert(scope);
          namespaceFiles[scope].push_back(uint32_t(&in - inputs.data()));
          (source ? written : writtenDirectives)[scope].insert(names.begin(), names.end());
        }
      }
    }
  // (A namespace that a header writes and that declares no name of its own, only directives, has names too, those they
  // nominate: OpenEXR's `namespace Imf { using namespace Imf_3_4; }`. Until 2026-12-20 no directive of it was found: a
  // source file's `using namespace Imf;` in namespace blender stayed, for every file, and its `Header` was blender's
  // own, which the file never reads.)
  for (const auto& [scope, names] : writtenDirectives)
    scopeNames[scope];
  NamespaceDirectives namespaceDirectives = resolveNamespaceDirectives(writtenDirectives, namespaceFiles, inlineNamespaces);
  // (which files write each, for what C++'s translation units find through them)
  NamespaceDirectiveFiles namespaceDirectiveFiles;
  for (const auto* directives : {&headerDirectives, &sourceDirectives})
    for (const auto& [in, written] : *directives)
      if (!written.empty())
        for (const auto& [scope, keys] : resolveNamespaceDirectives(written, namespaceFiles, inlineNamespaces, &namespaceDirectives))
          for (const std::string& key : keys)
            namespaceDirectiveFiles[{scope, key}].push_back(uint32_t(in - inputs.data()));
  // What a header's `using namespace std;` or `using std::NAME;` outside functions and classes brings in, in the header
  // and in every file that includes it, directly or not, as C++'s translation units have it (FileConverter::stdFoundBare;
  // a source file's are its own: FileConverter::collectStdDirectiveRanges, stdUsingNames). And in the files an includer
  // includes after it, and the files those include, which C++'s translation unit reads after the header, where every
  // translation unit that reads such a file reads the header before it: Eigen's module header Eigen/Core includes
  // util/Meta.h, whose namespace internal has `using std::true_type;`, before Core/CoreEvaluators.h, which names
  // `internal::true_type` and includes nothing of its own (until 2026-12-13 those names were not std's there, 39 "not
  // declared" of Eigen's conversion). Not Blender's mathutils.hh, which some of Freestyle's files read after a header's
  // `using namespace std;` and the other files that include it without one: there its BASE_MATH_MEMBERS's member `data`
  // was written `std::data`, and its 121 uses "no member".
  // A header's using-directive in a namespace naming another of the program's reaches the same files (C++ finds its
  // names in the header's later blocks of the namespace and the files read after it), and kpp's one program has it in
  // every file: the files it does not reach get it as one of their leakedDirectives (FileConverter::leakedDirectiveFinding).
  // The files it reaches get it as one of their readDirectives, the header's own block after it aside, which its own
  // conversion reads (FileConverter::hiddenDirectiveFinding): there kpp may find another file's declaration of a name
  // before the directive's, which C++'s translation unit does not see.
  // A header's using-directive or using-declaration at file scope is written private (FileConverter::collectDirectiveRanges,
  // convertDecls), and the files it reaches write it private too, at their start (fileScopeDirectives, fileScopeUsings):
  // kept global, it was the whole program's. ThorVG's tvgCommon.h says `using namespace tvg;`, and with it in Blender,
  // files that never read it found tvg's Matrix beside Eigen's (161 errors of kpp's check in ThorVG's files, 38 in
  // Blender's), and a global function of a name tvg declares took tvg's overloads beside it, silently.
  std::map<const ConvertInput*, std::vector<StdNamesFound>> headerStdNames;
  std::map<const ConvertInput*, std::vector<std::pair<std::string, std::string>>> leakedDirectives, readDirectives;
  std::map<const ConvertInput*, std::vector<std::string>> fileScopeDirectives, fileScopeUsings;
  {
    std::vector<std::vector<size_t>> includersOf(inputs.size());
    for (size_t k = 0; k < inputs.size(); ++k)
      for (size_t header : includedInputs[k])
        if (header != k)
          includersOf[header].push_back(k);
    struct StdReach
    {
      size_t header;
      std::vector<StdNamesFound> found;
      std::vector<std::pair<std::string, std::string>> directives; // (the namespace each is written in, the one it names)
      std::vector<std::pair<std::string, std::string>> all;        // (those and the ones whose names are found at the global level)
      std::vector<std::string> fileScope; // (the ScopeNames keys its directives at file scope name, written private)
      std::vector<std::string> usings;    // (its using-declarations at file scope, as written: `lib::scale`, written private)
      std::vector<size_t> files; // (the header and its includers)
      std::vector<size_t> later; // (the files read after it, kept where no translation unit reads one before it: below)
    };
    std::vector<StdReach> reaches;
    auto isHeader = [&](size_t h)
    {
      std::string ext = inputs[h].path.extension().string();
      return inputs[h].parsed && !inputs[h].parsed->isImported && !inputs[h].c && ext != ".cpp" && ext != ".cc" && ext != ".cxx";
    };
    std::vector<StdNamesFound> everyHeaders;
    for (size_t h = 0; h < inputs.size(); ++h)
      if (isHeader(h))
        collectStdNamesFound(inputs[h].parsed->decls, "", symbols, everyHeaders);
    const ScopeNames passedOn = passedOnStdNames(usingDeclarationTargets, everyHeaders, scopeNames);
    // (a source file's own in its namespaces, for its names qualified with them: `text::string` after `namespace text { using
    // std::string; }`, until 2026-12-29 as written, "not declared"; an unnamed one's are found in the whole file, but where
    // the program has a global of the name)
    for (size_t k = 0; k < inputs.size(); ++k)
      if (inputs[k].parsed && !inputs[k].parsed->isImported && !inputs[k].c && !isHeader(k))
      {
        std::vector<StdNamesFound> own;
        collectStdNamesFound(inputs[k].parsed->decls, "", symbols, own, &passedOn);
        std::erase_if(own, [](const StdNamesFound& f) { return f.key.empty(); });
        for (StdNamesFound& f : own)
          if (f.key == "::")
          {
            f.key.clear();
            f.visible.clear();
            if (auto globals = scopeNames.find("(global)"); globals != scopeNames.end())
              std::erase_if(f.names, [&](const std::string& name) { return globals->second.count(name) != 0; });
          }
        if (!own.empty())
          headerStdNames[&inputs[k]] = std::move(own);
      }
    // The namespaces that the using-directives at file scope of a header and of those it includes, directly or not, name:
    // through them a directive after them may find its own (namespaceNominated). Each header's once asked.
    std::map<size_t, std::vector<std::string>> fileScopeKeys;
    std::function<const std::vector<std::string>&(size_t)> fileScopeKeysOf;
    // The namespace that a header's using-directive at file scope names; of std's only one that stays (keptNamespaceOfStd). own:
    // those before it in the header.
    auto fileScopeNamespace = [&](size_t h, const UsingDirectiveDecl* d, const std::vector<std::string>& own) -> std::string
    {
      const std::string name = nameText(d->name, symbols);
      const std::string_view bare = std::string_view(name).substr(name.compare(0, 2, "::") == 0 ? 2 : 0);
      if (bare == "std" || bare.compare(0, 5, "std::") == 0)
        return keptNamespaceOfStd(bare) ? std::string(bare) + "::" : std::string();
      std::vector<std::pair<std::string, std::string>> directives;
      auto see = [&](const std::vector<std::string>& keys)
      {
        for (const std::string& key : keys)
          directives.push_back({std::string(), key});
      };
      see(own);
      for (size_t inc : includedInputs[h])
        see(fileScopeKeysOf(inc));
      return namespaceNominated(name, std::string(), std::move(directives), {&namespaceDirectives}, inlineNamespaces,
                                [&](const std::string& k) { return k.compare(0, 2, "::") != 0 && namespaceFiles.count(k) != 0; });
    };
    // A using-declaration at file scope as written, `lib::scale`, as FileConverter::privateUsingName takes them: not std's, an
    // operator's or an enumeration's ("").
    auto fileScopeUsing = [&](const Decl* d) -> std::string
    {
      const auto* u = static_cast<const UsingNameDecl*>(d);
      size_t first = !u->name.parts.empty() && u->name.parts[0].symbol == UINT32_MAX ? 1 : 0;
      if ((u->flags & DF_ExternC) || u->isEnum || u->isPack || u->name.parts.size() < first + 2 || u->name.parts[first].symbol == UINT32_MAX ||
          symbols.name(u->name.parts[first].symbol) == "std" || u->name.last().special != 0 || u->name.last().symbol == UINT32_MAX)
        return std::string();
      return nameText(u->name, symbols);
    };
    fileScopeKeysOf = [&](size_t h) -> const std::vector<std::string>&
    {
      auto [known, first] = fileScopeKeys.try_emplace(h); // (a header that includes itself in a circle: what is known so far)
      std::vector<std::string>& keys = known->second;
      if (!first || !isHeader(h))
        return keys;
      for (Decl* d : inputs[h].parsed->decls)
        if (d->kind == NodeKind::UsingDirectiveDecl)
          if (const std::string key = fileScopeNamespace(h, static_cast<UsingDirectiveDecl*>(d), keys); !key.empty())
            keys.push_back(key);
      for (size_t inc : includedInputs[h])
        for (const std::string& key : fileScopeKeysOf(inc))
          if (std::find(keys.begin(), keys.end(), key) == keys.end())
            keys.push_back(key);
      return keys;
    };
    for (size_t h = 0; h < inputs.size(); ++h)
    {
      if (!isHeader(h))
        continue;
      StdReach reach;
      reach.header = h;
      collectStdNamesFound(inputs[h].parsed->decls, "", symbols, reach.found, &passedOn);
      // (a directive whose names are found at the global namespace's level, Eigen's of quadriflow's headers, hides no
      // global name there: kpp finds both, and C++'s overload resolution or ambiguity is kpp's)
      if (auto own = headerDirectives.find(&inputs[h]); own != headerDirectives.end())
        for (const auto& [scope, keys] : resolveNamespaceDirectives(own->second, namespaceFiles, inlineNamespaces, &namespaceDirectives))
          for (const std::string& key : keys)
          {
            reach.all.push_back({scope, key});
            if (!namespaceAroundBoth(scope, key).empty())
              reach.directives.push_back({scope, key});
          }
      for (Decl* d : inputs[h].parsed->decls)
        if (d->kind == NodeKind::UsingDirectiveDecl)
        {
          if (const std::string key = fileScopeNamespace(h, static_cast<UsingDirectiveDecl*>(d), reach.fileScope);
              !key.empty() && std::find(reach.fileScope.begin(), reach.fileScope.end(), key) == reach.fileScope.end())
            reach.fileScope.push_back(key);
        }
        else if (d->kind == NodeKind::UsingNameDecl)
        {
          if (std::string text = fileScopeUsing(d); !text.empty() && std::find(reach.usings.begin(), reach.usings.end(), text) == reach.usings.end())
            reach.usings.push_back(text);
        }
      if (reach.found.empty() && reach.all.empty() && reach.fileScope.empty() && reach.usings.empty())
        continue;
      std::vector<size_t>& files = reach.files;
      files.push_back(h);
      std::vector<bool> listed(inputs.size(), false);
      listed[h] = true;
      for (size_t at = 0; at < files.size(); ++at)
        for (size_t k : includersOf[files[at]])
          if (!listed[k])
          {
            listed[k] = true;
            files.push_back(k);
          }
      const std::vector<bool> chain = listed; // (the header and its includers)
      for (size_t at = 1; at < files.size(); ++at)
      {
        bool after = false;
        for (size_t later : includedInputs[files[at]])
          if (!after)
            after = chain[later];
          else if (!listed[later])
          {
            size_t from = reach.later.size();
            listed[later] = true;
            reach.later.push_back(later);
            for (; from < reach.later.size(); ++from)
              for (size_t inc : includedInputs[reach.later[from]])
                if (!listed[inc])
                {
                  listed[inc] = true;
                  reach.later.push_back(inc);
                }
          }
      }
      reaches.push_back(std::move(reach));
    }
    // (each translation unit's files in the order it first reads them, depth first in the includes' order: a file read
    // after the header by one of them and before it, or without it, by another loses the header's names)
    std::vector<std::vector<size_t>> laterOf(inputs.size()); // (a file: the reaches it is read after)
    for (size_t r = 0; r < reaches.size(); ++r)
      for (size_t k : reaches[r].later)
        laterOf[k].push_back(r);
    std::set<std::pair<size_t, size_t>> readBefore; // (reach, file)
    if (std::any_of(reaches.begin(), reaches.end(), [](const StdReach& r) { return !r.later.empty(); }))
    {
      std::vector<int> position(inputs.size(), -1);
      std::vector<size_t> order;
      std::function<void(size_t)> read = [&](size_t k)
      {
        position[k] = int(order.size());
        order.push_back(k);
        for (size_t inc : includedInputs[k])
          if (position[inc] < 0)
            read(inc);
      };
      for (size_t unit = 0; unit < inputs.size(); ++unit)
      {
        std::string ext = inputs[unit].path.extension().string();
        if (inputs[unit].c || !(ext == ".cpp" || ext == ".cc" || ext == ".cxx"))
          continue;
        order.clear();
        read(unit);
        for (size_t k : order)
          for (size_t r : laterOf[k])
            if (int header = position[reaches[r].header]; header < 0 || header > position[k])
              readBefore.insert({r, k});
        for (size_t k : order)
          position[k] = -1;
      }
    }
    std::set<std::pair<std::string, std::string>> directives;      // (every header's)
    std::vector<std::set<std::pair<std::string, std::string>>> read(inputs.size()); // (those each file's translation units read)
    std::vector<std::set<std::pair<std::string, std::string>>> readAll(inputs.size()); // (and at the global level, not the file's own)
    for (size_t r = 0; r < reaches.size(); ++r)
    {
      std::vector<size_t> files = reaches[r].files;
      for (size_t k : reaches[r].later)
        if (!readBefore.count({r, k}))
          files.push_back(k);
      directives.insert(reaches[r].directives.begin(), reaches[r].directives.end());
      for (size_t k : files)
      {
        read[k].insert(reaches[r].directives.begin(), reaches[r].directives.end());
        if (k != reaches[r].header)
        {
          readAll[k].insert(reaches[r].all.begin(), reaches[r].all.end());
          for (const std::string& key : reaches[r].fileScope)
            if (std::vector<std::string>& keys = fileScopeDirectives[&inputs[k]]; std::find(keys.begin(), keys.end(), key) == keys.end())
              keys.push_back(key);
          for (const std::string& text : reaches[r].usings)
            if (std::vector<std::string>& texts = fileScopeUsings[&inputs[k]]; std::find(texts.begin(), texts.end(), text) == texts.end())
              texts.push_back(text);
        }
      }
      if (reaches[r].found.empty())
        continue;
      for (size_t k : files)
      {
        std::vector<StdNamesFound>& reached = headerStdNames[&inputs[k]];
        for (const StdNamesFound& f : reaches[r].found)
        {
          auto same = std::find_if(reached.begin(), reached.end(), [&](const StdNamesFound& known) { return known.key == f.key; });
          if (same == reached.end())
            reached.push_back(f);
          else
          {
            same->all = same->all || f.all;
            same->names.insert(f.names.begin(), f.names.end());
          }
        }
      }
    }
    // A source file's using-directives and using-declarations at file scope reach the files that it includes after them, and
    // those these include, as C++'s translation unit reads them (DisplaceMeshTool.cpp says `using namespace UE::Geometry;`
    // and, at its end, `#include "Tests/DisplaceMeshTool_Tests.inl"`, which names UE::Geometry's FIndex3i bare): such a file
    // writes them private at its start too, where every translation unit that reads it has them before it.
    {
      struct Brought
      {
        size_t at; // (where its line starts)
        bool directive;
        std::string text; // (the ScopeNames key of the namespace, or the using-declaration as written)
        auto operator<=>(const Brought&) const = default;
      };
      auto isSource = [&](size_t k)
      {
        std::string ext = inputs[k].path.extension().string();
        return inputs[k].parsed && !inputs[k].parsed->isImported && !inputs[k].c && (ext == ".cpp" || ext == ".cc" || ext == ".cxx");
      };
      std::map<size_t, std::vector<Brought>> broughtBy; // (each source file that includes a file after one of them)
      for (size_t unit = 0; unit < inputs.size(); ++unit)
        if (isSource(unit) && inputs[unit].tokens && !includedAt[unit].empty())
        {
          size_t last = 0;
          for (const auto& [header, at] : includedAt[unit])
            last = std::max(last, at);
          std::vector<Brought> brought;
          std::vector<std::string> own;
          for (Decl* d : inputs[unit].parsed->decls)
            if ((d->kind == NodeKind::UsingDirectiveDecl || d->kind == NodeKind::UsingNameDecl) && (*inputs[unit].tokens)[d->token].offset < last)
            {
              if (d->kind == NodeKind::UsingNameDecl)
              {
                // (one that the source file writes for the whole program is found as it stands: headerSharedNames)
                auto shared = headerSharedNames.find(&inputs[unit]);
                if (std::string text = fileScopeUsing(d);
                    !text.empty() && (shared == headerSharedNames.end() || !shared->second.count(std::string(symbols.name(static_cast<UsingNameDecl*>(d)->name.last().symbol)))))
                  brought.push_back({(*inputs[unit].tokens)[d->token].offset, false, text});
              }
              else if (const std::string key = fileScopeNamespace(unit, static_cast<UsingDirectiveDecl*>(d), own); !key.empty())
              {
                own.push_back(key);
                brought.push_back({(*inputs[unit].tokens)[d->token].offset, true, key});
              }
            }
          if (!brought.empty())
            broughtBy.emplace(unit, std::move(brought));
        }
      std::map<size_t, std::set<std::pair<bool, std::string>>> inEveryUnit; // (each file that one of those reads: what all of them bring it)
      for (const auto& [unit, brought] : broughtBy)
      {
        std::vector<bool> seen(inputs.size(), false);
        seen[unit] = true;
        std::function<void(size_t, size_t)> read = [&](size_t k, size_t at)
        {
          seen[k] = true;
          std::set<std::pair<bool, std::string>> here;
          for (const Brought& b : brought)
            if (b.at < at)
              here.insert({b.directive, b.text});
          if (auto [known, first] = inEveryUnit.try_emplace(k, here); !first)
            std::erase_if(known->second, [&](const auto& b) { return !here.count(b); });
          for (size_t inc : includedInputs[k])
            if (!seen[inc])
              read(inc, at);
        };
        for (size_t inc : includedInputs[unit])
          if (!seen[inc])
            read(inc, includedAt[unit].count(inc) ? includedAt[unit].at(inc) : 0);
      }
      for (const auto& [k, brought] : inEveryUnit)
      {
        if (brought.empty() || !inputs[k].parsed || inputs[k].parsed->isImported || inputs[k].c)
          continue;
        // (a translation unit that reads it and brings none, the file itself where it is one)
        std::vector<size_t> readers = {k};
        std::vector<bool> listed(inputs.size(), false);
        listed[k] = true;
        bool alone = true;
        for (size_t at = 0; alone && at < readers.size(); ++at)
        {
          alone = !isSource(readers[at]) || broughtBy.count(readers[at]);
          if (!isSource(readers[at]) || readers[at] == k)
            for (size_t by : includersOf[readers[at]])
              if (!listed[by])
              {
                listed[by] = true;
                readers.push_back(by);
              }
        }
        if (!alone)
          continue;
        for (const auto& [directive, text] : brought)
          if (std::vector<std::string>& list = (directive ? fileScopeDirectives : fileScopeUsings)[&inputs[k]]; std::find(list.begin(), list.end(), text) == list.end())
            list.push_back(text);
      }
    }
    // (a source file and its own header, Foo.cpp beside Foo.h, are one file in kpp: what the header writes private, of its
    // own or as a reader, the source does not write again; Unreal's files wrote `private using namespace
    // OutputDeviceColor;` twice)
    {
      auto stem = [&](size_t k) { return std::filesystem::path(inputs[k].path).replace_extension().generic_string(); };
      std::map<std::string, size_t> headerOf;
      for (size_t h = 0; h < inputs.size(); ++h)
      {
        std::string ext = inputs[h].path.extension().string();
        if (inputs[h].parsed && !inputs[h].parsed->isImported && !inputs[h].c && ext != ".cpp" && ext != ".cc" && ext != ".cxx")
          headerOf.emplace(stem(h), h);
      }
      std::map<size_t, const StdReach*> reachOf;
      for (const StdReach& r : reaches)
        reachOf[r.header] = &r;
      for (auto& [file, list] : fileScopeDirectives)
        if (auto h = headerOf.find(stem(size_t(file - inputs.data()))); h != headerOf.end() && &inputs[h->second] != file)
        {
          std::vector<std::string> has;
          if (auto read = fileScopeDirectives.find(&inputs[h->second]); read != fileScopeDirectives.end())
            has = read->second;
          if (auto own = reachOf.find(h->second); own != reachOf.end())
            has.insert(has.end(), own->second->fileScope.begin(), own->second->fileScope.end());
          std::erase_if(list, [&](const std::string& key) { return std::find(has.begin(), has.end(), key) != has.end(); });
        }
      for (auto& [file, list] : fileScopeUsings)
        if (auto h = headerOf.find(stem(size_t(file - inputs.data()))); h != headerOf.end() && &inputs[h->second] != file)
        {
          std::vector<std::string> has;
          if (auto read = fileScopeUsings.find(&inputs[h->second]); read != fileScopeUsings.end())
            has = read->second;
          if (auto own = reachOf.find(h->second); own != reachOf.end())
            has.insert(has.end(), own->second->usings.begin(), own->second->usings.end());
          std::erase_if(list, [&](const std::string& text) { return std::find(has.begin(), has.end(), text) != has.end(); });
        }
    }
    if (!directives.empty())
      for (size_t k = 0; k < inputs.size(); ++k)
        if (inputs[k].parsed && !inputs[k].parsed->isImported && !inputs[k].c)
          for (const auto& directive : directives)
            if (!read[k].count(directive))
              leakedDirectives[&inputs[k]].push_back(directive);
    for (size_t k = 0; k < inputs.size(); ++k)
      if (!readAll[k].empty() && inputs[k].parsed && !inputs[k].parsed->isImported && !inputs[k].c)
        readDirectives[&inputs[k]].assign(readAll[k].begin(), readAll[k].end());
  }
  // The names that two of the program's namespaces have (Blender's blender::ed::animrig, which editors/animation's own files
  // declare, beside blender::animrig), or a namespace and a type in one: kpp, which sees every file's, may find another of them
  // than C++ does (FileConverter::namespaceAsTranslationUnitFinds).
  std::unordered_set<std::string> sharedNamespaceNames;
  {
    std::unordered_set<std::string> namespaceNames;
    for (const auto& [key, files] : namespaceFiles)
    {
      const size_t cut = key.size() < 3 ? std::string::npos : key.rfind("::", key.size() - 3);
      std::string name = key.size() < 3 ? std::string() : cut == std::string::npos ? key.substr(0, key.size() - 2) : key.substr(cut + 2, key.size() - cut - 4);
      if (!namespaceNames.insert(name).second)
        sharedNamespaceNames.insert(std::move(name));
    }
    for (const auto& [scope, names] : scopeTypeNames)
      if (const bool global = scope == "(global)"; global || namespaceFiles.count(scope))
        for (const std::string& name : names)
          if (namespaceNames.count(name) && !namespaceFiles.count((global ? std::string() : scope) + name + "::"))
            sharedNamespaceNames.insert(name);
  }
  collectAnonymousVariants(inputs, symbols, scopeNames, namespaceDirectives, leakedDirectives, usingDeclarationTargets, namespaceNameFiles,
                           includedInputs, readBeforeInEveryUnit, variants);
  // The .cpp files' namespace-scope aliases whose names another file declares as an alias too
  // (Cliff.cpp's and CliffPrototype.cpp's `using CO = CliffOrientation;`, EntityPrototypeFlags'
  // and ItemPrototypeFlags' different FlagPairTypes, the rocket silo's MyBinder beside 140
  // function-local ones): each gets its file's name after it, where the name finds it (fileAliasScopes).
  std::vector<AliasDeclaration> aliases;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported)
      collectAliases(in.parsed->decls, &in, true, "", symbols, aliases);
  std::map<std::string, std::set<const void*>> aliasFiles;
  for (const AliasDeclaration& a : aliases)
    aliasFiles[a.name].insert(a.file);
  // (or as another file's class or enumeration at a namespace's scope: Blender's bmo_smooth_laplacian.cc's `using
  // LaplacianSystem = BLaplacianSystem;` in namespace blender, beside meshlaplacian.h's and meshlaplacian.cc's `struct
  // LaplacianSystem` there, 89 errors of kpp's check of its conversion)
  std::map<std::string, std::set<const void*>> typeFiles;
  {
    auto collectTypes = [&](auto& self, Span<Decl*> decls, const ConvertInput& in) -> void
    {
      for (Decl* d : decls)
      {
        const QualifiedName* name = d->kind == NodeKind::ClassDecl  ? &static_cast<ClassDecl*>(d)->name
                                    : d->kind == NodeKind::EnumDecl ? &static_cast<EnumDecl*>(d)->name
                                                                    : nullptr;
        if (d->kind == NodeKind::NamespaceDecl)
          self(self, static_cast<NamespaceDecl*>(d)->decls, in);
        else if (name && name->parts.size() == 1 && name->last().symbol != UINT32_MAX)
          typeFiles[std::string(symbols.name(name->last().symbol))].insert(&in);
      }
    };
    for (const ConvertInput& in : inputs)
      if (in.parsed && !in.parsed->isImported)
        collectTypes(collectTypes, in.parsed->decls, in);
  }
  // (not a C file's typedef, of the tag's other namespace, nor one of a file that declares a class of the name too, its
  // `typedef struct Link Link;`)
  auto typeOfAnotherFile = [&](const AliasDeclaration& a)
  {
    auto files = typeFiles.find(a.name);
    return !static_cast<const ConvertInput*>(a.file)->c && files != typeFiles.end() && !files->second.count(a.file);
  };
  std::map<const void*, std::map<std::string, std::string>> fileAliasRenames;
  std::map<const void*, std::map<std::string, std::set<std::string>>> fileAliasScopes;
  for (const AliasDeclaration& a : aliases)
  {
    const ConvertInput& in = *static_cast<const ConvertInput*>(a.file);
    std::string ext = in.path.extension().string();
    if (!a.namespaceScope || (ext != ".cpp" && ext != ".cc" && ext != ".c") || (aliasFiles[a.name].size() < 2 && !typeOfAnotherFile(a)))
      continue;
    std::string stem;
    for (char c : in.path.stem().string())
      if (isIdentChar(c))
        stem += c;
    fileAliasRenames[a.file][a.name] = a.name + "Of" + stem;
    fileAliasScopes[a.file][a.name].insert(a.scope);
  }
  // A source file's static function named as one of the library's free functions (ltablib.c's
  // `static int sort (lua_State *L)`, beside the library's sort): file-local in C and C++, a
  // program-wide name in kpp, which the library's has already, so it gets its file's name after it.
  std::map<std::string, std::vector<std::pair<size_t, size_t>>> libraryCounts;
  std::set<std::string> libraryNames = libraryFunctionNames(libraryDir, &libraryCounts);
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
  // C: and a .c file's static function named as a function one of the library's headers declares, which the file does
  // not read (OpenSSL's ml_kem.c `static uint16_t reduce_once(uint16_t x)`, and ml_dsa_local.h's `static inline uint32_t
  // reduce_once(uint32_t x)`, which ml_dsa's files include): C compiles each in its own translation units, kpp finds both
  // for the file's calls, its private function and the header's, global ("ambiguous", 14 errors of kpp's check of
  // OpenSSL's conversion). It gets its file's name after it too. (A header the file reads declares the file's own
  // function, as C has it there: `static int f(void);` before the file's definition.)
  {
    std::map<std::string, std::vector<size_t>> headerFunctions; // a name -> the headers that declare a function of it
    for (size_t k = 0; k < inputs.size(); ++k)
      if (inputs[k].c && inputs[k].parsed && reached[k] && inputs[k].path.extension() != ".c" && !cInterfaceInputs.count(k))
        for (Decl* d : inputs[k].parsed->decls)
          if (d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->name.parts.size() == 1 &&
              static_cast<FunctionDecl*>(d)->name.last().symbol != UINT32_MAX)
            headerFunctions[std::string(symbols.name(static_cast<FunctionDecl*>(d)->name.last().symbol))].push_back(k);
    for (size_t k = 0; k < inputs.size() && !headerFunctions.empty(); ++k)
    {
      const ConvertInput& in = inputs[k];
      if (!in.c || !in.parsed || !reached[k] || in.path.extension() != ".c")
        continue;
      for (Decl* d : in.parsed->decls)
      {
        auto* f = static_cast<FunctionDecl*>(d);
        if (d->kind != NodeKind::FunctionDecl || !(d->flags & DF_Static) || f->name.parts.size() != 1 ||
            f->name.last().symbol == UINT32_MAX)
          continue;
        std::string name(symbols.name(f->name.last().symbol));
        auto headers = headerFunctions.find(name);
        if (headers == headerFunctions.end() || fileAliasRenames[&in].count(name))
          continue;
        const std::vector<std::set<size_t>>& reads = cReadsOf();
        if (std::any_of(headers->second.begin(), headers->second.end(), [&](size_t h) { return reads[k].count(h) != 0; }))
          continue;
        std::string stem;
        for (char c : in.path.stem().string())
          if (isIdentChar(c))
            stem += c;
        fileAliasRenames[&in][name] = name + "Of" + stem;
      }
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
  // The names of the program's functions that an argument may find (FileConverter::argumentFunctionNames): those that a
  // namespace declares, or a class as a friend, with a parameter of a class or an enumeration of the program's, or of a
  // class template of std's, whose arguments' namespaces C++ looks in too. With each where: the namespaces' ScopeNames keys,
  // `::` the global one, and "" for a class.
  std::map<std::string, std::set<std::string>> argumentFunctionNames;
  {
    auto takesClass = [&](const FunctionDecl* f)
    {
      return std::any_of(f->params.begin(), f->params.end(), [&](const Decl* p)
      {
        const Type* t = p && p->kind == NodeKind::ParamDecl ? static_cast<const ParamDecl*>(p)->type : nullptr;
        for (int depth = 0; t && depth < 16; ++depth)
          switch (t->kind)
          {
            case NodeKind::ConstType: t = static_cast<const ConstType*>(t)->inner; break;
            case NodeKind::LRefType: t = static_cast<const LRefType*>(t)->referenced; break;
            case NodeKind::RRefType: t = static_cast<const RRefType*>(t)->referenced; break;
            case NodeKind::PointerType: t = static_cast<const PointerType*>(t)->pointee; break;
            case NodeKind::ArrayType: t = static_cast<const ArrayType*>(t)->element; break;
            case NodeKind::NamedType:
            {
              auto* named = static_cast<const NamedType*>(t);
              const Decl* d = global.throughUsing(named->resolved);
              if (!d)
                return std::any_of(named->name.parts.begin(), named->name.parts.end(), [](const NamePart& part) { return !part.templateArgs.empty(); });
              if (d->kind == NodeKind::UsingAliasDecl)
                t = static_cast<const UsingAliasDecl*>(d)->type;
              else if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
                t = static_cast<const VariableDecl*>(d)->type;
              else
                return d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl;
              break;
            }
            default: return false;
          }
        return false;
      });
    };
    auto add = [&](const std::string& qualified)
    {
      const std::string name = lastComponent(qualified);
      const std::string space = qualified.substr(0, qualified.size() - name.size());
      argumentFunctionNames[name].insert(space.empty() ? "::" : space);
    };
    for (const auto& [name, declarations] : namespaceFunctionDecls)
      if (std::any_of(declarations.begin(), declarations.end(), takesClass))
        add(name);
    for (const std::string& name : macroNamespaceFunctions)
      add(name);
    for (const auto& [name, declarations] : classesByName)
      for (const Decl* c : declarations)
        if (c->kind == NodeKind::ClassDecl)
          for (const Decl* m : static_cast<const ClassDecl*>(c)->members)
            if (auto* f = static_cast<const FunctionDecl*>(m); m && m->kind == NodeKind::FunctionDecl && (m->flags & DF_Friend) && !f->name.empty() &&
                                                               f->name.last().special == 0 && f->name.last().symbol != UINT32_MAX && takesClass(f))
              argumentFunctionNames[std::string(symbols.name(f->name.last().symbol))].insert("");
  }
  // The program's functions that have the name of one of the library's which C++'s std has none of: those with a capital
  // in the name, and a few more (FileConverter::libraryNamesakes).
  std::map<std::string, LibraryNamesake> libraryNamesakes;
  {
    static const std::set<std::string> lowerCase = {"address", "binary",  "columns",  "compare",    "huge",
                                                   "octal",   "pointer", "relocate", "significant"};
    for (const auto& [qualified, declarations] : namespaceFunctionDecls)
    {
      const std::string name = lastComponent(qualified);
      auto counts = libraryCounts.find(name);
      if (counts == libraryCounts.end() ||
          (!lowerCase.count(name) && std::none_of(name.begin(), name.end(), [](unsigned char c) { return isupper(c) != 0; })))
        continue;
      const std::string space = qualified.substr(0, qualified.size() - name.size());
      LibraryNamesake& own = libraryNamesakes.try_emplace(name, LibraryNamesake{space, counts->second}).first->second;
      own.several = own.several || own.space != space;
    }
    auto noteOther = [&](const std::string& name)
    {
      if (auto own = libraryNamesakes.find(name); own != libraryNamesakes.end())
        own->second.several = true;
    };
    for (const std::string& name : macroNamespaceFunctions)
      noteOther(lastComponent(name));
    // (a friend that its class defines, which only an argument finds)
    for (const auto& [name, declarations] : classesByName)
      for (const Decl* c : declarations)
        if (c->kind == NodeKind::ClassDecl && !libraryNamesakes.empty())
          for (const Decl* m : static_cast<const ClassDecl*>(c)->members)
            if (auto* f = static_cast<const FunctionDecl*>(m);
                m && m->kind == NodeKind::FunctionDecl && (m->flags & DF_Friend) && f->body && !f->name.empty() &&
                f->name.last().special == 0 && f->name.last().symbol != UINT32_MAX)
              noteOther(std::string(symbols.name(f->name.last().symbol)));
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
  std::map<const Decl*, std::string> fmtFormatAsMembers; // (the format_as functions' classes: below)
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
    std::vector<const FunctionDecl*> formatAs;        // (the program's format_as functions: below)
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
        else if (auto* fn = static_cast<FunctionDecl*>(d);
                 d->kind == NodeKind::FunctionDecl && !d->isTemplate && fn->returnType && fn->params.size() == 1 &&
                 fn->name.parts.size() == 1 && fn->name.last().special == 0 && fn->name.last().symbol != UINT32_MAX &&
                 symbols.name(fn->name.last().symbol) == "format_as" && (!d->parent || d->parent->kind == NodeKind::NamespaceDecl))
          formatAs.push_back(fn);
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
    // {fmt}'s format_as of a program's class (Blender's `std::string_view format_as(StringRef str)`), which {fmt} finds
    // by the namespace of the value's class, is that class's text too: `void appendTo(std::String &out) const { out <<
    // format_as(*this); }`, after the class's last public member. A class of the function's namespace that a public
    // constructor of that class takes, not explicit, gets `out << format_as(StringRef(*this))`, as {fmt}'s call converts
    // it (Blender's StringRefNull, "implicitly also"), unless it has a format_as of its own, which C++ prefers. The value
    // is a text, or a number but a floating one (whose {} the library writes as its shortest text, not always {fmt}'s),
    // which kpp's text writes as {fmt} does; a class with an appendTo of its own or a formatter's gets none, and
    // printing it stays the error it was ("has no appendTo"), as one of a value of any other type does.
    {
      std::set<const ClassDecl*> programClasses(classes.begin(), classes.end());
      auto classOf = [&](const Type* t) -> const ClassDecl*
      {
        if (t && t->kind == NodeKind::LRefType)
        {
          t = static_cast<const LRefType*>(t)->referenced; // (a reference to const: {fmt}'s value is const)
          if (!t || t->kind != NodeKind::ConstType)
            return nullptr;
        }
        for (int depth = 0; t && depth < 8; ++depth)
        {
          while (t && t->kind == NodeKind::ConstType)
            t = static_cast<const ConstType*>(t)->inner;
          if (!t || t->kind != NodeKind::NamedType)
            return nullptr;
          auto* n = static_cast<const NamedType*>(t);
          Decl* d = n->resolved;
          if (!d || n->name.empty() || n->name.last().hasTemplateArgs)
            return nullptr;
          if (d->kind == NodeKind::UsingAliasDecl && d->templateParams.empty())
            t = static_cast<UsingAliasDecl*>(d)->type;
          else if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
            t = static_cast<VariableDecl*>(d)->type;
          else
          {
            Decl* def = d->kind == NodeKind::ClassDecl && !d->isTemplate ? global.definitionOf(d) : nullptr;
            return def && def->kind == NodeKind::ClassDecl && programClasses.count(static_cast<ClassDecl*>(def))
                     ? static_cast<ClassDecl*>(def)
                     : nullptr;
          }
        }
        return nullptr;
      };
      auto namespaceOf = [&](const Decl* d)
      {
        Decl* p = d->parent;
        while (p && p->kind != NodeKind::NamespaceDecl)
          p = p->parent;
        return p ? global.qualifiedName(p) : std::string();
      };
      auto floating = [](const Type* t)
      {
        while (t && t->kind == NodeKind::ConstType)
          t = static_cast<const ConstType*>(t)->inner;
        return t && t->kind == NodeKind::BuiltinType &&
               (static_cast<const BuiltinType*>(t)->keyword == Kw::float_ || static_cast<const BuiltinType*>(t)->keyword == Kw::double_);
      };
      auto isPublic = [](const ClassDecl* c, const Decl* m)
      { return m->access == Access::Public || (m->access == Access::Default && c->keyword != Kw::class_); };
      auto hasMember = [&](const ClassDecl* c, std::string_view name)
      {
        return std::any_of(c->members.begin(), c->members.end(), [&](Decl* m)
        {
          auto* fn = static_cast<FunctionDecl*>(m);
          return m->kind == NodeKind::FunctionDecl && fn->name.parts.size() == 1 && fn->name.last().special == 0 &&
                 fn->name.last().symbol != UINT32_MAX && symbols.name(fn->name.last().symbol) == name;
        });
      };
      // (the class's text after its last public function or data member, which the insertion follows)
      auto give = [&](const ClassDecl* c, const std::string& value)
      {
        if (hasMember(c, "appendTo") || std::any_of(c->members.begin(), c->members.end(), [&](Decl* m)
                                                    { return fmtTextMembers.count(m) != 0 || fmtFormatAsMembers.count(m) != 0; }))
          return;
        const Decl* after = nullptr;
        for (Decl* m : c->members)
          if ((m->kind == NodeKind::FunctionDecl || m->kind == NodeKind::VariableDecl) && !(m->flags & DF_Friend) &&
              isPublic(c, m) && m->endToken > m->token)
            after = m;
        if (after)
          fmtFormatAsMembers.emplace(after, "void appendTo(std::String &out) const { out << format_as(" + value + "); }");
      };
      std::vector<std::pair<const FunctionDecl*, const ClassDecl*>> shapes; // (the format_as functions written so)
      std::set<const ClassDecl*> own;
      for (const FunctionDecl* f : formatAs)
      {
        auto* p = static_cast<const ParamDecl*>(f->params[0]);
        const ClassDecl* c = f->params[0]->kind == NodeKind::ParamDecl ? classOf(p->type) : nullptr;
        if (!c || floating(f->returnType) ||
            !(FileConverter::fmtTextType(f->returnType, symbols) || FileConverter::fmtNumberType(f->returnType, symbols)) ||
            namespaceOf(f) != namespaceOf(c) || !own.insert(c).second)
          continue;
        shapes.emplace_back(f, c);
        give(c, "*this");
      }
      // (a class two format_as functions take so has none: C++'s call of either is ambiguous)
      std::map<const ClassDecl*, std::set<const ClassDecl*>> converted;
      for (auto [f, c] : shapes)
        for (Decl* m : c->members)
        {
          auto* ctor = static_cast<FunctionDecl*>(m);
          if (m->kind != NodeKind::FunctionDecl || ctor->returnType || ctor->name.parts.size() != 1 || ctor->name.last().special != 0 ||
              (m->flags & DF_Explicit) || !isPublic(c, m) || ctor->params.empty() || ctor->params[0]->kind != NodeKind::ParamDecl ||
              std::any_of(ctor->params.begin() + 1, ctor->params.end(),
                          [](Decl* q) { return q->kind != NodeKind::ParamDecl || !static_cast<ParamDecl*>(q)->defaultValue; }))
            continue;
          const ClassDecl* from = classOf(static_cast<ParamDecl*>(ctor->params[0])->type);
          if (from && from != c && !own.count(from) && namespaceOf(from) == namespaceOf(f) && !c->name.empty())
            converted[from].insert(c);
        }
      for (const auto& [from, to] : converted)
        if (to.size() == 1)
          give(from, std::string(symbols.name((*to.begin())->name.last().symbol)) + "(*this)");
    }
  }
  // The text an object-like macro has where another file's text names it, as objectMacrosAt reads that file to there
  // (FileConverter::objectMacroOfFileAt), each answer kept: a base class's functions are read again for each class that
  // derives from it and each function of those.
  std::unordered_map<const ParsedFile*, size_t> inputOfParsed;
  for (size_t i = 0; i < inputs.size(); ++i)
    if (inputs[i].parsed)
      inputOfParsed.emplace(inputs[i].parsed, i);
  std::map<std::pair<size_t, uint32_t>, std::pair<bool, std::optional<std::string>>> objectMacroOfFileAnswers;
  auto objectMacroOfFileAt = [&](const ParsedFile* file, const std::string& name, uint32_t offset, std::optional<std::string>* text)
  {
    auto k = inputOfParsed.find(file);
    if (k == inputOfParsed.end())
      return false;
    auto [answer, added] = objectMacroOfFileAnswers.try_emplace({k->second, offset});
    if (added)
    {
      std::set<std::string> names = {name};
      std::map<std::string, std::optional<std::string>> there = objectMacrosAt(k->second, offset, &names);
      if (auto m = there.find(name); m != there.end())
        answer->second = {true, m->second};
    }
    *text = answer->second.second;
    return answer->second.first;
  };
  // The text of an object-like macro of any text (a number's too: Blender's `#define RNA_STACK_ARRAY 32`) that a file's
  // text has where it names it from a converted header (FileConverter::includedObjectTextAt): that of the last #include
  // line before there whose header leaves the name defined or undefined, as the header's run has it (Preprocessed's
  // `defined` and `undefined`: what it and the headers it includes leave), unless the file's own #define or #undef of
  // the name comes after that line (whose text is the file's, cOwnObjectAt's), and before any line those a file reads
  // before its text (the headers it includes with no line, its includer's provider). True, with *text the text
  // (nullopt: undefined there, a function-like macro or the file's own), where any of those says anything of the name.
  auto includedObjectTextAt = [&](const ParsedFile* file, const std::string& name, uint32_t offset, std::optional<std::string>* text)
  {
    auto k = inputOfParsed.find(file);
    if (k == inputOfParsed.end() || !configuration)
      return false;
    size_t i = k->second;
    auto says = [&](size_t h)
    {
      const Preprocessed* p = configuration->impl->find(inputs[h].path);
      if (!p)
        return false;
      if (auto d = p->defined.find(name); d != p->defined.end())
      {
        *text = isFunctionMacroEntry(d->second) ? std::nullopt : std::optional<std::string>(d->second);
        return true;
      }
      if (!p->undefined.count(name))
        return false;
      *text = std::nullopt;
      return true;
    };
    macrosOf(i);
    std::optional<size_t> ownAt; // (the file's last #define or #undef of the name before there)
    for (const MacroDirective& directive : macroDirectives[i])
    {
      if (directive.at >= offset)
        break;
      if (directive.name == name)
        ownAt = directive.at;
    }
    std::vector<std::pair<size_t, size_t>> lines; // (where each #include line before there starts, its header)
    for (size_t inc : includedInputs[i])
      if (auto at = includedAt[i].find(inc); at != includedAt[i].end() && at->second < offset && (!ownAt || at->second > *ownAt))
        lines.emplace_back(at->second, inc);
    std::sort(lines.begin(), lines.end());
    for (auto line = lines.rbegin(); line != lines.rend(); ++line)
      if (says(line->second))
        return true;
    if (ownAt)
    {
      *text = std::nullopt;
      return true;
    }
    for (auto inc = includedInputs[i].rbegin(); inc != includedInputs[i].rend(); ++inc)
      if (!includedAt[i].count(*inc) && says(*inc))
        return true;
    size_t provider = includerProvider(i);
    return provider != SIZE_MAX && says(provider);
  };
  // The text of an object-like macro that no converted file defines (FileConverter::systemMacroText): the one of the
  // system headers that a file reads (the overrides' system-macros-PLATFORM.txt), the compiler's or the build's, or in
  // C++ one that is known without a list (libraryMacroText).
  auto systemMacroText = [&](const ConvertInput& in, const std::string& name) -> std::optional<std::string>
  {
    if (!configuration)
      return std::nullopt;
    if (std::optional<std::string> text = configuration->impl->systemObjectOf(configuration->impl->indexOf(in.path), name))
      return text;
    // (the converter's own tables are for #if lines: the C library's macros stand there by their values, NULL as 0L, and
    // an empty text says only that the build defines the name)
    const std::map<std::string, std::string>& build = in.c ? configuration->impl->cDefines : buildDefines();
    if (auto macro = build.find(name); macro != build.end() && !isFunctionMacroEntry(macro->second) &&
                                       (convertPredefines.count(name) || (!macro->second.empty() && !isLibraryMacroName(name))))
      return macro->second;
    return in.c ? std::nullopt : libraryMacroText(name);
  };
  // The files left out below, for the classes defined only there (FileConverter::leftOutFiles).
  std::set<const ParsedFile*> leftOutFiles;
  for (const ConvertInput& in : inputs)
  {
    std::string rel = relativeTo(in.path, rootKeys);
    if (in.parsed && (fileForOtherPlatform(rel) || (inputByPath.count(pathKey(in.path)) && !reached[&in - inputs.data()]) ||
                      filesNotBuilt.count((in.path.parent_path().filename() / in.path.filename()).generic_string())))
      leftOutFiles.insert(in.parsed);
  }
  // (the interface headers first: the constants they make are written by name in the other files)
  std::vector<const ConvertInput*> converted;
  for (const ConvertInput& in : inputs)
    if (cScopeInputs.count(size_t(&in - inputs.data())))
      converted.push_back(&in);
  for (const ConvertInput& in : inputs)
    if (!cScopeInputs.count(size_t(&in - inputs.data())))
      converted.push_back(&in);
  for (const ConvertInput* convertedInput : converted)
  {
    const ConvertInput& in = *convertedInput;
    if (!in.parsed || in.parsed->isImported || in.path.string().rfind("<", 0) == 0)
      continue;
    std::string ext = in.path.extension().string();
    // A .c file is converted as the C++ the game compiles it as (Lua's, fbuild.bff's `/TP`), and a file without an
    // extension, given by an empty one in --ext, is a header (Eigen's Core). A file of another extension given (Cycles'
    // shader.tables, an initializer's values) is written only where a file includes it in place (in-place-includes.txt),
    // and counted here; code of it that no file includes so would be missing, an error. (Until 2026-12-07 .hh and .hxx were
    // missing from this list, and Blender's 2,765 .hh headers were read and never written, without a word, as until
    // 2026-12-22 the files without an extension were.)
    if (!ext.empty() && ext != ".cpp" && ext != ".cc" && ext != ".c" && ext != ".h" && ext != ".hh" && ext != ".hpp" && ext != ".hxx" &&
        ext != ".inl")
    {
      total.add("files of an extension the converter writes no file of left out (each written where it is included in "
                "place)");
      if (!in.parsed->decls.empty())
      {
        fprintf(stderr,
                "%s: error: its declarations are written nowhere: the converter writes no file of the extension %s, and no file includes "
                "it in place (--overrides' in-place-includes.txt)\n",
                in.path.string().c_str(), ext.c_str());
        ++convertErrors;
      }
      continue;
    }
    std::string rel = relativeTo(in.path, rootKeys);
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
    // A scoped library's interface header among the C++ inputs (--convert-library): the library's conversion is
    // its code, and its names are the library's, which this conversion writes qualified. It is parsed for its
    // macros, which its includers see as they do in C++: imgui_draw.cpp's `#include "stb_rect_pack.h"` defines
    // STB_RECT_PACK_VERSION, so that the stb_truetype.h after it (in-place-includes.txt) packs with
    // stb_rect_pack (stb_rect_pack::stbrp_pack_rects), not its own fallback packer.
    if (!in.c && scopedLibraryOfHeader(scopedHeaders, in.path.generic_string()))
    {
      total.add("a scoped library's interface headers left to the library");
      continue;
    }
    // (A header given alone that the library's defines configure otherwise than its import holds a
    // header-only library's implementation, fontstash.h's under FONTSTASH_IMPLEMENTATION: converted,
    // without what its import declares. zlib.h, given to minizip's conversion, stays C.)
    std::string interfaceText;
    if (cInterfaceInputs.count(size_t(&in - inputs.data())))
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
    fc.googleTests = googleTestFiles[size_t(&in - inputs.data())];
    fc.cInterfaceHeaders = &cInterfaceHeaders;
    fc.cInterfacePaths = &cInterfacePaths;
    fc.cInterfaceBareNames = &cInterfaceBareNames;
    fc.cInterfaceNames = &cInterfaceNames;
    fc.cScopeInterfaceNames = &cScopeInterfaceNames;
    fc.cGivenHeader = givenCHeaders.count(size_t(&in - inputs.data())) > 0;
    if (!interfaceText.empty())
      fc.cInterfaceText = &interfaceText;
    if (configuration)
      fc.cPrivateNames = &configuration->impl->cPrivateNames;
    if (auto renames = cStaticRenames.find(&in); renames != cStaticRenames.end())
      fc.cStaticRenames = &renames->second;
    if (!cDriverTags[size_t(&in - inputs.data())].empty())
    {
      fc.cDriverTags = &cDriverTags[size_t(&in - inputs.data())];
      fc.cDriverTagAliases = &cDriverTagAliases[size_t(&in - inputs.data())];
      fc.cDriverTagDefiners = &cDriverTagDefiners;
      fc.cDeclFiles = &cDeclFiles;
    }
    if (!cRenamedEnumerators[size_t(&in - inputs.data())].empty())
      fc.cRenamedEnumerators = &cRenamedEnumerators[size_t(&in - inputs.data())];
    fc.cStructEnumerators = &cStructEnumerators;
    fc.cEnumeratorValues = &cEnumeratorValues;
    fc.cRenamedTags = &cRenamedTags;
    if (auto own = cPrivate.find(&in); own != cPrivate.end())
      fc.cPrivate = &own->second;
    if (auto shared = cSharedStatics.find(&in); shared != cSharedStatics.end())
      fc.cSharedStatics = &shared->second;
    fc.cConfiguredImports = &cConfiguredImports;
    fc.cWrittenOutMacros = &cWrittenOutMacros;
    fc.isScopeHeader = cScopeInputs.count(size_t(&in - inputs.data())) > 0;
    fc.cScopeConstants = &cScopeConstants;
    // (the names of the libraries it has its own copy of are its own: ownCopiesOf)
    std::map<std::string, std::string> ownScopedNames;
    fc.scopedLibraryNames = &scopedLibraryNames;
    if (std::set<std::string> own = ownCopiesOf(in); !own.empty())
    {
      for (const auto& [name, library] : scopedLibraryNames)
        if (!own.count(library))
          ownScopedNames.emplace(name, library);
      fc.scopedLibraryNames = &ownScopedNames;
      fc.counts.add("scoped libraries this file has its own copy of (in-place-includes.txt)", int(own.size()));
    }
    fc.scopedLibraries = &scopedLibraries;
    fc.scopedHeaders = &scopedHeaders;
    fc.scopedHeaderImports = &scopedHeaderImports;
    fc.leftOutFiles = &leftOutFiles;
    fc.functionMacroNames = &functionMacroNames;
    fc.varyingNames = &varyingNames;
    fc.macrosOfOtherPlaces = &namesOfOtherPlaces[size_t(&in - inputs.data())];
    fc.macroNamesOfSeveralTexts = &macroNamesOfSeveralTexts;
    fc.objectMacroTexts = &objectMacroTexts;
    fc.systemMacroText = [&](const std::string& name) { return systemMacroText(in, name); };
    if (configuration)
    {
      fc.givenMacros = configuration->impl->givenMacrosOf(in.path);
      fc.macrosByPlace = &configuration->impl->macrosByPlace;
    }
    fc.literalMacroConstants = &literalMacroConstants;
    fc.declaredFunctionNames = &declaredFunctionNames;
    fc.cSystemDeclarations = &cSystemDeclarations;
    fc.cSystemTypes = &cSystemTypes;
    fc.cSystemEnumerators = &cSystemEnumerators;
    fc.cLibraryCallees = &cLibraryCallees;
    fc.cLibraryTypedefs = &cLibraryTypedefs;
    fc.cMacroDeclarations = &cMacroDeclarations;
    fc.definedFunctions = &definedFunctions;
    fc.namespaceFunctions = &namespaceFunctions;
    fc.namespaceOperators = &namespaceOperators;
    fc.globalFunctionFiles = &globalFunctionFiles;
    fc.inputOfParsed = &inputOfParsed;
    fc.namespaceFunctionDecls = &namespaceFunctionDecls;
    fc.macroNamespaceFunctions = &macroNamespaceFunctions;
    fc.functionsNamedAsLibrarys = &functionsNamedAsLibrarys;
    fc.externalIncludes = &externalIncludes;
    fc.inlineNamespaces = &inlineNamespaces;
    fc.namespaceAliases = &namespaceAliases;
    fc.variableTemplateNames = &variableTemplateNames;
    fc.fmtFormatFunctions = &fmtFormatFunctions;
    fc.fmtFormatFunctionNames = &fmtFormatFunctionNames;
    fc.fmtMemberFormatFunctionNames = &fmtMemberFormatFunctionNames;
    fc.fmtFormatFunctionsOverloaded = &fmtFormatFunctionsOverloaded;
    fc.fmtRuntimeParameters = &fmtRuntimeParameters;
    fc.classesByName = &classesByName;
    fc.argumentFunctionNames = &argumentFunctionNames;
    fc.libraryNamesakes = &libraryNamesakes;
    fc.fmtTextMembers = &fmtTextMembers;
    fc.fmtFormatAsMembers = &fmtFormatAsMembers;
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
    fc.declaredAndInherited = &declaredAndInherited;
    fc.scopeTypeNames = &scopeTypeNames;
    fc.namespaceNameFiles = &namespaceNameFiles;
    fc.namespaceFiles = &namespaceFiles;
    fc.includedInputs = &includedInputs;
    fc.readBeforeInEveryUnit = &readBeforeInEveryUnit;
    fc.inputIndex = size_t(&in - inputs.data());
    fc.namespaceDirectives = &namespaceDirectives;
    fc.namespaceDirectiveFiles = &namespaceDirectiveFiles;
    NamespaceDirectives withOwnDirectives;
    if (auto own = sourceDirectives.find(&in); own != sourceDirectives.end() && !own->second.empty())
    {
      withOwnDirectives = namespaceDirectives;
      for (const auto& [scope, keys] : resolveNamespaceDirectives(own->second, namespaceFiles, inlineNamespaces, &namespaceDirectives))
        withOwnDirectives[scope].insert(keys.begin(), keys.end());
      fc.namespaceDirectives = &withOwnDirectives;
    }
    if (auto found = headerStdNames.find(&in); found != headerStdNames.end())
      fc.headerStdNames = &found->second;
    fc.usingDeclarationNames = &usingDeclarationNames;
    fc.usingDeclarationTargets = &usingDeclarationTargets;
    if (auto leaked = leakedDirectives.find(&in); leaked != leakedDirectives.end())
      fc.leakedDirectives = &leaked->second;
    if (auto reading = readDirectives.find(&in); reading != readDirectives.end())
      fc.readDirectives = &reading->second;
    if (auto reading = fileScopeDirectives.find(&in); reading != fileScopeDirectives.end())
      fc.fileScopeDirectives = &reading->second;
    if (auto reading = fileScopeUsings.find(&in); reading != fileScopeUsings.end())
      fc.fileScopeUsings = &reading->second;
    fc.sharedNamespaceNames = &sharedNamespaceNames;
    fc.libraryTypes = &libraryTypes;
    fc.opaqueKept = &opaqueKept;
    fc.programNames = &programNames;
    fc.classInstances = &classInstances;
    fc.callerLocations = &callerLocations;
    if (auto overloads = privateOverloads.find(&in); overloads != privateOverloads.end())
      fc.privateOverloads = overloads->second;
    fc.ownTypes = &ownTypes;
    fc.ownConstants = &ownConstants;
    fc.ownFunctions = &ownFunctions;
    fc.foundByArgument = &foundByArgument;
    fc.namesDeclaredAround = &namesDeclaredAround;
    fc.privateNames = &privateNames;
    if (auto shared = headerSharedNames.find(&in); shared != headerSharedNames.end())
      fc.headerSharedNames = shared->second;
    fc.macroClasses = &macroClasses;
    fc.bitfieldMacro = &bitfieldMacro;
    fc.braceableClasses = &braceableClasses;
    fc.otherTypeNames = &otherTypeNames;
    fc.polymorphicClasses = &polymorphicClasses;
    fc.inlineBodies = &inlineBodies;
    fc.superAliases = &superAliases;
    fc.headerMacros = &headerMacros;
    fc.headerAliases = &headerAliases;
    if (auto renames = fileAliasRenames.find(&in); renames != fileAliasRenames.end())
      fc.fileAliasRenames = renames->second;
    if (auto scopes = fileAliasScopes.find(&in); scopes != fileAliasScopes.end())
      fc.fileAliasScopes = scopes->second;
    if (configuration)
      fc.preprocessed = configuration->impl->find(in.path);
    if (configuration && in.c)
      fc.cMacros = &configuration->impl->cMacros;
    if (auto ip = inputByPath.find(pathKey(in.path)); ip != inputByPath.end())
    {
      fc.includedMacros = visibleMacros(ip->second);
      if (const MacroMap* context = includerContext(ip->second))
        fc.includedMacros.push_back(context);
      if (const MacroMap* configured = cIncluderConfiguredMacros(ip->second, fc.preprocessed))
        fc.includedMacros.insert(fc.includedMacros.begin(), configured);
      fc.objectMacros = visibleObjectMacros(ip->second, &fc.functionMacrosSeen);
      fc.objectMacroOfFileAt = objectMacroOfFileAt;
      fc.includedObjectTextAt = includedObjectTextAt;
      fc.ownMacroNames = ownMacrosIn(ip->second);
      // (and the object-like ones a shared header gets: pool_type.hpp's EMPTY_BASES, readCommonMacros)
      if (!in.c && sharedHeader(ip->second))
        for (const auto& [name, file] : commonMacrosOf(ip->second))
          if (auto o = ownObjects[file].find(name); o != ownObjects[file].end())
            fc.objectMacros.emplace(name, o->second);
      // (and a header that is one source file's own: those that file sees where it includes it (includerObjects), as it
      // gets its function-like ones; OpenTTD's table/newgrf_debug_data.h, which newgrf_debug_gui.cpp includes after
      // stdafx.h, whose `#define GetString OTTD_GetString` on macOS renames the program's GetString (the SDK declares one
      // of its own): its 12 calls stayed GetString, "'GetString' is not declared")
      if (!in.c)
        for (const auto& [name, body] : includerObjects(ip->second))
          fc.objectMacros.emplace(name, body);
      if (!in.c)
        fc.valueMacros = visibleValueMacros(ip->second);
      // C++: a string macro the build defines (buildDefines: a -D flag, OpenTTD's `-DPERSONAL_DIR=".openttd"`, given
      // in --convert-predefines' file) holds in every file, written out at its uses as a header's string macro is (a
      // header's definition of the name stands). So does a flag of that file that is text C++ splices in (nothing, a
      // type, storage words, isSplicedMacroBody: Blender's `-DGFLAGS_DLL_DECLARE_FLAG=`, which gflags' header defines
      // only where the build does not) or a name (`-DLIBMV_GFLAGS_NAMESPACE=gflags`, used as
      // `LIBMV_GFLAGS_NAMESPACE::SetCommandLineOption`): until 2026-12-07 its uses stayed names; and one that is a number
      // (OpenImageIO's `-DOIIO_OPENEXR_CORE_DEFAULT=1`, whose source defines it only where the build does not: until
      // 2026-12-22 `openexr_core(OIIO_OPENEXR_CORE_DEFAULT)` named nothing). The implementation's (`__VERSION__ "Clang
      // 19.1.5"`, `__INT64_FMTd__`, names reserved to it) are the C++ compiler's, which kpp is not: a use of one stays an
      // error (but __STDCPP_DEFAULT_NEW_ALIGNMENT__, which the standard defines, is kpp's own malloc alignment,
      // kppNumberNames, and __cplusplus the number that the file's #if lines were read with: Eigen's
      // `#define EIGEN_CPLUSPLUS __cplusplus`).
      if (!in.c)
        for (const auto& [name, body] : buildDefines())
          if ((isStringLiterals(body) || (convertPredefines.count(name) && (isSplicedMacroBody(body) || isQualifiedName(body) || isNumberText(body) ||
                                                                            (isPlainName(body) && body != name)))) &&
              (!(name.size() > 1 && name[0] == '_' && (name[1] == '_' || isupper((unsigned char)name[1]))) || name == "__cplusplus"))
            fc.objectMacros.emplace(name, body);
      // The converter's own rewrite of a name stands over a header's definition of it, which may
      // differ by configuration: AlwaysInline.hpp's ALWAYS_INLINE is nothing in DEBUG and
      // __forceinline in Release, [[forceinline]] in both (design.md 12).
      if (!in.c)
        for (const auto& [name, value] : knownMacros)
          if (!fc.ownMacro(name))
            fc.objectMacros.erase(name);
      // C: a header holds in the files that include it, with what they define before it (trees.h's
      // tables are D_CODES long, deflate.h's macro, which trees.c includes first).
      if (in.c && fc.isHeader())
      {
        for (size_t k = 0; k < inputs.size(); ++k)
          if (k != ip->second && std::find(includedInputs[k].begin(), includedInputs[k].end(), ip->second) != includedInputs[k].end())
            for (const auto& [name, body] : objectMacrosBefore(k, ip->second))
              fc.objectMacros.emplace(name, body);
        // (and each name its code uses the value that every #include of it C reads gives it, includerGiven)
        if (auto given = includerGiven.find(ip->second); given != includerGiven.end())
          for (const auto& [name, value] : given->second)
          {
            if (value)
              fc.objectMacros[name] = *value;
            else
              fc.objectMacros.erase(name);
          }
      }
      // C: a define of the library's that is a name holds in every file, written out at its uses
      // (stb_image_write's `STBIW_ZLIB_COMPRESS(data, data_len, out_len, quality)`)
      if (in.c && configuration)
        for (const auto& [name, body] : configuration->impl->cNameDefines)
          fc.objectMacros.emplace(name, body);
      // C: and one that is a string (OpenSSL's `OPENSSLDIR="/etc/ssl"`), as a header's string macro is: cversion.c's
      // `"OPENSSLDIR: \"" OPENSSLDIR "\""` and x509_def.c's `OPENSSLDIR "/certs"` kept the name, "a name next to a string
      // literal"; not where the file defines or undefines the name itself
      if (in.c && configuration)
        for (const auto& [name, body] : configuration->impl->cStringDefines)
          if (!(fc.preprocessed && (fc.preprocessed->defined.count(name) || fc.preprocessed->undefined.count(name))))
            fc.objectMacros.emplace(name, body);
      // The system headers' string macros, written out at their uses as the file's own are (`"%" PRIu32`): a C library's,
      // and a C++ conversion's where it has its system headers (gflags' `"%" PRId32`, Blender's `"%" PRId64`), whose
      // format the printf rewrite then reads
      if (configuration && configuration->impl->includedSystemHeaders())
        for (const auto& [name, body] : configuration->impl->cSystemStrings)
          fc.objectMacros.emplace(name, body);
      // C: the system headers' macros of type words and qualifiers the file reaches, and a header those of the files that
      // include it (SourceConfiguration's systemTypesOf), written out where the parse read their words (blankForParse) and
      // in the expansions of its macros (SDL3's `SDL_X11_SYM(int, XStoreName, (Display *a, Window b, _Xconst char *c),
      // ...)`). Two includers' otherwise is an error: the header is converted once.
      // C: and those that are calls or members' paths (SourceConfiguration's systemExpressionsOf: glibc's SIGRTMIN,
      // linux/input.h's input_event_sec), of which kpp's C import declares nothing, written out where the code names them.
      if (in.c && configuration && configuration->impl->systemHeaders())
      {
        std::set<std::string> differing, expressionsDiffering;
        size_t index = configuration->impl->indexOf(in.path);
        for (const auto& [name, body] : configuration->impl->systemTypesOf(index, &differing))
          fc.objectMacros.emplace(name, body);
        for (const auto& [name, body] : configuration->impl->systemExpressionsOf(index, &expressionsDiffering))
          fc.objectMacros.emplace(name, body);
        differing.insert(expressionsDiffering.begin(), expressionsDiffering.end());
        for (const std::string& name : differing)
        {
          fprintf(stderr, "error: %s: the system macro %s is otherwise in the files that include it\n",
                  relativeTo(in.path, rootKeys).c_str(), name.c_str());
          ++convertErrors;
        }
        // (and all its object-like ones, and the build's, the platform's predefined and the library's defines.txt, which
        // C expands in an argument before a macro stringizes or pastes it: the UCRT's NULL is one of the predefined, as
        // vcruntime.h has it; not one that only `defined` reads, math.h's INFINITY on Windows, nor one the file sets)
        fc.systemObjectMacros = configuration->impl->systemObjectsOf(index, &fc.systemObjectMacrosOtherwise);
        for (const auto& [name, body] : configuration->impl->cDefines)
          if (!body.empty() && !isFunctionMacroEntry(body) &&
              !(fc.preprocessed && (fc.preprocessed->defined.count(name) || fc.preprocessed->undefined.count(name))))
            fc.systemObjectMacros.emplace(name, body);
      }
      // C: the system headers' function-like macros the file reaches, written out where it calls them (systemFunctionMacros),
      // and a header the ones of the files that include it, as it holds in their macros. Two includers' otherwise is an
      // error: the header is converted once.
      if (in.c && configuration && configuration->impl->systemHeaders())
      {
        fc.systemMacros = systemMacrosOf(ip->second);
        if (fc.isHeader())
        {
          std::map<std::string, size_t> from; // (the includer that gave each)
          for (size_t k = 0; k < inputs.size(); ++k)
            if (k != ip->second && std::find(includedInputs[k].begin(), includedInputs[k].end(), ip->second) != includedInputs[k].end())
              for (const auto& [name, macro] : systemMacrosOf(k))
              {
                auto [at, added] = fc.systemMacros.emplace(name, macro);
                if (added)
                  from[name] = k;
                else if (at->second != macro && from.count(name))
                {
                  fprintf(stderr, "error: %s: the system macro %s is otherwise in %s and in %s, which include it\n",
                          relativeTo(in.path, rootKeys).c_str(), name.c_str(),
                          relativeTo(inputs[from[name]].path, rootKeys).c_str(),
                          relativeTo(inputs[k].path, rootKeys).c_str());
                  ++convertErrors;
                  from.erase(name);
                }
              }
        }
      }
      fc.siblingIncludes = &siblingIncludes[ip->second];
      fc.inputIncludes = &inputIncludes[ip->second];
      fc.unreadIncludes = &unreadIncludes[ip->second];
      fc.cImportSpellings = &importSpellings[ip->second];
      if (in.c && configuration && configuration->impl->systemHeaders())
        fc.cSystemIncludes = &cSystemIncludes;
      fc.includedElsewhere = includedElsewhere[ip->second];
      for (const auto& [name, body] : headerObjects)
        if (!knownMacros.count(name) || fc.ownMacro(name)) // the converter's own rewrite (SDL_PRIs64) stands
          fc.objectMacros.emplace(name, body);
    }
    fc.variants = &variants;
    fc.carriedDefaults = &carriedDefaults;
    fc.definitionDefaults = &definitionDefaults;
    fc.carriedTemplateDefaults = &carriedTemplateDefaults;
    if (OverrideFile* ov = overrideFor(key))
    {
      fc.overrides = &ov->keys;
      fc.memberOverrides = &ov->memberClasses;
    }
    Piece piece;
    piece.text = fc.run();
    for (const std::string& error : fc.errors)
    {
      fprintf(stderr, "%s:%s\n", in.path.generic_string().c_str(), error.c_str());
      ++convertErrors;
    }
    piece.counts = fc.counts;
    piece.todos = fc.todos;
    piece.cImports = fc.cImports;
    piece.callsToStringAsStd = fc.callsToStringAsStd;
    piece.source = in.path.string();
    piece.header = ext != ".cpp" && ext != ".cc" && ext != ".c";
    piece.scopeInterface = fc.isScopeHeader;
    piece.scopeFunctions = fc.scopeFunctions;
    if (fc.isScopeHeader)
      piece.interfaceMacros.emplace(fc);
    cKppLinkage.insert(fc.cKppLinkage.begin(), fc.cKppLinkage.end());
    piece.catchTests = fc.catchTests;
    piece.googleTests = fc.googleTests;
    piece.c = in.c;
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
  // source tree (C:/Factorio/libraries/Lua/lapi.c as libraries/Lua/lapi.kpp). A root inside a
  // directory given before it has its files keyed below that directory (relativeTo), so it names no
  // path: re2's re2/bitstate.cc, given after libraries/re2 (harness.cmd: the directory for the
  // headers, then the .cc files its sources.txt names), is in a directory named re2 too, and its
  // path in place of the library's wrote util/util.h as libraries/re2/re2/util/util.kpp. A root's name
  // is as many of its directories' names as tell it from the others' (convertRoots): `audio/dummy`.
  std::set<std::string> rootNames;
  for (size_t i = 0; i < rootKeys.paths.size(); ++i)
    if (rootKeys.naming[i] && !rootKeys.names[i].empty())
      rootNames.insert(rootKeys.names[i]);
  // (the root name a key starts with: the longest before one of its slashes, else its first directory's name)
  auto rootOf = [&](const std::string& key) -> std::string
  {
    for (size_t slash = key.rfind('/'); slash != std::string::npos && slash > 0; slash = key.rfind('/', slash - 1))
      if (rootNames.count(key.substr(0, slash)))
        return key.substr(0, slash);
    return key.find('/') == std::string::npos ? std::string() : key.substr(0, key.find('/'));
  };
  std::map<std::string, std::string> rootPaths;
  std::filesystem::path base;
  if (!baseDir.empty())
  {
    std::error_code ec;
    base = std::filesystem::absolute(baseDir, ec).lexically_normal();
    for (size_t i = 0; i < rootKeys.paths.size(); ++i)
      if (std::filesystem::path rel = rootKeys.directories[i].lexically_relative(base);
          rootKeys.naming[i] && !rootKeys.names[i].empty() && !rel.empty() && rel.native()[0] != '.')
        rootPaths[rootKeys.names[i]] = rel.generic_string();
  }
  auto outputKey = [&](const std::string& key) -> std::string
  {
    std::string root = rootOf(key);
    if (auto it = rootPaths.find(root); !root.empty() && it != rootPaths.end())
      return it->second + key.substr(root.size());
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
        std::filesystem::path outPath = outDir / outputKey(relativeTo(directory / configured, rootKeys));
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
    if (!cScopeInterfaceNames.empty())
      joinedTexts[key] = withInterfaceLinkage(joinedTexts[key], cScopeInterfaceNames, cKppLinkage, total);
  }
  // A scoped library's macros, whose texts name what its files declare
  InterfaceMacros interfaceMacros;
  for (auto& [key, pieces] : outputs)
    for (Piece& p : pieces)
      if (p.interfaceMacros)
        interfaceMacros.addHeader(std::filesystem::path(p.source).filename().string(), *p.interfaceMacros, joinedTexts[key], p.todos, p.counts);
  if (!cScopeInputs.empty())
  {
    for (const auto& [key, text] : joinedTexts)
      interfaceMacros.addNames(text);
    interfaceMacros.addCNames();
    for (const auto& [name, declaration] : cSystemDeclarations)
      interfaceMacros.addCName(name, NameKind::Function);
    for (const auto& [name, declaration] : cSystemTypes)
      interfaceMacros.addCName(name.substr(name.find(' ') + 1), NameKind::Type);
    for (const auto& [name, enumeration] : cSystemEnumerators)
      interfaceMacros.addCName(name, NameKind::Constant);
    for (const auto& [name, library] : scopedLibraryNames)
      interfaceMacros.addLibraryName(name, library, scopedNameKinds.at(name));
    interfaceMacros.write(total);
  }
  // What the program's code gives the macros of the scoped libraries it uses
  std::map<std::string, std::vector<std::string>> macroReview; // by output file
  if (!macroArguments.empty())
    for (const auto& [key, text] : joinedTexts)
    {
      SymbolTable textSymbols;
      LexResult lexed = lex(text, textSymbols);
      ParsedFile parsed;
      parseOutputText(lexed, text, textSymbols, parsed);
      macroArguments.check(parsed.decls, textSymbols, lexed.tokens, text,
                           [&](const std::string& what, bool isError)
                           {
                             if (isError)
                             {
                               fprintf(stderr, "error: %s: %s\n", outputKey(key).c_str(), what.c_str());
                               ++convertErrors;
                             }
                             else
                             {
                               macroReview[key].push_back(what);
                               total.add("todo");
                             }
                           });
    }
  ForwardDeclarations forwardDeclarations;
  for (const auto& [key, text] : joinedTexts)
    forwardDeclarations.read(key, text, std::all_of(outputs[key].begin(), outputs[key].end(), [](const Piece& p) { return p.c; }), total);
  for (auto& [key, text] : joinedTexts)
    text = forwardDeclarations.without(key, text, total);
  NotEqualsAcross notEqualsAcross;
  for (const auto& [key, text] : joinedTexts)
  {
    noteNotEqualsAcross(text, notEqualsAcross, false);
    noteClassHeads(text, notEqualsAcross);
  }
  for (const auto& [key, text] : joinedTexts)
    noteNotEqualsAcross(text, notEqualsAcross, true);
  for (const auto& [key, text] : joinedTexts)
    noteNotEqualDecisions(text, notEqualsAcross);
  for (auto& [key, pieces] : outputs)
  {
    std::filesystem::path outPath = outDir / outputKey(key);
    std::error_code ec;
    // A key is one file's, with its header's: files of two directories under one key, or a file written elsewhere
    // than at its path below the base, are an error, not one file of both or a file in another directory.
    for (const Piece& p : pieces)
    {
      std::filesystem::path source = std::filesystem::absolute(p.source, ec).lexically_normal();
      std::filesystem::path below = source.lexically_relative(base);
      if (std::filesystem::path first = std::filesystem::absolute(pieces[0].source, ec).lexically_normal();
          source.parent_path() != first.parent_path())
      {
        fprintf(stderr, "error: %s: the conversion of %s and of %s, files of two directories that the roots name alike\n",
                outputKey(key).c_str(), first.generic_string().c_str(), source.generic_string().c_str());
        ++convertErrors;
      }
      else if (!base.empty() && !below.empty() && below.native()[0] != '.' &&
               below.replace_extension(".kpp").generic_string() != outputKey(key))
      {
        fprintf(stderr, "error: %s: the conversion of %s, written elsewhere than at its path below the base (--convert-base)\n",
                outputKey(key).c_str(), source.generic_string().c_str());
        ++convertErrors;
      }
    }
    std::filesystem::create_directories(outPath.parent_path(), ec);
    OverrideFile* ov = overrideFor(key);
    std::string text = std::move(joinedTexts[key]);
    std::vector<std::string> notEqualReview;
    text = withNotEqualsDropped(text, total, notEqualReview, notEqualsAcross);
    text = withSuiteHeadersResolved(std::move(text), total);
    // (before the long lines are split: a test's name may be a long string)
    bool catchTests = std::any_of(pieces.begin(), pieces.end(), [](const Piece& p) { return p.catchTests; });
    if (catchTests)
      text = withCatchTestsResolved(std::move(text), total);
    bool googleTests = std::any_of(pieces.begin(), pieces.end(), [](const Piece& p) { return p.googleTests; });
    if (googleTests)
      text = withGoogleTestsResolved(std::move(text), total);
    // (a conversion the configurations merge gets them in convertMerge, the last step, with the empty
    // lines: here, around an #if group's marks, the texts of two configurations would differ; so do its
    // long lines, StyleLongLines.inl)
    if (!convertMarks)
      text = withOneLiners(withLongLinesSplit(text));
    // (Catch2's CHECK and GoogleTest's EXPECT are `check`: a function that calls it is a test one too, and no `check` is renamed)
    if (catchTests || googleTests)
      text = withTestDeclarationsMarked(std::move(text), total, true);
    else if (convertNativeTests && key.rfind("tests/", 0) == 0)
      text = withTestDeclarationsMarked(withLocalChecksRenamed(std::move(text), total), total);
    // (the last pass over the converted text, not over the hand-written part an override appends: kpp says its own)
    text = withTopLevelStaticsDropped(text, total);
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
    for (const std::string& t : macroReview[key])
      report += "- TODO " + t + "\n";
  }
  // The function that std::to_string of a value of an unknown type is written as (stdToString), in a file of its own beside
  // the first file that calls it, unless the overrides have it. (Until 2026-12-29 they had to: any other program's
  // `std::to_string(names.size())` named a function that nothing declared.)
  auto definesToStringAsStd = [](const std::string& text) { return text.find("String toStringAsStd(") != std::string::npos; };
  bool ownToStringAsStd = false;
  for (const auto& [key, ov] : overrideFiles)
    ownToStringAsStd = ownToStringAsStd || (ov && definesToStringAsStd(ov->appended));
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
          ownToStringAsStd = ownToStringAsStd || definesToStringAsStd(addedText);
          std::filesystem::create_directories(target.parent_path(), ec);
          if (writeConvertedFile(target, addedText))
          {
            ++files;
            total.add("hand-written files added");
            report += "## " + rel.generic_string() + "\n- added from " + entry.path().generic_string() + "\n";
          }
        }
  }
  if (!ownToStringAsStd)
    for (const auto& [key, pieces] : outputs)
      if (std::any_of(pieces.begin(), pieces.end(), [](const Piece& p) { return p.callsToStringAsStd; }))
      {
        const std::string directory = rootOf(key);
        const std::filesystem::path path = outputKey((directory.empty() ? directory : directory + "/") + "to-string-as-std.kpp");
        std::error_code ec;
        std::filesystem::create_directories((outDir / path).parent_path(), ec);
        if (writeConvertedFile(outDir / path, toStringAsStdText(convertCharUnsigned())))
          ++files;
        total.add("std::to_string of a value of an unknown type written as a function of its own (to-string-as-std.kpp)");
        report += "## " + path.generic_string() + "\n- the function toStringAsStd\n";
        break;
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

// --- the game's two configurations made one (design.md 12, "DEBUG as config::debug") ---

