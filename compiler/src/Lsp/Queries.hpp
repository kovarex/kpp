#pragma once
// Part of kpp --lsp: lsp.cpp includes it where it was, after Server, whose queries of the kept program these answer by
// name (docs/ide.md, "Code queries"): what `kpp query` and `kpp --mcp` give an agent. An answer is text: one line per
// item, each place path:line, paths from the project's folder (the standard library's as they are).

// A tool and its parameters: the one list kpp query's command line, kpp --mcp's tool list and the checks of a request
// read. A positional parameter is the word after the tool's name on the command line.
struct QueryParameter
{
  const char* name;
  const char* type; // string, integer, boolean
  const char* description;
  bool positional = false;
  bool required = false;
  const char* values = nullptr; // a string's allowed values, comma-separated (null: any)
};

struct QueryTool
{
  const char* name;
  const char* description;
  std::vector<QueryParameter> parameters;
};

const std::vector<QueryTool>& queryTools()
{
  static const char* name = "A declaration's name as code writes it: Inserter, Inserter::update, shapes::Box::area (the tail of a qualified name "
                            "is enough)";
  static const char* line = "Of several declarations so named, the one whose name is on this line (as find or declaration gives it)";
  static const std::vector<QueryTool> tools = {
    {"find",
     "Declarations whose names match a text: exact names first, then names starting with it and names holding it (names holding its "
     "letters in order only when none holds it). One line each: kind, qualified name, path:line. A text with :: looks in the scopes "
     "so named (Box::ar), and Box:: lists Box's names.",
     {{"query", "string", "The text a name matches", true, true}, {"limit", "integer", "At most this many lines (default 50)"}}},
    {"declaration",
     "Each declaration of a name as written (a function's signature, a type alias's type, a variable's type and initializer), with its "
     "kind, qualified name, place and comment, and a function's definition's place when that is elsewhere.",
     {{"name", "string", name, true, true}}},
    {"members",
     "A class's, struct's or enum's members: its types, its data members with their initializers and its member functions, each with its "
     "line, its access (in a class), its declaration and the first line of its comment. inherited: its bases' public and protected members "
     "too, base by base, an overridden one listed once.",
     {{"name", "string", name, true, true},
      {"what", "string", "fields, methods or types alone (default all)", false, false, "all,fields,methods,types"},
      {"inherited", "boolean", "The bases' members too"},
      {"filter", "string", "Only the members whose names hold this text (any case)"}}},
    {"references",
     "Every use of a declaration as the compiler resolved it, not a text search: by file, each use with its line, the function it is in "
     "and the line's text; a variable's, data member's or parameter's each marked read or write (write: it can change the value: "
     "assigned, ++, a non-const method called on it, passed by non-const reference or address). A virtual function's include the calls "
     "through what it overrides and its overrides' uses; a constructor's, the objects it builds. Places where the name appears and the "
     "compiler resolved nothing (code this cell does not compile: an `if constexpr` branch, a `when`; a template no instance uses) are "
     "listed after them, apart.",
     {{"name", "string", name, true, true},
      {"line", "integer", line},
      {"limit", "integer", "At most this many uses (default 200)"},
      {"access", "string", "A variable's, data member's or parameter's reads alone, or writes alone", false, false, "read,write"}}},
    {"callers",
     "The functions that use a declaration, each once, with its number of uses and the place of its first: references by function "
     "(of a variable or data member, those that write it say so).",
     {{"name", "string", name, true, true},
      {"line", "integer", line},
      {"limit", "integer", "At most this many functions (default 200)"},
      {"access", "string", "The functions that read a variable, data member or parameter, or those that write it", false, false, "read,write"}}},
    {"body",
     "A declaration's whole text with its line numbers, its comment above it: a function's definition, a class's or an enum's, a "
     "variable's with its initializer.",
     {{"name", "string", name, true, true}, {"line", "integer", line}, {"limit", "integer", "At most this many lines of each (default 400)"}}},
    {"implementations",
     "A class's derived classes at every depth, or a virtual member function's overrides in them, each with its place.",
     {{"name", "string", name, true, true}, {"line", "integer", line}}},
    {"outline",
     "A file's declarations, nested as they are: each with its line, kind and declaration.",
     {{"path", "string", "The file's path: from the project's folder, or absolute", true, true}}},
    {"check",
     "The program's errors and warnings as its files are now (path:line:column: severity: message), and what was checked: the target, "
     "the configuration, whether with its tests.",
     {}},
  };
  return tools;
}

struct Queries
{
  Server& server;
  const KeptProgram& program;
  fs::path folder; // places are written from it

  GlobalScope& global() const { return *this->program.global; }

  // ---- places ----

  std::string pathOf(const ParsedFile* f) const
  {
    std::error_code ec;
    fs::path path = fs::absolute(fs::path(f->path), ec).lexically_normal();
    fs::path relative = path.lexically_relative(this->folder);
    if (!relative.empty() && relative.begin()->string() != "..")
      return relative.generic_string();
    return path.generic_string();
  }

  size_t lineOf(const ParsedFile* f, uint32_t token) { return this->server.startsOf(f).line((*f->tokens)[token].offset); }

  static bool hasTokens(const Decl* d) { return d->file && d->file->tokens && !d->file->tokens->empty() && !d->file->path.empty() && d->file->path[0] != '<'; }

  // The token a declaration's place is: its name's, else its first.
  static uint32_t placeToken(const Decl* d)
  {
    uint32_t t = declarationNameToken(d);
    return t != UINT32_MAX && t < d->file->tokens->size() ? t : std::min<uint32_t>(d->token, uint32_t(d->file->tokens->size() - 1));
  }

  std::string place(const Decl* d)
  {
    if (!hasTokens(d))
      return "(built in)";
    return this->pathOf(d->file) + ":" + std::to_string(this->lineOf(d->file, placeToken(d)));
  }

  // A file's line (from 1) without the spaces at its ends, cut at limit bytes (at a character's start).
  std::string lineText(const ParsedFile* f, size_t line, size_t limit = 160)
  {
    const LineStarts& starts = this->server.startsOf(f);
    if (line == 0 || line > starts.size())
      return std::string();
    size_t from = starts[line - 1], to = line < starts.size() ? starts[line] : f->text.size();
    while (from < to && (f->text[from] == ' ' || f->text[from] == '\t'))
      ++from;
    while (to > from && (f->text[to - 1] == ' ' || f->text[to - 1] == '\t' || f->text[to - 1] == '\r' || f->text[to - 1] == '\n'))
      --to;
    std::string text(f->text.substr(from, to - from));
    if (text.size() <= limit)
      return text;
    size_t cut = limit;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
      --cut;
    return text.substr(0, cut) + "...";
  }

  // ---- names ----

  // A qualified name the parser wrote (parseTest, parseGenerate, a suite's namespace; a --tests build's renamed main) as
  // the code that made it writes it: a test's function or its fixture's body `test SUITE::NAME`, a generator's body
  // `generate SUITE::NAME`, a suite's namespace SUITE, the program's main `main`. Any other name as it is.
  static std::string shownName(const std::string& name)
  {
    if (name.find("__kpp_") == std::string::npos)
      return name;
    // `NAME__<16 hex digits>_<count>` (testSuffix): NAME, which may hold `__` itself
    auto written = [](const std::string& rest)
    {
      size_t last = rest.rfind('_');
      size_t mark = last != std::string::npos && last >= 18 ? last - 18 : std::string::npos;
      return mark != std::string::npos && rest.compare(mark, 2, "__") == 0 ? rest.substr(0, mark) : rest;
    };
    std::vector<std::string> parts;
    for (size_t from = 0;;)
    {
      size_t colons = name.find("::", from);
      parts.push_back(name.substr(from, colons == std::string::npos ? std::string::npos : colons - from));
      if (colons == std::string::npos)
        break;
      from = colons + 2;
    }
    std::string word, out;
    for (size_t i = 0; i < parts.size(); ++i)
    {
      std::string part = parts[i];
      if (part == "__kpp_program_main")
        part = "main";
      else if (part.compare(0, 12, "__kpp_suite_") == 0)
        part = part.substr(12);
      else if (part.compare(0, 11, "__kpp_test_") == 0)
        word = "test", part = written(part.substr(11));
      else if (part.compare(0, 14, "__kpp_fixture_") == 0 || part.compare(0, 16, "__kpp_generator_") == 0)
      {
        bool fixture = part[6] == 'f';
        word = fixture ? "test" : "generate";
        part = written(part.substr(fixture ? 14 : 16));
        if (i + 1 < parts.size() && (parts[i + 1] == "__kpp_body" || parts[i + 1] == "__kpp_generate"))
          ++i;
      }
      out += (out.empty() ? "" : "::") + part;
    }
    return word.empty() ? out : word + " " + out;
  }

  // What the parser and the driver write that no code names, which an answer never shows: a test's, a generator's and a
  // suite's registration; a fixture's or a generator's class (the test is its body, __kpp_body), its constructor and
  // the function that runs it (each of whose tokens stands at the test's place); the driver's sources' (the test runner's).
  static bool hidden(const Decl* d, const std::string& own)
  {
    if (d->file && isGeneratedSource(d->file->path))
      return true;
    if (own.compare(0, 6, "__kpp_") != 0 || own == "__kpp_program_main" || own == "__kpp_body" || own == "__kpp_generate")
      return false;
    if (own.find("_registered_") != std::string::npos || own.compare(0, 14, "__kpp_fixture_") == 0 || own.compare(0, 16, "__kpp_generator_") == 0 ||
        own.compare(0, 15, "__kpp_generate_") == 0)
      return true;
    return own.compare(0, 11, "__kpp_test_") == 0 && atOnePlace(d);
  }

  // Whether each token of a declaration stands at one place: the parser wrote it all (Parser::synthesize).
  static bool atOnePlace(const Decl* d)
  {
    if (!d->file || !d->file->tokens || d->endToken <= d->token + 1)
      return false;
    const std::vector<Token>& tokens = *d->file->tokens;
    size_t end = std::min<size_t>(d->endToken, tokens.size());
    for (size_t t = d->token + 1; t < end; ++t)
      if (tokens[t].offset != tokens[d->token].offset)
        return false;
    return true;
  }

  // A symbol's own name and scope as code writes them (shownName's): false for one an answer never shows.
  static bool written(const Server::Cache::Symbol& s, std::string& own, std::string& container)
  {
    if (hidden(s.decl, s.name))
      return false;
    std::string full = shownName(s.container.empty() ? s.name : s.container + "::" + s.name);
    for (const char* word : {"test ", "generate "})
      if (full.compare(0, strlen(word), word) == 0)
        full = full.substr(strlen(word));
    size_t colons = full.rfind("::");
    own = colons == std::string::npos ? full : full.substr(colons + 2);
    container = colons == std::string::npos ? std::string() : full.substr(0, colons);
    return true;
  }

  // Calls f(symbol, own, lower, container) for each symbol an answer shows, with its names as code writes them.
  template<class F>
  void eachSymbol(F f)
  {
    this->server.knowSymbols(this->program);
    std::string own, lowered, container;
    for (const Server::Cache::Symbol& s : this->server.cache.symbols)
    {
      if (s.name.find("__kpp_") == std::string::npos && s.container.find("__kpp_") == std::string::npos && !(s.decl->file && isGeneratedSource(s.decl->file->path)))
      {
        f(s, s.name, s.lower, s.container);
        continue;
      }
      if (!written(s, own, container))
        continue;
      lowered = lower(own);
      f(s, own, lowered, container);
    }
  }

  // A written name without the word that says what it is (`test Box`, `suite Counting`: Box, Counting).
  static std::string withoutWord(const std::string& name)
  {
    for (const char* word : {"test ", "generate ", "suite "})
      if (name.compare(0, strlen(word), word) == 0)
        return name.substr(strlen(word));
    return name;
  }

  std::string qualified(Decl* d) { return shownName(this->server.qualifiedNameShown(this->program, d)); }

  // A declaration's kind and qualified name, as an answer's line starts: `function Box::grow`, `test Counting::Empty`,
  // `suite Counting`.
  std::string title(Decl* d)
  {
    std::string name = this->qualified(d);
    if (name.compare(0, 5, "test ") == 0 || name.compare(0, 9, "generate ") == 0)
      return name;
    if (d->kind == NodeKind::NamespaceDecl && declarationName(d, *this->program.symbols).compare(0, 12, "__kpp_suite_") == 0)
      return "suite " + name;
    return std::string(this->server.kindWord(d)) + " " + name;
  }

  // A member the parser writes (an enum's checkValid, its UnderlyingType when none is written): it starts at its owner's
  // first token, or each of its tokens stands at one place.
  static bool writtenByParser(const Decl* m, const Decl* owner) { return (owner && m->token == owner->token && m->file == owner->file) || atOnePlace(m); }

  // The `super` a class gets (Parser::implicitSuper): its first base, which no code declares.
  static bool isImplicitSuper(const Decl* d) { return d->kind == NodeKind::UsingAliasDecl && (d->flags & DF_Implicit); }

  // What a class's head says after its name: ` final`, its bases as written (` : public Shape, public Labelled`), else
  // nothing.
  std::string basesOf(const Decl* d)
  {
    if (d->kind != NodeKind::ClassDecl)
      return std::string();
    std::string written = this->text(d, false);
    size_t colon = written.find(" : ");
    std::string head = written.substr(0, colon);
    bool isFinal = head.size() > 6 && head.compare(head.size() - 6, 6, " final") == 0;
    return (isFinal ? " final" : "") + (colon == std::string::npos ? std::string() : written.substr(colon));
  }

  // The function a token of f is in (a test's, as written), else the class whose member's initializer it is in, else
  // "(file scope)".
  std::string enclosing(const ParsedFile* f, uint32_t token)
  {
    if (FunctionDecl* function = enclosingFunction(f->decls, token))
      return this->qualified(function);
    if (Decl* type = enclosingType(this->program.global, f->decls, token, nullptr))
      return this->qualified(type);
    return "(file scope)";
  }

  static bool isType(const Decl* d)
  {
    return d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl || d->kind == NodeKind::NamespaceDecl;
  }

  static std::string lower(std::string s)
  {
    for (char& c : s)
      c = char(tolower((unsigned char)c));
    return s;
  }

  static bool scopeMatches(const std::string& container, const std::string& scope)
  {
    return scope.empty() || container == scope ||
           (container.size() > scope.size() + 2 && container.compare(container.size() - scope.size(), scope.size(), scope) == 0 &&
            container.compare(container.size() - scope.size() - 2, 2, "::") == 0);
  }

  // A name as code writes it, in parts (`shapes::Box::area`: shapes, Box, area), without template arguments, a call's
  // parentheses and spaces; an operator's name whole (`Box::operator==`). Empty when there is no name.
  static std::vector<std::string> nameParts(const std::string& written)
  {
    std::string name;
    size_t op = written.find("operator");
    std::string head = op == std::string::npos ? written : written.substr(0, op);
    int depth = 0;
    for (char c : head)
    {
      if (c == '(' && depth == 0)
        break;
      if (c == '<')
        ++depth;
      else if (c == '>')
        depth = std::max(0, depth - 1);
      else if (depth == 0 && c != ' ' && c != '\t')
        name += c;
    }
    if (op != std::string::npos)
      for (char c : written.substr(op))
        if (c != ' ' && c != '\t')
          name += c;
    std::vector<std::string> parts;
    size_t from = name.compare(0, 2, "::") == 0 ? 2 : 0;
    while (from <= name.size())
    {
      size_t colons = name.find("::", from);
      // (an operator's own `::`-free spelling: `operator()`, `operator<=>`)
      if (colons != std::string::npos && name.compare(from, 8, "operator") == 0)
        colons = std::string::npos;
      std::string part = name.substr(from, colons == std::string::npos ? std::string::npos : colons - from);
      if (!part.empty())
        parts.push_back(part);
      if (colons == std::string::npos)
        break;
      from = colons + 2;
    }
    return parts;
  }

  // A qualified name without its template arguments (`StaticWakeable<3>`: StaticWakeable), as a template's members' scope
  // is written.
  static std::string withoutArguments(const std::string& name)
  {
    std::string out;
    int depth = 0;
    for (char c : name)
      if (c == '<')
        ++depth;
      else if (c == '>')
        depth = std::max(0, depth - 1);
      else if (depth == 0)
        out += c;
    return out;
  }

  // The declarations a written name means (lookup's), one per declaration with its others (canonical), in the
  // source's order: the program's names whose last part is the name's and whose scopes end with the rest. An
  // unqualified name that names a type means the type, not its constructors. An enum's member functions too (the
  // symbols' list has its enumerators), and a class's member that only a base declares, the nearest base's. None:
  // error says so, with the names most like it.
  std::vector<Decl*> lookup(const std::string& name, std::string& error)
  {
    std::vector<std::string> parts = nameParts(withoutWord(name));
    if (parts.empty())
    {
      error = "no name given";
      return {};
    }
    std::string last = parts.back(), scope;
    for (size_t i = 0; i + 1 < parts.size(); ++i)
      scope += (i ? "::" : "") + parts[i];
    std::vector<Decl*> found;
    auto add = [&](Decl* d)
    {
      Decl* one = this->server.canonical(this->global(), d);
      if (std::find(found.begin(), found.end(), one) == found.end())
        found.push_back(one);
    };
    this->eachSymbol([&](const Server::Cache::Symbol& s, const std::string& own, const std::string&, const std::string& container)
    {
      if (own == last && scopeMatches(container, scope))
        add(s.decl);
    });
    if (found.empty() && !scope.empty())
    {
      std::string inner;
      for (Decl* owner : this->lookup(scope, inner))
        if (owner->kind == NodeKind::EnumDecl)
          for (Decl* m : static_cast<EnumDecl*>(owner)->members)
            if (declarationName(m, *this->program.symbols) == last)
              add(m);
    }
    if (found.empty() && !scope.empty())
    {
      // A class's member that a base of it declares, as C++ finds Inserter::isActive in UpdatableEntity: the nearest
      // base's.
      std::string inner;
      for (Decl* owner : this->lookup(scope, inner))
      {
        if (owner->kind != NodeKind::ClassDecl || !found.empty())
          continue;
        std::vector<ClassDecl*> chain;
        this->server.classesOf(this->global(), owner, chain);
        std::vector<std::string> bases;
        for (size_t i = 1; i < chain.size(); ++i)
          bases.push_back(withoutArguments(this->qualified(chain[i])));
        size_t nearest = bases.size();
        std::vector<std::pair<size_t, Decl*>> inherited;
        this->eachSymbol([&](const Server::Cache::Symbol& s, const std::string& own, const std::string&, const std::string& container)
        {
          if (own == last)
            for (size_t i = 0; i < bases.size(); ++i)
              if (container == bases[i])
              {
                inherited.push_back({i, s.decl});
                nearest = std::min(nearest, i);
              }
        });
        for (const auto& [i, d] : inherited)
          if (i == nearest)
            add(d);
      }
    }
    if (found.empty())
    {
      error = "nothing is named " + name + this->namesLike(last, scope);
      return {};
    }
    if (parts.size() == 1 && std::any_of(found.begin(), found.end(), isType))
      found.erase(std::remove_if(found.begin(), found.end(), [](Decl* d) { return !isType(d); }), found.end());
    std::sort(found.begin(), found.end(), [](const Decl* a, const Decl* b)
              { return std::make_pair(a->file ? a->file->index : 0, a->token) < std::make_pair(b->file ? b->file->index : 0, b->token); });
    return found;
  }

  // The names most like a name that is not there: of any case, else starting with it, else holding it; at most five.
  std::string namesLike(const std::string& last, const std::string& scope)
  {
    std::string want = lower(last), wantScope = lower(scope);
    std::vector<std::pair<std::pair<int, size_t>, const Server::Cache::Symbol*>> ranked;
    this->eachSymbol([&](const Server::Cache::Symbol& s, const std::string& own, const std::string& lowered, const std::string& container)
    {
      if (!wantScope.empty() && !scopeMatches(lower(container), wantScope))
        return;
      int rank = lowered == want ? 0 : lowered.compare(0, want.size(), want) == 0 ? 1 : lowered.find(want) != std::string::npos ? 2 : -1;
      if (rank >= 0)
        ranked.push_back({{rank, own.size()}, &s});
    });
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string out;
    for (size_t k = 0; k < ranked.size() && k < 5; ++k)
    {
      const Server::Cache::Symbol& s = *ranked[k].second;
      out += (k ? "\n  " : "; names like it:\n  ") + this->title(s.decl) + "  " + this->place(s.decl);
    }
    return out;
  }

  // Of several declarations, the one at line (its name's or its definition's line); all when line is 0.
  std::vector<Decl*> atLine(std::vector<Decl*> found, int64_t line, const std::string& name, std::string& error)
  {
    if (line <= 0 || found.empty())
      return found;
    std::vector<Decl*> kept;
    for (Decl* d : found)
    {
      Decl* defined = this->global().definitionOf(d);
      for (Decl* x : {d, defined})
        if (x && hasTokens(x) && int64_t(this->lineOf(x->file, placeToken(x))) == line)
        {
          kept.push_back(d);
          break;
        }
    }
    if (kept.empty())
    {
      error = "no declaration of " + name + " is on line " + std::to_string(line) + "; its declarations:";
      for (Decl* d : found)
        error += "\n  " + this->title(d) + "  " + this->place(d);
    }
    return kept;
  }

  // ---- texts ----

  // The text from token a to token b (inclusive) of f, its spaces and line breaks one space, cut at limit bytes.
  static std::string spelled(const ParsedFile* f, uint32_t a, uint32_t b, size_t limit = 200)
  {
    const std::vector<Token>& tokens = *f->tokens;
    if (a > b || b >= tokens.size())
      return std::string();
    std::string out;
    bool space = false;
    for (size_t i = tokens[a].offset; i < size_t(tokens[b].offset) + tokens[b].length && i < f->text.size(); ++i)
    {
      char c = f->text[i];
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
        space = !out.empty();
      else
      {
        if (space)
          out += ' ';
        space = false;
        out += c;
      }
      if (out.size() >= limit)
      {
        out += "...";
        break;
      }
    }
    return out;
  }

  // A variable's or data member's initializer as written (` = 1`, `{2, 3}`), empty for none: from its name to the end
  // of its declarator.
  std::string initializerOf(const Decl* d)
  {
    if (d->kind != NodeKind::VariableDecl || !hasTokens(d) || !static_cast<const VariableDecl*>(d)->init)
      return std::string();
    const std::vector<Token>& tokens = *d->file->tokens;
    uint32_t name = declarationNameToken(d);
    if (name == UINT32_MAX || name + 1 >= tokens.size())
      return std::string();
    uint32_t from = name + 1, end = from;
    int depth = 0;
    for (; end < tokens.size(); ++end)
    {
      const Token& t = tokens[end];
      if (t.getKind() != TokenKind::Punctuator)
        continue;
      P p = P(t.id);
      if (p == P::LParen || p == P::LBracket || p == P::LBrace)
        ++depth;
      else if ((p == P::RParen || p == P::RBracket || p == P::RBrace) && --depth < 0)
        break;
      else if (depth == 0 && (p == P::Comma || p == P::Semi))
        break;
    }
    if (end <= from)
      return std::string();
    std::string text = spelled(d->file, from, end - 1, 120);
    return text.empty() ? text : (text[0] == '=' ? " " : "") + text;
  }

  // What a declaration is, as its declaration writes it: hover's text, with a variable's initializer and, with
  // prefix, what is written before it (a template's header, attributes).
  std::string text(const Decl* d, bool prefix)
  {
    std::string out = this->server.declarationText(this->program, d);
    // (a --tests build's main, renamed)
    if (size_t at = out.find("__kpp_program_main"); at != std::string::npos)
      out.replace(at, 18, "main");
    if (d->kind == NodeKind::VariableDecl && out.find("  // ") == std::string::npos)
      out += this->initializerOf(d);
    if (prefix && hasTokens(d))
    {
      uint32_t start = this->server.prefixedStart(this->program, *d->file->tokens, d);
      if (start < d->token)
        out = spelled(d->file, start, d->token - 1) + " " + out;
    }
    return out;
  }

  // A declaration's comment (hover's), else its other declaration's (the in-class one of a member defined outside it, a
  // class's definition's).
  std::string comment(Decl* d)
  {
    std::string text = this->server.docComment(this->program, d);
    if (text.empty())
      if (Decl* one = this->server.canonical(this->global(), d); one != d)
        text = this->server.docComment(this->program, one);
    if (text.empty())
      if (Decl* defined = this->global().definitionOf(d); defined && defined != d)
        text = this->server.docComment(this->program, defined);
    return text;
  }

  static std::string firstLine(const std::string& text)
  {
    size_t end = text.find('\n');
    return end == std::string::npos ? text : text.substr(0, end) + " ...";
  }

  // Each line of a comment after indent and `// `.
  static std::string commentLines(const std::string& text, const std::string& indent)
  {
    std::string out;
    size_t from = 0;
    while (from <= text.size())
    {
      size_t end = text.find('\n', from);
      std::string line = text.substr(from, end == std::string::npos ? std::string::npos : end - from);
      out += "\n" + indent + (line.empty() ? "//" : "// " + line);
      if (end == std::string::npos)
        break;
      from = end + 1;
    }
    return out;
  }

  // A note after an answer while the program has errors: what they leave unresolved is not in it.
  std::string errorsNote()
  {
    size_t errors = 0;
    for (const auto& [key, entry] : this->server.checkedDiagnostics)
      for (const Diagnostic& d : entry.second)
        errors += d.severity == 1;
    if (!errors)
      return std::string();
    return "\nnote: the program has " + std::to_string(errors) + (errors == 1 ? " error" : " errors") +
           " now (check lists them): a use in code an error leaves unresolved is not above";
  }

  // ---- the tools ----

  std::string find(const std::string& query, size_t limit, std::string& error)
  {
    std::vector<std::string> parts = nameParts(withoutWord(query));
    if (parts.empty())
    {
      error = "no text given";
      return std::string();
    }
    // (`Box::`: every name in Box)
    if (std::string trimmed = query; trimmed.erase(trimmed.find_last_not_of(" \t") + 1).size() >= 2 && trimmed.compare(trimmed.size() - 2, 2, "::") == 0)
      parts.push_back(std::string());
    std::string want = lower(parts.back()), scope;
    for (size_t i = 0; i + 1 < parts.size(); ++i)
      scope += (i ? "::" : "") + lower(parts[i]);
    // Exact names first, then prefixes and substrings, shorter first (workspaceSymbols'); the text's letters in order
    // only when no name holds the text.
    struct Ranked
    {
      int rank;
      std::string own, container;
      const Server::Cache::Symbol* symbol;
    };
    std::vector<Ranked> ranked;
    bool holding = false;
    this->eachSymbol([&](const Server::Cache::Symbol& s, const std::string& own, const std::string& lowered, const std::string& container)
    {
      if (!scope.empty() && !scopeMatches(lower(container), scope))
        return;
      int rank;
      if (lowered == want)
        rank = 0;
      else if (lowered.compare(0, want.size(), want) == 0)
        rank = 1;
      else if (lowered.find(want) != std::string::npos)
        rank = 2;
      else
      {
        if (holding)
          return;
        size_t q = 0;
        for (char c : lowered)
          if (q < want.size() && c == want[q])
            ++q;
        if (q < want.size())
          return;
        rank = 3;
      }
      holding = holding || rank < 3;
      ranked.push_back({rank, own, container, &s});
    });
    if (holding)
      ranked.erase(std::remove_if(ranked.begin(), ranked.end(), [](const Ranked& r) { return r.rank == 3; }), ranked.end());
    std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b)
    {
      uint32_t af = a.symbol->decl->file ? a.symbol->decl->file->index : 0, bf = b.symbol->decl->file ? b.symbol->decl->file->index : 0;
      return std::make_tuple(a.rank, a.own.size(), std::cref(a.own), std::cref(a.container), af, a.symbol->decl->token) <
             std::make_tuple(b.rank, b.own.size(), std::cref(b.own), std::cref(b.container), bf, b.symbol->decl->token);
    });
    if (ranked.empty())
    {
      error = "no name matches " + query;
      return std::string();
    }
    std::string out;
    size_t shown = std::min(ranked.size(), limit);
    for (size_t k = 0; k < shown; ++k)
    {
      Decl* d = ranked[k].symbol->decl;
      out += (k ? "\n" : "") + this->title(d) + "  " + this->place(d);
    }
    if (ranked.size() > shown)
      out += "\n... " + std::to_string(ranked.size() - shown) + " more (limit shows more; a longer text matches fewer)";
    return out;
  }

  std::string declaration(const std::string& name, std::string& error)
  {
    std::vector<Decl*> found = this->lookup(name, error);
    if (found.empty())
      return std::string();
    std::string out;
    size_t shown = std::min<size_t>(found.size(), 20);
    for (size_t k = 0; k < shown; ++k)
    {
      Decl* d = found[k];
      out += (k ? "\n" : "") + this->title(d) + "  " + this->place(d);
      out += "\n  " + this->text(d, true);
      if (std::string c = this->comment(d); !c.empty())
        out += commentLines(c, "  ");
      if (Decl* defined = this->global().definitionOf(d); defined && defined != d && hasTokens(defined))
        out += "\n  defined at " + this->place(defined);
    }
    if (found.size() > shown)
      out += "\n... " + std::to_string(found.size() - shown) + " more declarations so named: a qualified name narrows them";
    return out + this->errorsNote();
  }

  // The class or enum a name means (an alias's: the class it names), else null with error.
  Decl* typeNamed(const std::string& name, std::string& error)
  {
    std::vector<Decl*> found = this->lookup(name, error);
    for (Decl* d : found)
    {
      if (d->kind == NodeKind::UsingAliasDecl)
        if (Type* t = static_cast<UsingAliasDecl*>(d)->type; t && t->kind == NodeKind::NamedType)
          if (Decl* target = static_cast<NamedType*>(t)->resolved)
            d = target;
      if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
      {
        Decl* defined = this->global().definitionOf(d);
        return defined ? defined : d;
      }
    }
    if (!found.empty())
      error = name + " is a " + this->server.kindWord(found[0]) + " (" + this->place(found[0]) + "), not a class, struct or enum";
    return nullptr;
  }

  static const char* accessWord(const Decl* member, const Decl* owner)
  {
    Access a = member->access;
    if (a == Access::Default)
      a = owner->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(owner)->keyword == Kw::class_ ? Access::Private : Access::Public;
    return a == Access::Private ? "private" : a == Access::Protected ? "protected" : "public";
  }

  // A member function's key among its class's and its bases': its name, parameters' count and const (an override
  // hides what it overrides in the bases' lists).
  std::string memberKey(const Decl* m)
  {
    std::string key = declarationName(m, *this->program.symbols);
    if (m->kind == NodeKind::FunctionDecl)
      key += "(" + std::to_string(static_cast<const FunctionDecl*>(m)->params.size()) + ((m->flags & DF_Const) ? ") const" : ")");
    return key;
  }

  std::string members(const std::string& name, const std::string& what, bool inherited, const std::string& filter, std::string& error)
  {
    Decl* type = this->typeNamed(name, error);
    if (!type)
      return std::string();
    std::string out = this->title(type) + this->basesOf(type) + "  " + this->place(type);
    std::vector<ClassDecl*> chain;
    if (type->kind == NodeKind::ClassDecl)
      this->server.classesOf(this->global(), type, chain);
    std::set<std::string> seen;
    std::string wantFilter = lower(filter);
    // One class's (or enum's) members, in groups; from: a base's, which shows neither its private members nor what the
    // classes before it override.
    auto list = [&](Decl* owner, bool base)
    {
      bool isClass = owner->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(owner)->keyword == Kw::class_;
      std::vector<std::string> groups[4]; // enumerators, types, fields, methods
      std::vector<std::string> builtins;
      std::vector<Decl*> all;
      if (owner->kind == NodeKind::EnumDecl)
      {
        for (Decl* e : static_cast<EnumDecl*>(owner)->enumerators)
          all.push_back(e);
        for (Decl* m : static_cast<EnumDecl*>(owner)->members)
          all.push_back(m);
      }
      else
        for (Decl* m : static_cast<ClassDecl*>(owner)->members)
          all.push_back(m);
      for (Decl* m : all)
      {
        std::string own = declarationName(m, *this->program.symbols);
        // (nor the built-in `super`, which the class's line shows: its first base)
        if (own.empty() || own == "(anonymous)" || own.find("__kpp_") != std::string::npos || isImplicitSuper(m))
          continue;
        int group = m->kind == NodeKind::EnumeratorDecl ? 0 : m->kind == NodeKind::ClassDecl || m->kind == NodeKind::EnumDecl || m->kind == NodeKind::UsingAliasDecl ? 1
                  : m->kind == NodeKind::VariableDecl ? 2 : m->kind == NodeKind::FunctionDecl ? 3 : -1;
        if (group < 0 || (what == "fields" && group != 2) || (what == "methods" && group != 3) || (what == "types" && group != 1 && group != 0))
          continue;
        if (!wantFilter.empty() && lower(own).find(wantFilter) == std::string::npos)
          continue;
        const char* access = accessWord(m, owner);
        if (base && strcmp(access, "private") == 0)
          continue;
        if ((m->flags & DF_Constructor) && base)
          continue;
        if (!seen.insert(this->memberKey(m)).second && base)
          continue;
        if (m->builtin || writtenByParser(m, owner))
        {
          builtins.push_back(own + (m->kind == NodeKind::FunctionDecl ? "()" : ""));
          continue;
        }
        std::string row = "  " + (hasTokens(m) ? std::to_string(this->lineOf(m->file, placeToken(m))) + " " : std::string());
        if (isClass)
          row += std::string(access) + " ";
        row += this->text(m, false);
        if (std::string c = this->comment(m); !c.empty())
          row += "  // " + firstLine(c);
        groups[group].push_back(row);
      }
      static const char* names[4] = {"enumerators", "types", "fields", "methods"};
      std::string part;
      for (int g = 0; g < 4; ++g)
        if (!groups[g].empty())
        {
          part += "\n" + std::string(names[g]) + ":";
          for (const std::string& row : groups[g])
            part += "\n" + row;
        }
      if (!builtins.empty())
      {
        part += "\nbuilt in:";
        for (const std::string& b : builtins)
          part += " " + b;
      }
      return part;
    };
    out += list(type, false);
    if (inherited)
      for (size_t i = 1; i < chain.size(); ++i)
      {
        std::string part = list(chain[i], true);
        if (!part.empty())
          out += "\nfrom " + this->qualified(chain[i]) + " (" + this->place(chain[i]) + "):" + part;
      }
    else if (chain.size() > 1)
    {
      out += "\nbases (inherited shows their members):";
      for (size_t i = 1; i < chain.size(); ++i)
        out += (i == 1 ? " " : ", ") + this->qualified(chain[i]);
    }
    return out + this->errorsNote();
  }

  // The places that write a declaration's name where the compiler resolved nothing: in code the cell does not compile
  // (inactive: an `if constexpr` branch, a `when`, inactiveTokens), or that it resolved no name in (a template no
  // instance uses, a name of a kind it does not record). Each file's, in order.
  struct Unresolved
  {
    const ParsedFile* file;
    uint32_t token;
    bool inactive;
  };
  std::vector<Unresolved> unresolvedNames(const std::vector<Decl*>& found)
  {
    std::vector<Unresolved> out;
    // (the declarations of one name: lookup's, whose names' symbol is one; none of a constructor, an operator)
    uint32_t symbol = UINT32_MAX;
    for (Decl* d : found)
      if (!(d->kind == NodeKind::FunctionDecl && (d->flags & (DF_Constructor | DF_Destructor | DF_Operator | DF_Conversion))))
        if ((symbol = symbolOf(d)) != UINT32_MAX)
          break;
    if (symbol == UINT32_MAX)
      return out;
    std::string spelling(this->program.symbols->name(symbol));
    for (const ParsedFile* f : this->program.files)
    {
      if (!f->tokens || f->isImported || f->path.empty() || f->path[0] == '<')
        continue;
      const std::vector<Token>& tokens = *f->tokens;
      const std::vector<Occurrence>& list = this->server.occurrencesOf(f);
      std::vector<std::pair<uint32_t, uint32_t>> inactive;
      bool inactiveKnown = false;
      // By place: its first token, and whether any token there resolved (the parser's copies of a token stand at its
      // place: a fixture's class is the base and the constructor's initializer).
      std::map<size_t, std::pair<uint32_t, bool>> places;
      for (uint32_t t = 0; t < tokens.size(); ++t)
      {
        // (not a token the parser wrote with the name, which stands at another's place: a fixture's name as its text)
        if (!sameIdentifier(tokens[t], symbol) || f->text.compare(tokens[t].offset, spelling.size(), spelling) != 0)
          continue;
        auto it = std::lower_bound(list.begin(), list.end(), t, [](const Occurrence& o, uint32_t token) { return o.token < token; });
        auto [place, fresh] = places.emplace(tokens[t].offset, std::make_pair(t, false));
        place->second.second = place->second.second || (it != list.end() && it->token == t);
        (void)fresh;
      }
      for (const auto& [offset, place] : places)
      {
        if (place.second)
          continue;
        uint32_t t = place.first;
        if (!inactiveKnown)
        {
          inactive = this->server.inactiveTokens(*f);
          inactiveKnown = true;
        }
        bool off = std::any_of(inactive.begin(), inactive.end(), [&](const auto& r) { return t >= r.first && t < r.second; });
        out.push_back({f, t, off});
      }
    }
    return out;
  }

  // Whether a declaration's uses are reads and writes: a variable's, a data member's, a parameter's.
  static bool isVariable(const Decl* d) { return d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ParamDecl; }

  // The declarations found, when access asks for reads or writes and each is a variable; else none, and why.
  bool accessFits(const std::vector<Decl*>& found, const std::string& tool, const std::string& access, std::string& error)
  {
    if (access.empty())
      return true;
    for (Decl* d : found)
      if (!isVariable(d))
      {
        error = tool + ": access is for a variable, a data member or a parameter, not " + this->title(d) + "  " + this->place(d);
        return false;
      }
    return true;
  }

  std::string references(const std::string& name, int64_t line, size_t limit, const std::string& access, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty() || !this->accessFits(found, "references", access, error))
      return std::string();
    if (found.size() > 8)
    {
      error = std::to_string(found.size()) + " declarations are named " + name + ": a qualified name or line picks one";
      for (Decl* d : found)
        error += "\n  " + this->title(d) + "  " + this->place(d);
      return std::string();
    }
    this->server.knowReferences(this->program);
    std::string out;
    size_t shownUses = 0;
    for (Decl* d : found)
    {
      std::vector<std::pair<const ParsedFile*, uint32_t>> uses = this->server.usesOf(this->program, d, false);
      // By file (as shown) and line: each line once, a write if any use on it writes, a read if any reads.
      struct Line
      {
        const ParsedFile* file;
        uint32_t token;
        bool reads = false, writes = false;
      };
      std::map<std::string, std::map<size_t, Line>> byFile;
      for (const auto& [f, token] : uses)
        if (f->tokens && !f->path.empty() && f->path[0] != '<')
        {
          Line& l = byFile[this->pathOf(f)].emplace(this->lineOf(f, token), Line{f, token}).first->second;
          (isVariable(d) && this->server.isWrite(f, token) ? l.writes : l.reads) = true;
        }
      size_t count = 0, writes = 0;
      for (auto& [path, lines] : byFile)
      {
        for (auto l = lines.begin(); l != lines.end();)
          if ((access == "write" && !l->second.writes) || (access == "read" && !l->second.reads))
            l = lines.erase(l);
          else
          {
            ++count;
            writes += l->second.writes;
            ++l;
          }
      }
      std::erase_if(byFile, [](const auto& file) { return file.second.empty(); });
      if (!out.empty())
        out += "\n";
      std::string what = access.empty() ? "use" : access;
      out += std::to_string(count) + " " + what + (count == 1 ? " of " : "s of ") + this->qualified(d);
      if (found.size() > 1)
        out += " (" + this->text(d, false) + ", " + this->place(d) + ")";
      out += " in " + std::to_string(byFile.size()) + (byFile.size() == 1 ? " file" : " files");
      if (access.empty() && isVariable(d) && count)
        out += " (" + std::to_string(writes) + (writes == 1 ? " write)" : " writes)");
      size_t left = 0;
      for (const auto& [path, lines] : byFile)
      {
        if (shownUses >= limit)
        {
          left += lines.size();
          continue;
        }
        out += "\n" + path;
        for (const auto& [at, use] : lines)
        {
          if (shownUses++ >= limit)
          {
            ++left;
            continue;
          }
          std::string kind = access.empty() && isVariable(d) ? (use.writes ? "write " : "read ") : "";
          out += "\n  " + std::to_string(at) + " " + kind + this->enclosing(use.file, use.token) + ": " + this->lineText(use.file, at);
        }
      }
      if (left)
        out += "\n... " + std::to_string(left) + " more (limit shows more)";
    }
    // (the name's: one list for its declarations)
    std::vector<Unresolved> unresolved = this->unresolvedNames(found);
    if (!unresolved.empty())
    {
      out += "\nwhere " + nameParts(withoutWord(name)).back() + " appears and the compiler resolved nothing (" + std::to_string(unresolved.size()) + "):";
      size_t k = 0;
      for (const Unresolved& u : unresolved)
      {
        if (k++ == 50)
        {
          out += "\n  ... " + std::to_string(unresolved.size() - 50) + " more";
          break;
        }
        size_t at = this->lineOf(u.file, u.token);
        out += "\n  " + this->pathOf(u.file) + ":" + std::to_string(at) + (u.inactive ? " (not compiled in this cell)" : "") + ": " +
               this->lineText(u.file, at, 120);
      }
    }
    return out + this->errorsNote();
  }

  std::string callers(const std::string& name, int64_t line, size_t limit, const std::string& access, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty() || !this->accessFits(found, "callers", access, error))
      return std::string();
    this->server.knowReferences(this->program);
    // By function: its uses' count and its first use's place, in the order of those places; whether it writes.
    struct Caller
    {
      std::string path;
      size_t line;
      size_t uses;
      bool writes = false;
    };
    std::map<std::string, Caller> callers;
    std::set<std::pair<const ParsedFile*, uint32_t>> seen;
    bool variables = true;
    for (Decl* d : found)
    {
      variables = variables && isVariable(d);
      for (const auto& [f, token] : this->server.usesOf(this->program, d, false))
      {
        if (!f->tokens || f->path.empty() || f->path[0] == '<' || !seen.insert({f, token}).second)
          continue;
        bool writes = isVariable(d) && this->server.isWrite(f, token);
        if ((access == "write" && !writes) || (access == "read" && writes))
          continue;
        std::string function = this->enclosing(f, token);
        std::string path = this->pathOf(f);
        size_t at = this->lineOf(f, token);
        auto [it, fresh] = callers.emplace(function + "\n" + path, Caller{path, at, 0});
        ++it->second.uses;
        it->second.writes = it->second.writes || writes;
        if (!fresh && std::make_pair(path, at) < std::make_pair(it->second.path, it->second.line))
          it->second.path = path, it->second.line = at;
      }
    }
    std::vector<std::pair<std::string, const Caller*>> rows;
    for (const auto& [key, c] : callers)
      rows.push_back({key.substr(0, key.find('\n')), &c});
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b)
              { return std::tie(a.second->path, a.second->line, a.first) < std::tie(b.second->path, b.second->line, b.first); });
    std::string verb = access.empty() ? "use" : access;
    std::string out = std::to_string(rows.size()) + (rows.size() == 1 ? " function " + verb + "s " : " functions " + verb + " ") + name;
    size_t shown = std::min(rows.size(), limit);
    for (size_t k = 0; k < shown; ++k)
    {
      const Caller& c = *rows[k].second;
      std::string notes = c.uses > 1 ? std::to_string(c.uses) + " uses" : "";
      if (access.empty() && variables && c.writes)
        notes += notes.empty() ? "writes" : ", writes";
      out += "\n" + rows[k].first + "  " + c.path + ":" + std::to_string(c.line) + (notes.empty() ? "" : "  (" + notes + ")");
    }
    if (rows.size() > shown)
      out += "\n... " + std::to_string(rows.size() - shown) + " more (limit shows more)";
    if (size_t n = this->unresolvedNames(found).size())
      out += "\nnote: " + nameParts(withoutWord(name)).back() + " appears in " + std::to_string(n) + (n == 1 ? " place" : " places") +
             " where the compiler resolved nothing (references lists " + (n == 1 ? "it)" : "them)");
    return out + this->errorsNote();
  }

  // The first line of the comment right above a line (its `//` lines, a `/* */` block), else line itself.
  size_t commentStart(const ParsedFile* f, size_t line)
  {
    const LineStarts& starts = this->server.startsOf(f);
    size_t first = line;
    bool inBlock = false;
    while (first > 1)
    {
      std::string above = this->lineText(f, first - 1, 100000);
      if (above.empty())
        break;
      bool endsBlock = above.size() >= 2 && above.compare(above.size() - 2, 2, "*/") == 0;
      if (inBlock || endsBlock)
      {
        --first;
        inBlock = above.compare(0, 2, "/*") != 0;
        continue;
      }
      if (above.compare(0, 2, "//") != 0)
        break;
      --first;
    }
    (void)starts;
    return first;
  }

  std::string body(const std::string& name, int64_t line, size_t limit, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty())
      return std::string();
    std::string out;
    size_t shown = std::min<size_t>(found.size(), 4);
    for (size_t k = 0; k < shown; ++k)
    {
      Decl* d = found[k];
      if (d->kind == NodeKind::NamespaceDecl)
      {
        out += (k ? "\n" : "") + std::string("namespace ") + this->qualified(d) + " is written in many places: outline gives a file's declarations";
        continue;
      }
      Decl* defined = this->global().definitionOf(d);
      Decl* shownDecl = defined && hasTokens(defined) ? defined : d;
      if (!hasTokens(shownDecl))
      {
        out += (k ? "\n" : "") + this->title(d) + " is built in: " + this->text(d, false);
        continue;
      }
      const ParsedFile* f = shownDecl->file;
      const std::vector<Token>& tokens = *f->tokens;
      uint32_t start = this->server.prefixedStart(this->program, tokens, shownDecl);
      uint32_t last = std::min<uint32_t>(std::max(shownDecl->endToken, shownDecl->token + 1), uint32_t(tokens.size())) - 1;
      // (a variable's declaration to its `;`: its endToken is its declarator's)
      if (shownDecl->kind == NodeKind::VariableDecl || shownDecl->kind == NodeKind::UsingAliasDecl || shownDecl->kind == NodeKind::EnumeratorDecl)
        for (uint32_t t = last; t < tokens.size() && t < last + 4096; ++t)
          if (tokens[t].is(P::Semi) || tokens[t].is(P::RBrace) || (shownDecl->kind == NodeKind::EnumeratorDecl && tokens[t].is(P::Comma)))
          {
            last = tokens[t].is(P::RBrace) ? t - 1 : t;
            break;
          }
      size_t firstLine = this->lineOf(f, start), lastLine = this->lineOf(f, last);
      size_t from = this->commentStart(f, firstLine);
      out += (k ? "\n" : "") + this->title(d) + "  " + this->pathOf(f) + ":" + std::to_string(firstLine) +
             (lastLine != firstLine ? "-" + std::to_string(lastLine) : std::string());
      // (a member defined outside its class: the comment of its declaration in the class)
      if (from == firstLine && shownDecl != d)
        if (std::string c = this->server.docComment(this->program, d); !c.empty())
          out += commentLines(c, "");
      for (size_t at = from; at <= lastLine; ++at)
      {
        if (at - from == limit)
        {
          out += "\n... " + std::to_string(lastLine - at + 1) + " more lines (limit shows more)";
          break;
        }
        out += "\n" + std::to_string(at) + " " + this->rawLine(f, at);
      }
    }
    if (found.size() > shown)
      out += "\n... " + std::to_string(found.size() - shown) + " more declarations so named: line picks one";
    return out + this->errorsNote();
  }

  // A file's line as it is (without its line break).
  std::string rawLine(const ParsedFile* f, size_t line)
  {
    const LineStarts& starts = this->server.startsOf(f);
    size_t from = starts[line - 1], to = line < starts.size() ? starts[line] : f->text.size();
    while (to > from && (f->text[to - 1] == '\n' || f->text[to - 1] == '\r'))
      --to;
    return std::string(f->text.substr(from, to - from));
  }

  std::string implementations(const std::string& name, int64_t line, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty())
      return std::string();
    std::string out;
    for (Decl* d : found)
    {
      if (!out.empty())
        out += "\n";
      Decl* cls = d->kind == NodeKind::ClassDecl ? d : nullptr;
      if (d->kind == NodeKind::UsingAliasDecl)
        if (Type* t = static_cast<UsingAliasDecl*>(d)->type; t && t->kind == NodeKind::NamedType)
          if (Decl* target = static_cast<NamedType*>(t)->resolved; target && target->kind == NodeKind::ClassDecl)
            cls = target;
      if (cls)
      {
        std::vector<ClassDecl*> derived = this->server.derivedOf(this->program, cls);
        out += std::to_string(derived.size()) + (derived.size() == 1 ? " class derives from " : " classes derive from ") + this->qualified(cls) +
               (derived.empty() ? "" : ", at every depth:");
        for (ClassDecl* x : derived)
          out += "\n" + this->title(x) + this->basesOf(x) + "  " + this->place(x);
        continue;
      }
      Decl* owner = d->kind == NodeKind::FunctionDecl ? this->global().owningClass(d) : nullptr;
      if (!owner || (d->flags & (DF_Constructor | DF_Static)))
      {
        out += this->qualified(d) + " is a " + this->server.kindWord(d) + ": only a class and a virtual member function have implementations";
        continue;
      }
      std::vector<std::string> rows;
      for (ClassDecl* x : this->server.derivedOf(this->program, this->server.canonical(this->global(), owner)))
        for (Decl* m : x->members)
          if (m->kind == NodeKind::FunctionDecl && this->server.sameVirtualFunction(this->global(), static_cast<FunctionDecl*>(d), static_cast<FunctionDecl*>(m)))
          {
            Decl* defined = this->global().definitionOf(m);
            rows.push_back(this->qualified(m) + "  " + this->place(defined && hasTokens(defined) ? defined : m));
          }
      bool isVirtual = (d->flags & (DF_Virtual | DF_Override)) || this->server.overrideFamily(this->program, d).size() > 1;
      out += std::to_string(rows.size()) + (rows.size() == 1 ? " override of " : " overrides of ") + this->qualified(d) +
             (found.size() > 1 ? " (" + this->text(d, false) + ", " + this->place(d) + ")" : std::string()) +
             (isVirtual ? "" : ": not virtual (a function of its name in a derived class hides it)") + (rows.empty() || !isVirtual ? "" : ":");
      for (const std::string& row : rows)
        out += "\n" + row;
    }
    return out + this->errorsNote();
  }

  std::string outline(const std::string& path, std::string& error)
  {
    std::error_code ec;
    fs::path wanted = fs::path(path).is_absolute() ? fs::path(path) : this->folder / path;
    std::string key = overlayKey(fs::absolute(wanted, ec).lexically_normal());
    const ParsedFile* file = nullptr;
    for (const ParsedFile* f : this->program.files)
      if (f->tokens && !f->path.empty() && f->path[0] != '<' && overlayKey(fs::absolute(fs::path(f->path), ec).lexically_normal()) == key)
        file = f;
    if (!file)
    {
      fs::path relative = fs::absolute(wanted, ec).lexically_normal().lexically_relative(this->folder);
      std::string shown = !relative.empty() && relative.begin()->string() != ".." ? relative.generic_string() : wanted.generic_string();
      error = shown + " is not a file of the program" + (fs::exists(wanted, ec) ? " (the cell checked does not compile it)" : " (there is no such file)");
      return std::string();
    }
    std::string out;
    size_t count = 0;
    std::function<void(Span<Decl*>, const std::string&, const Decl*)> walk = [&](Span<Decl*> decls, const std::string& indent, const Decl* owner)
    {
      for (Decl* d : decls)
      {
        if (d->file != file || !this->server.symbolKind(d) || d->builtin || writtenByParser(d, owner))
          continue;
        std::string own = declarationName(d, *this->program.symbols);
        if (own.empty())
          continue;
        if (hidden(d, own) || isImplicitSuper(d))
        {
          // (a fixture's or a generator's class: the test is its body)
          if (d->kind == NodeKind::ClassDecl)
            walk(childrenOf(d), indent, d);
          continue;
        }
        ++count;
        // (what the parser named, as written: `test Name`, `suite Name`; a kind its text starts with once: `class Box`)
        std::string shown = this->text(d, false), kind = this->server.kindWord(d);
        if (own.find("__kpp_") != std::string::npos && own != "__kpp_program_main")
          shown = this->title(d);
        else if (shown.compare(0, kind.size() + 1, kind + " ") != 0)
          shown = kind + " " + shown;
        out += "\n" + indent + std::to_string(this->lineOf(file, placeToken(d))) + " " + shown;
        walk(childrenOf(d), indent + "  ", d);
        if (d->kind == NodeKind::EnumDecl)
          walk(static_cast<EnumDecl*>(d)->members, indent + "  ", d);
      }
    };
    walk(file->decls, "", nullptr);
    return this->pathOf(file) + ": " + std::to_string(count) + (count == 1 ? " declaration" : " declarations") + out;
  }

  std::string check()
  {
    const Server& s = this->server;
    std::string cell;
    if (!s.explicitArguments.empty())
      cell = "the sources given";
    else if (s.activeCell.empty())
      cell = "the folder's files (no build.kpp)";
    else
      cell = s.cellName(s.project);
    bool tests = std::find(s.checkArguments.begin(), s.checkArguments.end(), "--tests") != s.checkArguments.end();
    std::vector<std::string> rows;
    size_t errors = 0, warnings = 0;
    for (const auto& [key, entry] : s.checkedDiagnostics)
    {
      std::string path = entry.first.string();
      if (!entry.first.empty())
      {
        std::error_code ec;
        fs::path p = fs::absolute(entry.first, ec).lexically_normal();
        fs::path relative = p.lexically_relative(this->folder);
        path = !relative.empty() && relative.begin()->string() != ".." ? relative.generic_string() : p.generic_string();
      }
      for (const Diagnostic& d : entry.second)
      {
        errors += d.severity == 1;
        warnings += d.severity == 2;
        rows.push_back(path + ":" + std::to_string(d.line) + (d.column ? ":" + std::to_string(d.column) : "") + ": " +
                       (d.severity == 1 ? "error" : d.severity == 2 ? "warning" : "note") + ": " + d.message);
      }
    }
    std::string out = "checked " + cell + (tests ? ", with its tests" : "") + ": ";
    if (rows.empty() && !s.shownFailure.empty())
      return out + "the check failed with no diagnostic: " + s.shownFailure;
    out += rows.empty() ? "no errors" : std::to_string(errors) + (errors == 1 ? " error, " : " errors, ") + std::to_string(warnings) + (warnings == 1 ? " warning" : " warnings");
    for (size_t k = 0; k < rows.size() && k < 200; ++k)
      out += "\n" + rows[k];
    if (rows.size() > 200)
      out += "\n... " + std::to_string(rows.size() - 200) + " more";
    return out;
  }
};
