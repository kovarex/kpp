// The driver: parsing and resolving a build, and their reports; its declarations in FrontEnd.hpp
// (Driver.hpp). A translation unit of its own since 2026-11-05 (main.cpp split, stage 2), moved
// without a change.
#include "Driver.hpp"
#include <algorithm>
#include <fstream>
#include <random>

namespace driver
{
// The classes and the enumerations' definitions among decls, and in the classes and namespaces among them, whose own name is one
// of asked: each with its qualified name, which begins with scope.
static void findTypesNamed(const std::unordered_set<uint32_t>& asked, const SymbolTable& symbols, Span<Decl*> decls, const std::string& scope,
                           std::vector<std::pair<const Decl*, std::string>>& found)
{
  auto spelled = [&](uint32_t symbol) { return symbol == UINT32_MAX ? std::string() : std::string(symbols.name(symbol)); };
  for (const Decl* d : decls)
    if (!d)
      continue;
    else if (d->kind == NodeKind::NamespaceDecl)
    {
      auto* n = static_cast<const NamespaceDecl*>(d);
      std::string inner = scope;
      if (!n->nested.empty())
        for (const NamePart& p : n->nested.parts)
          inner += spelled(p.symbol) + "::";
      else if (n->name != UINT32_MAX)
        inner += spelled(n->name) + "::";
      findTypesNamed(asked, symbols, n->decls, inner, found);
    }
    else if (d->kind == NodeKind::ClassDecl || (d->kind == NodeKind::EnumDecl && static_cast<const EnumDecl*>(d)->isDefinition))
    {
      auto* c = d->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(d) : nullptr;
      const QualifiedName& name = c ? c->name : static_cast<const EnumDecl*>(d)->name;
      const uint32_t symbol = name.empty() ? UINT32_MAX : name.last().symbol;
      if (symbol == UINT32_MAX)
        continue;
      if (asked.count(symbol))
        found.push_back({d, scope + spelled(symbol)});
      // (most classes hold no type: no name is made for them)
      auto isType = [](const Decl* m) { return m && (m->kind == NodeKind::ClassDecl || m->kind == NodeKind::EnumDecl); };
      if (c && std::any_of(c->members.begin(), c->members.end(), isType))
        findTypesNamed(asked, symbols, c->members, scope + spelled(symbol) + "::", found);
    }
}

static size_t printed(const std::vector<std::string>& errors)
{
  for (const std::string& error : errors)
    fprintf(stderr, "%s\n", error.c_str());
  return errors.size();
}

size_t checkConfigEnumerations(Build& build) { return printed(configEnumerationErrors(build, build.configDeclared)); }

std::vector<std::string> configEnumerationErrors(const Build& build, const std::map<std::string, ConfigDeclared>& declared)
{
  std::vector<std::string> errors;
  if (declared.empty())
    return errors;
  SymbolTable& symbols = *build.symbols;
  // The constants' types by their own names. Of a program of 4,600 files, the qualified name of every class and enumeration was
  // made until 2026-12-29, on one thread.
  std::unordered_set<uint32_t> asked;
  for (const auto& [name, source] : declared)
    if (const std::string& type = source.declaration.type; source.declaration.kind == "enum" && build.options.configValues.count(name))
      asked.insert(symbols.intern(type.substr(type.rfind(':') + 1)));
  if (asked.empty())
    return errors;
  std::map<std::string, std::vector<std::string>> enumerations; // qualified name: its enumerators
  std::set<std::string> classes;
  // Each file's, then all in the files' order.
  std::vector<std::vector<std::pair<const Decl*, std::string>>> found(build.parsed.size());
  parallelFor(build.parsed.size(), build.options.threads, [&](size_t i)
  {
    if (const ParsedFile* p = build.parsed[i].get(); p && !p->isImported)
      findTypesNamed(asked, symbols, p->decls, p->libraryScope == UINT32_MAX ? "" : std::string(symbols.name(p->libraryScope)) + "::", found[i]);
  });
  for (const auto& inFile : found)
    for (const auto& [d, name] : inFile)
      if (d->kind == NodeKind::ClassDecl)
        classes.insert(name);
      else
        for (std::vector<std::string>& names = enumerations[name]; const Decl* x : static_cast<const EnumDecl*>(d)->enumerators)
          if (x && x->kind == NodeKind::EnumeratorDecl)
            names.push_back(std::string(symbols.name(static_cast<const EnumeratorDecl*>(x)->name)));
  for (const auto& [name, source] : declared)
  {
    const ConfigDeclaration& d = source.declaration;
    auto value = build.options.configValues.find(name);
    if (d.kind != "enum" || value == build.options.configValues.end())
      continue;
    std::string problem;
    auto e = enumerations.find(d.type);
    if (classes.count(d.type) && e == enumerations.end())
      problem = "its type " + d.type + " is a class, not an enumeration";
    else if (e != enumerations.end() && std::find(e->second.begin(), e->second.end(), value->second.text) == e->second.end())
      problem = d.type + " has no enumerator " + value->second.text;
    if (problem.empty())
      continue;
    errors.push_back(sourceLocation(source.path, d.line, d.column) + ": error: config::" + name + ": " + problem);
  }
  return errors;
}

size_t checkTestSuites(Build& build) { return printed(testSuiteErrors(build)); }

std::vector<std::string> testSuiteErrors(const Build& build)
{
  struct Place
  {
    size_t file;
    uint32_t token;
  };
  const std::vector<std::unique_ptr<ParsedFile>>& parsed = build.parsed;
  SymbolTable& symbols = *build.symbols;
  std::vector<std::string> errors;
  auto where = [&](const Place& p)
  {
    const std::string& text = build.files[p.file].text;
    const Token& t = build.lexed[p.file].tokens[std::min<size_t>(p.token, build.lexed[p.file].tokens.size() - 1)];
    return sourceLocation(build.files[p.file].path.string(), lineOf(text, t.offset), columnOf(text, t.offset));
  };
  auto report = [&](const Place& p, const std::string& message) { errors.push_back(where(p) + ": error: " + message); };
  // Each suite by name, in file order; its dependencies' names.
  std::map<std::string, std::pair<Place, const ParsedFile::TestSuite*>> suites;
  for (size_t f = 0; f < parsed.size(); ++f)
    if (parsed[f] && !parsed[f]->isImported)
      for (const ParsedFile::TestSuite& s : parsed[f]->testSuites)
      {
        std::string name(symbols.name(s.name));
        auto [it, added] = suites.try_emplace(name, Place{f, s.token}, &s);
        if (!added)
          report({f, s.token}, "suite '" + name + "' is declared twice (first at " + where(it->second.first) + "); a suite is one block in one file");
        std::map<uint32_t, uint32_t> tests;
        for (auto [test, token] : s.tests)
          if (auto [t, fresh] = tests.try_emplace(test, token); !fresh)
            report({f, token}, "test '" + std::string(symbols.name(test)) + "' is declared twice in suite '" + name + "' (first at " +
                                 where({f, t->second}) + ")");
      }
  for (size_t f = 0; f < parsed.size(); ++f)
    if (parsed[f] && !parsed[f]->isImported)
      for (const ParsedFile::TestSuite& s : parsed[f]->testSuites)
        for (auto [dependency, token] : s.depends)
          if (!suites.count(std::string(symbols.name(dependency))))
            report({f, token}, "no suite named '" + std::string(symbols.name(dependency)) + "' (named in depends; suite names are case-sensitive)");
  // A cycle: a walk along the dependencies from each suite in name order, the first one it closes.
  std::map<std::string, int> state; // 1 on the walk's path, 2 done
  std::vector<std::string> path;
  std::function<bool(const std::string&)> walk = [&](const std::string& name) -> bool
  {
    auto it = suites.find(name);
    if (it == suites.end() || state[name] == 2)
      return false;
    if (state[name] == 1)
    {
      std::string cycle;
      for (size_t i = std::find(path.begin(), path.end(), name) - path.begin(); i < path.size(); ++i)
        cycle += path[i] + " -> ";
      report(it->second.first, "the suites depend on each other in a cycle: " + cycle + name);
      return true;
    }
    state[name] = 1;
    path.push_back(name);
    for (auto [dependency, token] : it->second.second->depends)
      if (walk(std::string(symbols.name(dependency))))
        return true;
    path.pop_back();
    state[name] = 2;
    return false;
  };
  for (const auto& [name, suite] : suites)
    if (walk(name))
      break;
  return errors;
}

uint32_t lineOf(const std::string& text, uint32_t offset)
{
  uint32_t line = 1;
  for (uint32_t i = 0; i < offset && i < text.size(); ++i)
    if (text[i] == '\n')
      ++line;
  return line;
}

uint32_t columnOf(const std::string& text, uint32_t offset)
{
  uint32_t start = std::min<uint32_t>(offset, uint32_t(text.size()));
  while (start > 0 && text[start - 1] != '\n')
    --start;
  return 1 + offset - start;
}

void warnCTypeNames(const std::vector<SourceFile>& files, const std::vector<LexResult>& lexed, const std::vector<std::unique_ptr<ParsedFile>>& parsed)
{
  static const std::map<std::string_view, const char*> named = {
    {"int8_t", "i8"},    {"int16_t", "i16"},  {"int32_t", "i32"},  {"int64_t", "i64"},   {"uint8_t", "u8"},   {"uint16_t", "u16"},
    {"uint32_t", "u32"}, {"uint64_t", "u64"}, {"size_t", "usize"}, {"ptrdiff_t", "i64"}, {"intptr_t", "i64"}, {"uintptr_t", "u64"},
    {"ssize_t", "i64"},  {"__int8", "i8"},    {"__int16", "i16"},  {"__int32", "i32"},   {"__int64", "i64"},   {"intmax_t", "i64"},
    {"uintmax_t", "u64"}};
  auto typeKeyword = [](const Token& t) {
    return t.is(Kw::signed_) || t.is(Kw::unsigned_) || t.is(Kw::short_) || t.is(Kw::int_) || t.is(Kw::long_) || t.is(Kw::char_) || t.is(Kw::double_);
  };
  for (size_t i = 0; i < files.size(); ++i)
  {
    if (parsed[i]->isImported || parsed[i]->isLibrary)
      continue;
    // The token ranges of the extern "C" declarations (each flagged, in a block or not), in order.
    std::vector<std::pair<uint32_t, uint32_t>> externC;
    auto collect = [&](auto& self, Span<Decl*> decls) -> void {
      for (Decl* d : decls)
        if (d->flags & DF_ExternC)
          externC.push_back({d->token, std::max(d->endToken, d->token + 1)});
        else if (d->kind == NodeKind::NamespaceDecl)
          self(self, static_cast<NamespaceDecl*>(d)->decls);
    };
    collect(collect, parsed[i]->decls);
    std::sort(externC.begin(), externC.end());
    const std::vector<Token>& tokens = lexed[i].tokens;
    const std::string& text = files[i].text;
    auto spell = [&](const Token& t) { return std::string_view(text).substr(t.offset, t.length); };
    size_t range = 0;
    for (size_t k = 0; k < tokens.size(); ++k)
    {
      while (range < externC.size() && externC[range].second <= k)
        ++range;
      if (range < externC.size() && externC[range].first <= k)
      {
        k = externC[range].second - 1;
        continue;
      }
      const Token& t = tokens[k];
      std::string phrase;
      const char* kpp = nullptr;
      if (typeKeyword(t))
      {
        // A run of type keywords is one type: `unsigned long long`, `long double`, `signed char`.
        int longs = 0;
        bool isUnsigned = false, isSigned = false, isShort = false, isChar = false, isDouble = false;
        size_t e = k;
        for (; e < tokens.size() && typeKeyword(tokens[e]); ++e)
        {
          longs += tokens[e].is(Kw::long_);
          isUnsigned |= tokens[e].is(Kw::unsigned_);
          isSigned |= tokens[e].is(Kw::signed_);
          isShort |= tokens[e].is(Kw::short_);
          isChar |= tokens[e].is(Kw::char_);
          isDouble |= tokens[e].is(Kw::double_);
          phrase += (phrase.empty() ? "" : " ") + std::string(spell(tokens[e]));
        }
        if (e < tokens.size() && tokens[e].getKind() == TokenKind::Identifier && named.count(spell(tokens[e])))
        {
          phrase += " " + std::string(spell(tokens[e])); // `unsigned __int64`
          longs = spell(tokens[e]) == "__int64" ? 2 : longs;
          ++e;
        }
        if (isDouble)
          kpp = longs ? "f64" : nullptr; // (double itself is no integer name)
        else if (isChar)
          kpp = isUnsigned ? "u8" : isSigned ? "i8" : nullptr; // (char is the text character)
        else if (isShort)
          kpp = isUnsigned ? "u16" : "i16";
        else if (longs >= 2)
          kpp = isUnsigned ? "u64" : "i64";
        else if (longs == 1)
          kpp = isUnsigned ? "u32 (C's unsigned long is 32 bits on Windows)" : "i32 (C's long is 32 bits on Windows)";
        else
          kpp = isUnsigned ? "u32" : "i32";
        k = e - 1;
      }
      else if (t.getKind() == TokenKind::Identifier)
        if (auto it = named.find(spell(t)); it != named.end())
        {
          phrase = it->first;
          kpp = it->second;
        }
      if (kpp)
        fprintf(stderr, "%s: warning: %s is C's name, for C interop (extern \"C\"): write %s\n",
                sourceLocation(files[i].path.string(), lineOf(text, t.offset), columnOf(text, t.offset)).c_str(), phrase.c_str(), kpp);
    }
  }
}

// The macros of C++'s texts that file's parse takes for what they are (ParsedFile's specifierMacros and those after it).
static void setCppMacros(ParsedFile& parsed, size_t file, const Options& options)
{
  if (!options.specifierMacros.empty())
  {
    parsed.specifierMacros = &options.specifierMacros;
    if (!options.specializationMacros.empty())
      parsed.specializationMacros = &options.specializationMacros;
  }
  if (!options.nothingFunctionMacros.empty())
    parsed.nothingFunctionMacros = &options.nothingFunctionMacros;
  if (!options.valueMacros.empty())
    parsed.valueMacros = &options.valueMacros;
  if (auto places = options.macroPlaces.find(file); places != options.macroPlaces.end())
    parsed.macroPlaces = &places->second;
}

std::vector<uint32_t> cppParseErrors(size_t file, const std::string& text, SymbolTable& symbols, const Options& options)
{
  LexResult lexed = lex(text, symbols);
  cppKeywordsAsNames(lexed.tokens, text, symbols);
  ParsedFile parsed;
  setCppMacros(parsed, file, options);
  parseFile(lexed.tokens, text, symbols, parsed, Dialect::Cpp, &options.configValues);
  std::vector<uint32_t> errors;
  for (const Diagnostic& d : parsed.diagnostics)
    errors.push_back(lexed.tokens[std::min<size_t>(d.token, lexed.tokens.size() - 1)].offset);
  // (and a macro's use in the program's own block of namespace std: the conversion writes the specializations of the
  // library's templates that such a block holds each as the library's, those too that the macro declares. GMP's gmpxx.h,
  // `__GMPXX_DECLARE_COMMON_TYPE(signed char);`)
  for (const Decl* d : parsed.decls)
    if (auto* n = static_cast<const NamespaceDecl*>(d);
        d->kind == NodeKind::NamespaceDecl && n->nested.parts.size() <= 1 && n->name != UINT32_MAX &&
        symbols.name(n->name) == "std")
      for (const Decl* declared : n->decls)
        if (declared->kind == NodeKind::MacroDecl)
          errors.push_back(lexed.tokens[declared->token].offset);
  return errors;
}

std::unique_ptr<ParsedFile> newParsedFile(const Build& build, size_t i, const Options& options, SymbolTable& symbols)
{
  auto file = std::make_unique<ParsedFile>();
  file->path = build.files[i].path.string();
  file->index = uint32_t(i);
  file->lambdaTag = i < build.lambdaTags.size() ? build.lambdaTags[i] : 0;
  if (i < build.packages.size()) // (the driver's own sources are in no package)
  {
    const PackageOf& of = build.packages[i];
    file->package = of.under.empty() ? of.rootName : of.rootName + "/" + of.under;
    file->packageRoot = of.rootDir.generic_string();
  }
  const std::string library = options.libraryRoot.string();
  file->isLibrary = !library.empty() && file->path.compare(0, library.size(), library) == 0;
  // The standard library is the scoped library std (design.md 16), but for C's names, which clib/ declares.
  if (file->isLibrary)
  {
    std::string_view inside = std::string_view(file->path).substr(library.size());
    while (!inside.empty() && (inside[0] == '/' || inside[0] == '\\'))
      inside.remove_prefix(1);
    if (!(inside.starts_with("clib") && inside.size() > 4 && (inside[4] == '/' || inside[4] == '\\')))
    {
      file->library = "std";
      file->libraryScope = symbols.intern("std");
    }
  }
  // `this` is the object (design.md 23d): --this-reference is accepted and changes nothing; --this-pointer gives the program's own
  // files C++'s pointer, for the warnings that convert from it (the standard library and the sources the driver writes, the test
  // runner's, have the only meaning: kpp/test_runner_beside_this_pointer)
  file->thisReference = !options.thisPointer || file->isLibrary || isGeneratedSource(file->path);
  if (i < build.fileLibrary.size() && build.fileLibrary[i] >= 0)
  {
    const Options::LibraryRoot& root = options.libraryRoots[size_t(build.fileLibrary[i])];
    file->library = root.name;
    if (root.scoped)
      file->libraryScope = symbols.intern(root.name);
    // (--this-reference-library: a library written in kpp beside a program that --this-pointer reads)
    if (std::ranges::find(options.thisReferenceLibraries, root.name) != options.thisReferenceLibraries.end())
      file->thisReference = true;
  }
  file->cSource = options.cSources && isCSource(build.files[i].path);
  return file;
}

void runParse(Build& build)
{
  using Clock = std::chrono::steady_clock;
  std::vector<SourceFile>& files = build.files;
  std::vector<LexResult>& lexed = build.lexed;
  SymbolTable& symbols = *build.symbols;
  const Options& options = build.options;
  std::vector<std::unique_ptr<ParsedFile>>& parsed = build.parsed;
  parsed.resize(files.size());
  double parseTime = 1e9;
  for (int round = 0; round < std::max(1, options.repeat); ++round)
  {
    // Repeated rounds re-parse from the original tokens ('>>' splits are undone by re-lexing).
    std::vector<std::vector<Token>> tokens(files.size());
    if (round > 0)
      parallelFor(files.size(), options.threads, [&](size_t i) { tokens[i] = lexed[i].tokens; });
    auto start = Clock::now();
    parallelFor(files.size(), options.threads, [&](size_t i)
    {
      parsed[i] = newParsedFile(build, i, options, symbols);
      if (dialectOfPath(parsed[i]->path) == Dialect::Cpp)
        setCppMacros(*parsed[i], i, options);
      parseFile(round == 0 ? lexed[i].tokens : tokens[i], files[i].text, symbols, *parsed[i], dialectOfPath(parsed[i]->path), &options.configValues);
    });
    double t = seconds(Clock::now() - start);
    if (round > 0)
      report("parse round %d: %.3f s\n", round + 1, t);
    parseTime = std::min(parseTime, t);
    if (round + 1 < std::max(1, options.repeat))
      continue;
    if (round > 0)
      for (size_t i = 0; i < files.size(); ++i)
      {
        lexed[i].tokens = std::move(tokens[i]);
        parsed[i]->tokens = &lexed[i].tokens;
      }
  }
  lastImportsLine.clear();
  importCHeaders(files, lexed, parsed, symbols, options, build.importToolchain.get(), build.earlyImport.get(),
                 files.size() < build.lambdaTags.size() ? build.lambdaTags[files.size()] : 0);
  build.importToolchain.reset(); // (joined: it read the files)
  build.earlyImport.reset();
  build.importsLine = lastImportsLine;
  reportParse(build, parseTime);
  build.parseErrors += checkConfigEnumerations(build);
  if (build.parseErrors && options.convertDir.empty())
    codegenExit = 1;
  runResolve(build);
}

void reportParse(Build& build, double parseTime)
{
  std::vector<SourceFile>& files = build.files;
  std::vector<LexResult>& lexed = build.lexed;
  const Options& options = build.options;
  std::vector<std::unique_ptr<ParsedFile>>& parsed = build.parsed;
  uint64_t decls = 0, bodies = 0, nodes = 0, errors = 0, filesWithErrors = 0, arenaBytes = 0, lines = 0;
  for (size_t i = 0; i < files.size(); ++i)
  {
    if (parsed[i]->isImported)
      continue; // C headers are not part of the parse statistics
    decls += parsed[i]->declCount;
    bodies += parsed[i]->functionBodies;
    nodes += parsed[i]->nodeCount;
    errors += parsed[i]->diagnostics.size();
    filesWithErrors += !parsed[i]->diagnostics.empty();
    arenaBytes += parsed[i]->arenaBytesReported ? parsed[i]->arenaBytesReported : parsed[i]->arena.bytesAllocated();
    lines += lexed[i].lineCount;
  }
  report("parse:   %.3f s  (%.1f M lines/s)\n", parseTime, lines / 1e6 / parseTime);
  report("  decls: %llu, function bodies: %llu, nodes: %llu, AST memory: %.1f MB\n", (unsigned long long)decls,
         (unsigned long long)bodies, (unsigned long long)nodes, arenaBytes / 1e6);
  report("  parse errors: %llu in %llu files (%.2f%% of files clean)\n", (unsigned long long)errors,
         (unsigned long long)filesWithErrors, 100.0 * (files.size() - filesWithErrors) / std::max<size_t>(1, files.size()));
  // A parse error in the program's files is an error of the build, always shown (whatever --errors
  // says) and on stderr: the parser recovers to see more of the file, but what it recovered to is no
  // program, so nothing is generated from it (runResolve), --keep-going or not.
  build.parseErrors = 0;
  for (size_t i = 0; i < files.size(); ++i)
    if (!parsed[i]->isImported)
      for (const Diagnostic& d : parsed[i]->diagnostics)
      {
        ++build.parseErrors;
        const Token& t = lexed[i].tokens[std::min<size_t>(d.token, lexed[i].tokens.size() - 1)];
        fprintf(stderr, "%s: error: %s (at '%.*s')\n", sourceLocation(files[i].path.string(), lineOf(files[i].text, t.offset), columnOf(files[i].text, t.offset)).c_str(), d.message,
                int(std::min<uint32_t>(t.length, 30)), files[i].text.data() + t.offset);
      }
  build.parseErrors += checkTestSuites(build);
  if (options.cTypeWarnings)
    warnCTypeNames(files, lexed, parsed);
  // --convert reads C++, whose macro uses the parser does not expand (the converter expands them
  // in the text it writes): its parse errors are shown, and the converted kpp is what must parse.
  if (build.parseErrors && options.convertDir.empty())
    codegenExit = 1;
  int shown = 0;
  for (size_t i = 0; i < files.size() && shown < options.showErrors; ++i)
    for (const Diagnostic& d : parsed[i]->diagnostics)
    {
      if (!parsed[i]->isImported)
        break; // on stderr, above
      if (!options.showImportErrors)
        break; // reported in one line by importCHeaders
      if (shown++ >= options.showErrors)
        break;
      const Token& t = lexed[i].tokens[std::min<size_t>(d.token, lexed[i].tokens.size() - 1)];
      if (quietOutput) // --quiet hides the statistics, not the program's errors
        fprintf(stderr, "%s: error: %s (at '%.*s')\n", sourceLocation(files[i].path.string(), lineOf(files[i].text, t.offset), columnOf(files[i].text, t.offset)).c_str(), d.message,
                int(std::min<uint32_t>(t.length, 30)), files[i].text.data() + t.offset);
      else
        report("  %s: error: %s (at '%.*s')\n", sourceLocation(files[i].path.string(), lineOf(files[i].text, t.offset), columnOf(files[i].text, t.offset)).c_str(), d.message,
               int(std::min<uint32_t>(t.length, 30)), files[i].text.data() + t.offset);
    }
}

// The files as the converter takes them.
static std::vector<ConvertInput> convertInputs(Build& build)
{
  std::vector<ConvertInput> inputs;
  for (size_t i = 0; i < build.parsed.size(); ++i)
    inputs.push_back({build.files[i].path, build.files[i].text, &build.lexed[i].tokens, build.parsed[i].get(),
                      build.options.cSources && isCSource(build.files[i].path)});
  return inputs;
}

void runResolve(Build& build)
{
  using Clock = std::chrono::steady_clock;
  std::vector<SourceFile>& files = build.files;
  std::vector<LexResult>& lexed = build.lexed;
  SymbolTable& symbols = *build.symbols;
  const Options& options = build.options;
  std::vector<std::unique_ptr<ParsedFile>>& parsed = build.parsed;
  build.global = std::make_unique<GlobalScope>(symbols);
  GlobalScope& global = *build.global;
  // (long, wchar_t, printf's %ld; docs/design.md, "Targets and hosts"; glibc's wchar_t on AArch64 unsigned)
  global.setLP64(!options.target.windows(), options.target.arm64() && options.target.os == Target::Os::Linux);
  global.setMsvcAbi(options.target.msvc()); // (a pointer to a data member's size)
  global.setWindowsTarget(options.target.windows()); // (bit fields' layout in the front end's constants)
  global.setCLongDoubleWider(!options.target.longDoubleIsDouble()); // (an imported C struct that stores one)
  global.setConverting(!options.convertDir.empty());
  global.setDebug(options.debug);
  for (size_t begin = 0; begin < options.whyAt.size();)
  {
    size_t end = std::min(options.whyAt.find(',', begin), options.whyAt.size());
    std::string at = options.whyAt.substr(begin, end - begin);
    if (size_t colon = at.rfind(':'); colon != std::string::npos)
    {
      std::string file = at.substr(0, colon);
      std::replace(file.begin(), file.end(), '/', '\\');
      global.traceLine(file, uint32_t(atoi(at.c_str() + colon + 1)));
    }
    begin = end + 1;
  }
  // What each unit of the resolve read, for a compile server's next, incremental, build
  // (docs/compile-speed.md, "The dependency record"); KPP_DEPENDENCY_STATS records them anywhere and reports them.
  // From the index on: an instance checked there (finishIndex) counts in the instances'
  // statistics, and a total made again from what each kept (step 4) must have it.
  GlobalScope::recordDependencies(servingBuild() || getenv("KPP_DEPENDENCY_STATS"));
  GlobalScope::countStatistics(statisticsRead());
  auto start = Clock::now();
  if (!options.convertDir.empty())
    markOwnNames(convertInputs(build), symbols);
  constexpr size_t PIECE = 4096; // of the C headers' declarations (GlobalScope::indexImported)
  std::vector<std::pair<size_t, size_t>> pieces; // a file, and the first declaration of its piece
  for (size_t i = 0; i < parsed.size(); ++i)
    for (size_t from = 0; from == 0 || (parsed[i]->isImported && from < parsed[i]->decls.size()); from += PIECE)
      pieces.push_back({i, from});
  parallelFor(pieces.size(), options.threads, [&](size_t k)
  {
    auto [i, from] = pieces[k];
    if (from)
      global.indexImported(*parsed[i], from, from + PIECE);
    else
      global.indexFile(*parsed[i], parsed[i]->isImported ? PIECE : SIZE_MAX);
  });
  double indexTime = seconds(Clock::now() - start);
  start = Clock::now();
  global.finishIndex(options.threads);
  double finishTime = seconds(Clock::now() - start);
  char indexLine[256];
  snprintf(indexLine, sizeof indexLine, "index:   %.3f s  (+%.3f s for out-of-line class definitions): %zu scopes, %zu entries\n", indexTime,
           finishTime, global.scopeCount(), global.entryCount());
  build.indexLine = indexLine;
  build.indexTime = indexTime;
  build.indexScopes = global.scopeCount();
  build.indexEntries = global.entryCount();
  build.finishTime = finishTime;
  report("%s", indexLine);
  // (kpp's one global scope: not the rule of the C++ a conversion reads, whose names local to their file are)
  if (options.convertDir.empty())
    build.clashes = global.topLevelClashes(options.threads);
  for (const std::string& clash : build.clashes)
  {
    fprintf(stderr, "%s\n", clash.c_str());
    codegenExit = 1;
  }

  std::vector<ResolveStats>& stats = build.stats;
  stats.assign(parsed.size(), ResolveStats{});
  start = Clock::now();
  for (size_t i = 0; i < stats.size(); ++i)
  {
    stats[i].file = parsed[i].get();
    stats[i].collectWhy = options.showWhy > 0;
  }
  // Class instances' member bodies as tasks, taken by the workers that run out of files
  // (docs/compile-speed.md, "The front end in parallel"), so that no file drags its instances onto one thread.
  if (options.accessWarnings)
    global.enableAccessWarnings();
  setZeroNullWarnings(options.zeroNullWarnings); // (the walks' notes and codegen's)
  setIndentationWarnings(options.indentationWarnings);
  setUnusedChecks(options.unusedChecks);
  setSlipChecks(options.slipChecks);
  setUnusedFieldChecks(options.unusedFieldChecks);
  setThisWarnings(options.thisWarnings);
  setImplicitUses(!options.implicitUses.empty());
  setThisReference(options.thisReference);
  setExplicitByDefault(options.convertDir.empty()); // (design.md "Explicit by default"; the C++ a conversion reads converts as C++)
  setThisReferenceWarnings(options.thisReferenceWarnings);
  setPlainEnumWarnings(options.plainEnumWarnings);
  setCharSignWarnings(options.charSignWarnings || (!options.convertDir.empty() && convertCharUnsigned()));
  setNoImplicitFallthrough(options.convertDir.empty()); // (design.md "No implicit fallthrough"; the C++ a conversion reads is C++)
  if (!options.convertDir.empty())
    global.noteConvertedDivisions(); // (the converter writes C++'s conversion of each: `float(a / b)`)
  if (options.convertDir.empty())
    global.enableAccessErrors(); // (not the C++ a conversion reads: its friends, its quirks)
  if (options.structRule && options.convertDir.empty()) // (not the C++ a conversion reads, whose structs may break it)
    global.enableStructRule();
  global.resolveAll(parsed.size(), options.threads, [&](size_t i) { global.resolveFile(*parsed[i], lexed[i].tokens, files[i].text, stats[i]); });
  build.resolveTime = seconds(Clock::now() - start);
  // What the reports count is the resolve's: codegen instantiates more afterwards.
  global.resolveDone();
  global.reportUnusedFields(parsed); // (after the walks: the fields their units named)
  global.checkDeclarationConditions(parsed);
  build.instantiation = global.instantiationStats();
  build.instanceStats = global.instanceStats();
  reportResolve(build);
}

bool statisticsRead()
{
  return !quietOutput || getenv("KPP_DUMP_FILESTATS");
}

void reportResolve(Build& build)
{
  std::vector<SourceFile>& files = build.files;
  std::vector<LexResult>& lexed = build.lexed;
  SymbolTable& symbols = *build.symbols;
  const Options& options = build.options;
  std::vector<std::unique_ptr<ParsedFile>>& parsed = build.parsed;
  GlobalScope& global = *build.global;
  std::vector<ResolveStats>& stats = build.stats;
  double resolveTime = build.resolveTime;
  ResolveStats total;
  if (statisticsRead())
  {
    for (const ResolveStats& s : stats)
      total.add(s);
    total.add(build.instanceStats); // the instances', each once whoever asked first (at the end of the resolve)
  }
  // KPP_DUMP_FILESTATS=path: each file's statistics and the instances', one line each, for finding
  // where two runs differ (tests/determinism.ps1 compares only the totals).
  if (const char* dumpPath = getenv("KPP_DUMP_FILESTATS"))
    if (FILE* f = fopen(dumpPath, "w"))
    {
      auto line = [&](const std::string& what, const ResolveStats& s)
      {
        fprintf(f, "%s types %llu/%llu/%llu names %llu/%llu/%llu/%llu/%llu exprs %llu/%llu/%llu calls %llu/%llu auto %llu\n", what.c_str(),
                (unsigned long long)s.typesResolved, (unsigned long long)s.typesDependent, (unsigned long long)s.typesUnresolved,
                (unsigned long long)s.namesLocal, (unsigned long long)s.namesMember, (unsigned long long)s.namesGlobal,
                (unsigned long long)s.namesDependent, (unsigned long long)s.namesUnresolved, (unsigned long long)s.exprsTyped,
                (unsigned long long)s.exprsDependent, (unsigned long long)s.exprsUnknown, (unsigned long long)s.callsResolved,
                (unsigned long long)s.callsAmbiguousArity, (unsigned long long)s.unknownAuto);
      };
      for (size_t i = 0; i < stats.size(); ++i)
        line(files[i].path.string(), stats[i]);
      line("<instances>", build.instanceStats);
      fclose(f);
    }
  uint64_t types = total.typesResolved + total.typesDependent + total.typesUnresolved;
  uint64_t names = total.namesLocal + total.namesMember + total.namesGlobal + total.namesDependent + total.namesUnresolved;
  uint64_t project = total.typesUnresolved + total.namesUnresolved - total.qualifiedUnresolvedStd - total.unresolvedMacroLike;
  report("resolve: %.3f s\n", resolveTime);
  report("  type names:  %llu  (%.1f%% resolved, %.1f%% dependent on template parameters, %.1f%% unresolved)\n",
         (unsigned long long)types, 100.0 * total.typesResolved / std::max<uint64_t>(1, types),
         100.0 * total.typesDependent / std::max<uint64_t>(1, types), 100.0 * total.typesUnresolved / std::max<uint64_t>(1, types));
  report("  identifiers: %llu  (%.1f%% local, %.1f%% member, %.1f%% namespace/global, %.1f%% dependent, %.1f%% unresolved)\n",
         (unsigned long long)names, 100.0 * total.namesLocal / std::max<uint64_t>(1, names),
         100.0 * total.namesMember / std::max<uint64_t>(1, names), 100.0 * total.namesGlobal / std::max<uint64_t>(1, names),
         100.0 * total.namesDependent / std::max<uint64_t>(1, names), 100.0 * total.namesUnresolved / std::max<uint64_t>(1, names));
  report("  unresolved: %llu std::, %llu macro-like, %llu other; %llu fixed-width integer names typed as builtins\n",
         (unsigned long long)total.qualifiedUnresolvedStd, (unsigned long long)total.unresolvedMacroLike,
         (unsigned long long)project, (unsigned long long)total.typesBuiltinByName);
  uint64_t members = total.membersBound + total.membersDependent + total.membersUnknownBase + total.membersNotFound;
  uint64_t exprs = total.exprsTyped + total.exprsDependent + total.exprsUnknown;
  // (The count walks every type, on the build's threads: counted only when printed, not for each `--quiet` build or
  // language-server check, kovarex 2026-11-18.)
  if (!quietOutput)
    report("check:   %zu distinct types\n", global.typeCountWithoutUnknown(options.threads));
  report("  member accesses: %llu  (%.1f%% bound to a declaration, %.1f%% dependent, %.1f%% object type unknown, %.1f%% no such member)\n",
         (unsigned long long)members, 100.0 * total.membersBound / std::max<uint64_t>(1, members),
         100.0 * total.membersDependent / std::max<uint64_t>(1, members), 100.0 * total.membersUnknownBase / std::max<uint64_t>(1, members),
         100.0 * total.membersNotFound / std::max<uint64_t>(1, members));
  report("  expressions: %llu  (%.1f%% typed, %.1f%% dependent on template parameters, %.1f%% unknown)\n",
         (unsigned long long)exprs, 100.0 * total.exprsTyped / std::max<uint64_t>(1, exprs),
         100.0 * total.exprsDependent / std::max<uint64_t>(1, exprs), 100.0 * total.exprsUnknown / std::max<uint64_t>(1, exprs));
  report("  unknown because: name %llu, object type %llu, member %llu, overload %llu, deduction %llu, auto return %llu, "
         "auto %llu, operator %llu, unsupported construct %llu\n",
         (unsigned long long)total.unknownName, (unsigned long long)total.unknownBase, (unsigned long long)total.unknownMember,
         (unsigned long long)total.unknownOverload, (unsigned long long)total.unknownDeduction, (unsigned long long)total.unknownAutoReturn,
         (unsigned long long)total.unknownAuto, (unsigned long long)total.unknownOperator, (unsigned long long)total.unknownUnsupported);
  report("  calls resolved to a function: %llu (%llu still ambiguous after conversion ranking)\n", (unsigned long long)total.callsResolved,
         (unsigned long long)total.callsAmbiguousArity);
  GlobalScope::InstantiationStats inst = build.instantiation;
  uint64_t instExprs = total.instExprsTyped + total.instExprsDependent + total.instExprsUnknown;
  report("instantiate: %zu class and %zu function template instantiations checked once each (%zu requests, %zu waits), %.3f s of CPU\n",
         inst.classes, inst.functions, inst.requests, inst.waits, inst.seconds);
  report("  %zu member bodies checked inside instantiations; %llu expressions there (%.1f%% typed, %.1f%% dependent, %.1f%% unknown)\n",
         inst.bodies, (unsigned long long)instExprs, 100.0 * total.instExprsTyped / std::max<uint64_t>(1, instExprs),
         100.0 * total.instExprsDependent / std::max<uint64_t>(1, instExprs), 100.0 * total.instExprsUnknown / std::max<uint64_t>(1, instExprs));
  if (getenv("KPP_DEPENDENCY_STATS")) // not in the normal report: a server's build prints what a new process's does
  {
    GlobalScope::DependencyStats deps = global.dependencyStats();
    report("dependencies: %zu walks, %zu declared types, %zu instances, %zu class instances, %zu scopes' relations; %zu names and %zu uses recorded\n",
           deps.walks, deps.declaredTypes, deps.instances, deps.classInstances, deps.scopes, deps.names, deps.uses);
  }
  auto placeOf = [&](const ResolveStats::Where& w) -> std::string
  {
    if (!w.file)
      return "?";
    const SourceFile& file = files[w.file->index];
    const std::vector<Token>& tokens = lexed[w.file->index].tokens;
    return file.path.string() + ":" + std::to_string(lineOf(file.text, tokens[std::min<size_t>(w.token, tokens.size() - 1)].offset));
  };
  std::vector<std::pair<uint32_t, uint32_t>> missing(total.missingMembers.begin(), total.missingMembers.end());
  std::sort(missing.begin(), missing.end(), [&](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : symbols.name(a.first) < symbols.name(b.first); }); // ties by name: symbol ids depend on the threads
  if (!missing.empty() && options.showUnresolved > 0)
    report("  most common members not found in a known class:\n");
  for (size_t i = 0; i < missing.size() && int(i) < options.showUnresolved / 2; ++i)
    report("    %6u  %-28.*s first at %s\n", missing[i].second, int(symbols.name(missing[i].first).size()),
           symbols.name(missing[i].first).data(), placeOf(total.missingMembersFirst[missing[i].first]).c_str());
  std::vector<std::pair<uint32_t, uint32_t>> unknownBase(total.unknownBaseMembers.begin(), total.unknownBaseMembers.end());
  std::sort(unknownBase.begin(), unknownBase.end(), [&](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : symbols.name(a.first) < symbols.name(b.first); }); // ties by name: symbol ids depend on the threads
  if (!unknownBase.empty() && options.showUnresolved > 0)
    report("  most common members accessed on an object of unknown type:\n");
  for (size_t i = 0; i < unknownBase.size() && int(i) < options.showUnresolved / 2; ++i)
    report("    %6u  %.*s\n", unknownBase[i].second, int(symbols.name(unknownBase[i].first).size()), symbols.name(unknownBase[i].first).data());
  if (options.showWhy > 0)
    report("%s", whyReport(total, symbols, options.showWhy).c_str());
  if (options.showUnresolved > 0)
    report("  most common unresolved names:\n");
  std::vector<std::pair<uint32_t, uint32_t>> top(total.unresolvedSymbols.begin(), total.unresolvedSymbols.end());
  std::sort(top.begin(), top.end(), [&](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : symbols.name(a.first) < symbols.name(b.first); }); // ties by name: symbol ids depend on the threads
  global.askBaseQuestionsLeft();
  // (no code generated: no function counts as emitted, as in a build from scratch, whatever a kept
  // program's last code generator emitted)
  if (build.parseErrors && generatesCode(options))
  {
    fprintf(stderr, "error: %zu parse error(s): no code generated\n", build.parseErrors);
    global.setCodeGenerated(false);
    reportCheckerErrors(global);
    reportPassWarnings(options); // (the files that parsed have theirs, as below)
    build.codegenBehind = true;
  }
  else if (!build.clashes.empty() && generatesCode(options))
  {
    // (a name two entities claim is looked up as one of them: what codegen made of it would only
    // add errors that follow from the clash)
    fprintf(stderr, "error: %zu top-level name(s) declared twice: no code generated\n", build.clashes.size());
    global.setCodeGenerated(false);
    reportCheckerErrors(global);
    // (the fix passes' warnings, as below: until 2026-12-01 none here, so OpenTTD's conversion, whose headers declare
    // the typedefs Node and Edge twice, had its `this` pass qualify no bare static member: language/
    // this_warnings_beside_a_name_declared_twice)
    reportPassWarnings(options);
    build.codegenBehind = true;
  }
  else if (generatesCode(options) && !options.keepGoing && global.anyClassAsksItself())
  {
    // (nobody is told the bases of a class whose base clause depends on it: what codegen made of it would only add errors that
    // follow from that one. With --keep-going it runs, as below)
    global.setCodeGenerated(false);
    size_t errors = reportCheckerErrors(global);
    fprintf(stderr, "error: %zu error(s) before code generation: no code generated\n", errors);
    reportPassWarnings(options);
    build.codegenBehind = true;
  }
  else if (generatesCode(options) && options.check && !options.keepGoing && global.hasCheckerErrorsCodegenFails())
  {
    // kpp --check (`kpp --lsp`'s checks) of a program the front end found errors in: the front end's errors are the
    // answer, codegen's own come once they are fixed. The next check that generates code emits what changed meanwhile
    // (codegenBehind): a compile server's kept session is left as it was, and follows every edit since. Codegen keeps no
    // session across an error that follows from a checker error (the code it cannot emit is no function's own), so
    // running it here generated the whole program, and the clean check after it again, having no session: typing
    // through an error in a game test took 2.5 s and then 2.0 s on 32 threads, the game with 264 errors 17-22 s a check.
    // Errors that codegen fails at nothing of (a name declared and never used: a local being typed) leave it to run: it
    // keeps its session and follows the edit, and its own errors show beside them (`i32 n = "s";`). With --keep-going it
    // runs whatever the front end found: the whole list of a program being converted in one go.
    global.setCodeGenerated(false);
    size_t errors = reportCheckerErrors(global);
    fprintf(stderr, "error: %zu error(s) before code generation: no code generated (--check)\n", errors);
    // (the fix passes' warnings the walks noted: until 2026-11-22 printed after codegen only, so a check with errors had
    // none, and Unreal's conversion's nullptr pass wrote no nullptr)
    reportPassWarnings(options);
    build.codegenBehind = true;
  }
  else if (generatesCode(options))
    runCodegen(build);
  else if (options.convertDir.empty())
  {
    reportCheckerErrors(global);
    reportAccessWarnings(build);
    reportReturnCopyWarnings(build);
    if (!options.runBuild.empty() && !codegenExit)
    {
      // `--run-build debug,release`: build.kpp's description of each configuration, computed by
      // the interpreter, on stdout one after the other.
      for (size_t start = 0; start <= options.runBuild.size() && !codegenExit;)
      {
        size_t comma = std::min(options.runBuild.find(',', start), options.runBuild.size());
        std::string error;
        if (std::optional<std::string> text = global.runBuild(std::string_view(options.runBuild).substr(start, comma - start), error, options.threads))
          fwrite(text->data(), 1, text->size(), stdout);
        else
        {
          fprintf(stderr, "error: %s\n", error.c_str());
          codegenExit = 1;
        }
        start = comma + 1;
      }
    }
  }
  if (!options.convertDir.empty())
  {
    std::vector<std::filesystem::path> roots(options.roots.begin(), options.roots.end());
    setConvertLibraries(options.convertLibraries);
    std::string summary =
      convertToKpp(convertInputs(build), global, symbols, roots, options.convertDir, options.overridesDir, options.configuration, options.conversionLibrary,
                   options.convertBase);
    report("convert: %s\n%s", options.convertDir.c_str(), summary.c_str());
    if (charSignWarningsOn())
    {
      // (a build with -funsigned-char: each place where kpp's signed char changes a result, for a fix by hand to unsigned
      // char, u8; the conversion changes none)
      std::vector<std::string> warnings = takeCharSignWarnings();
      fflush(stdout); // (after the summary, in a log of both)
      for (const std::string& w : warnings)
        fprintf(stderr, "%s\n", w.c_str());
      fprintf(stderr, "char sign: %zu place(s) where a char's value of 128 to 255 gives another result in kpp, whose char is signed, than in "
              "this build, whose char is unsigned (-funsigned-char): write unsigned char (u8) there\n", warnings.size());
    }
    if (convertErrorCount())
      codegenExit = 1;
    reportAccessWarnings(build); // over the C++ the conversion read, its friends still declared
  }
  for (size_t i = 0; i < top.size() && int(i) < options.showUnresolved; ++i)
    report("    %6u  %-28.*s first at %s\n", top[i].second, int(symbols.name(top[i].first).size()),
           symbols.name(top[i].first).data(), placeOf(total.unresolvedFirst[top[i].first]).c_str());
  // Done: end the process without freeing what it built. The destructors of the syntax trees,
  // the types, the instances and the IR text cost about 5 s on the full game (docs/compile-speed.md,
  // "A clean build"), and the operating system takes the memory back at once. Everything the run
  // writes is closed by now. A compile server answers its client here and frees afterwards.
  if (options.packages)
  {
    std::vector<std::filesystem::path> paths;
    for (const SourceFile& f : files)
      paths.push_back(f.path);
    printPackages(build.packages, paths, parsed, symbols);
  }
  if (!options.dumpTokens)
    buildDone(codegenExit);
}

double seconds(std::chrono::steady_clock::duration d)
{
  return std::chrono::duration<double>(d).count();
}

void reportLex(size_t fileCount, const FileStats& total, size_t symbolCount, unsigned threads, double collectTime, double lexTime)
{
  report("files:   %zu\n", fileCount);
  report("bytes:   %llu (%.1f MB)\n", (unsigned long long)total.bytes, total.bytes / 1e6);
  report("lines:   %llu\n", (unsigned long long)total.lines);
  report("tokens:  %llu\n", (unsigned long long)total.tokens);
  report("symbols: %zu distinct identifiers\n", symbolCount);
  report("errors:  %llu\n", (unsigned long long)total.errors);
  report("threads: %u\n", threads);
  report("read:    %.3f s\n", collectTime);
  report("lex:     %.3f s  (%.0f MB/s, %.1f M lines/s, %.1f M tokens/s)\n", lexTime, total.bytes / 1e6 / lexTime,
         total.lines / 1e6 / lexTime, total.tokens / 1e6 / lexTime);
}
}
