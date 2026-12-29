// ProgramPasses.inl: whole-program passes: library names, inline bodies, macro classes, scoped names.
// Part of convert.cpp, included where it stood (a file of its own since 2026-11-05, moved without a change).

// The least and the most arguments that a function takes whose parameter list opens at text[open] (SIZE_MAX: a pack's).
static std::pair<size_t, size_t> parameterCounts(std::string_view text, size_t open)
{
  std::pair<size_t, size_t> counts{0, 0};
  int depth = 0;
  bool written = false, optional = false, pack = false; // (the parameter that i is in)
  for (size_t i = open + 1; i < text.size(); ++i)
  {
    const char c = text[i];
    if (depth == 0 && (c == ',' || c == ')'))
    {
      if (written)
      {
        counts.first += !optional && !pack;
        counts.second = pack || counts.second == SIZE_MAX ? SIZE_MAX : counts.second + 1;
      }
      if (c == ')')
        break;
      written = optional = pack = false;
    }
    else if (size_t end = quotedEnd(text, i); end != std::string_view::npos)
      i = end - 1;
    else if (c == '(' || c == '[' || c == '{' || c == '<')
      ++depth;
    else if (c == ')' || c == ']' || c == '}' || (c == '>' && text[i - 1] != '-'))
      --depth;
    else
    {
      written = written || !isspace((unsigned char)c);
      optional = optional || (depth == 0 && c == '=');
      pack = pack || (depth == 0 && text.compare(i, 3, "...") == 0);
    }
  }
  return counts;
}
// The names of the standard library's free functions: a top-level declaration line (no
// indentation) with a name before its parameter list, `void sort(It first, It last, F less)`.
// With counts, how many arguments those take that another file's call may find (parameterCounts).
std::set<std::string> libraryFunctionNames(const std::filesystem::path& libraryDir,
                                           std::map<std::string, std::vector<std::pair<size_t, size_t>>>* counts = nullptr)
{
  std::set<std::string> names;
  std::error_code ec;
  if (libraryDir.empty() || !std::filesystem::is_directory(libraryDir, ec))
    return names;
  static const std::set<std::string> notNames = {"if", "for", "while", "switch", "return", "sizeof", "decltype", "requires", "operator",
                                                "alignof", "static_assert", "template"};
  for (const auto& entry : std::filesystem::recursive_directory_iterator(libraryDir, ec))
  {
    if (!entry.is_regular_file() || entry.path().extension() != ".kpp")
      continue;
    std::string text;
    if (!readFile(entry.path(), text))
      continue;
    for (size_t pos = 0; pos < text.size();)
    {
      size_t end = text.find('\n', pos);
      if (end == std::string::npos)
        end = text.size();
      std::string_view line(text.data() + pos, end - pos);
      pos = end + 1;
      if (line.empty() || !(isalpha((unsigned char)line[0]) || line[0] == '_') || line.rfind("//", 0) == 0)
        continue;
      size_t paren = line.find('(');
      if (paren == std::string_view::npos || paren == 0)
        continue;
      size_t e = paren;
      while (e > 0 && line[e - 1] == ' ')
        --e;
      size_t b = e;
      while (b > 0 && (isalnum((unsigned char)line[b - 1]) || line[b - 1] == '_'))
        --b;
      if (b == e || b == 0 || line[b - 1] == ':' || line[b - 1] == '.')
        continue; // no name, or a qualified one (an out-of-line member)
      std::string name(line.substr(b, e - b));
      if (notNames.count(name))
        continue;
      names.insert(name);
      if (counts && line.rfind("private ", 0) != 0 && line.rfind("extern ", 0) != 0)
        (*counts)[name].push_back(parameterCounts(text, size_t(line.data() - text.data()) + paren));
    }
  }
  return names;
}

// --convert-library (setConvertLibraries): the scoped libraries the converted program uses.
// The program's classes that braces construct as parentheses do (defined, no InitializerList
// constructor), by qualified name: a macro's expansion text names them (UnitTest++'s TEST, its
// `UnitTest::ListAdder adder##Fixture##Name (List, &test##Fixture##Name##Instance);`). others: the qualified names
// of the program's other types and of its namespaces' using-declarations, which a name the text writes unqualified may
// find first (bracedObjects goes out from the innermost namespace and stops at the first of either).
static void collectBraceableClasses(Span<Decl*> decls, GlobalScope& global, const SymbolTable& symbols, std::set<std::string>& out,
                                    std::set<std::string>& others)
{
  // (a declaration's name with its scope's: qualifiedName's text for the kinds it names, its scope's and the own name
  // for the others)
  auto qualified = [&](Decl* d, uint32_t name)
  {
    std::string q = global.qualifiedName(d);
    size_t scopeEnd = q.rfind("::");
    return (scopeEnd == std::string::npos ? std::string() : q.substr(0, scopeEnd + 2)) + std::string(symbols.name(name));
  };
  for (Decl* d : decls)
    if (d->kind == NodeKind::NamespaceDecl)
      collectBraceableClasses(static_cast<NamespaceDecl*>(d)->decls, global, symbols, out, others);
    else if (d->kind == NodeKind::ClassDecl)
    {
      auto* c = static_cast<ClassDecl*>(d);
      if (c->isDefinition && !c->name.empty() && c->templateParams.empty() && !hasListConstructor(c, symbols))
        out.insert(global.qualifiedName(c));
      else if (!c->name.empty() && c->name.last().symbol != UINT32_MAX)
        others.insert(global.qualifiedName(c));
      collectBraceableClasses(c->members, global, symbols, out, others);
    }
    else if (d->kind == NodeKind::EnumDecl)
      others.insert(global.qualifiedName(d));
    else if (d->kind == NodeKind::UsingAliasDecl && static_cast<UsingAliasDecl*>(d)->name != UINT32_MAX)
      others.insert(qualified(d, static_cast<UsingAliasDecl*>(d)->name));
    else if (auto* u = static_cast<UsingNameDecl*>(d); d->kind == NodeKind::UsingNameDecl && !u->name.empty() && u->name.last().symbol != UINT32_MAX)
      others.insert(qualified(d, u->name.last().symbol));
}

// Whether the class has a virtual function, its own or a base's.
static bool hasVirtualFunction(const ClassDecl* c, GlobalScope& global, int depth = 0)
{
  if (!c || depth > 16)
    return false;
  for (const Decl* m : c->members)
    if (m && m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Virtual | DF_Override | DF_Final | DF_Pure)))
      return true;
  for (const ClassDecl::Base& b : c->bases)
    if (b.type && b.type->kind == NodeKind::NamedType)
      if (Decl* named = static_cast<NamedType*>(b.type)->resolved)
        if (Decl* def = global.definitionOf(named);
            def && def->kind == NodeKind::ClassDecl && hasVirtualFunction(static_cast<ClassDecl*>(def), global, depth + 1))
          return true;
  return false;
}

// The program's classes with virtual functions, their own or a base's, by qualified name: the base that a macro's text
// gives a struct it defines is one of them by its name alone (structsWrittenClasses).
static void collectPolymorphicClasses(Span<Decl*> decls, GlobalScope& global, std::set<std::string>& out)
{
  for (Decl* d : decls)
    if (d->kind == NodeKind::NamespaceDecl)
      collectPolymorphicClasses(static_cast<NamespaceDecl*>(d)->decls, global, out);
    else if (d->kind == NodeKind::ClassDecl)
    {
      auto* c = static_cast<ClassDecl*>(d);
      if (c->isDefinition && !c->name.empty() && hasVirtualFunction(c, global))
        out.insert(global.qualifiedName(c));
      collectPolymorphicClasses(c->members, global, out);
    }
}

// An output file's text parsed as kpp by the passes over it. Its `this` is still C++'s pointer, which the fix passes make
// kpp's reference: a lambda's `[this]`, an error where `this` is the object, ended the class around it for these passes,
// whose members none of them saw (until 2026-12-22 abseil's raw_hash_set.h kept both its iterators' operator!=, without a
// line for review).
static void parseOutputText(LexResult& lexed, const std::string& text, SymbolTable& symbols, ParsedFile& parsed)
{
  parsed.thisReference = false;
  parseFile(lexed.tokens, text, symbols, parsed, Dialect::KppSource);
}

// Whether a text names a not-equal operator (withNotEqualsDropped and noteNotEqualsAcross read only those).
static bool mentionsNotEqualOperator(const std::string& text)
{
  // (also written `operator !=`: Unreal's FIoChunkId and FObjectThumbnail, until 2026-11-27 their files never read)
  for (size_t at = text.find("operator"); at != std::string::npos; at = text.find("operator", at + 8))
  {
    size_t next = text.find_first_not_of(" \t\r\n", at + 8);
    if (next != std::string::npos && text.compare(next, 2, "!=") == 0)
      return true;
  }
  return false;
}

// The path of the class or namespace a comparison written in scope, at path, is of: a friend's is its class's namespace's.
static std::string notEqualOwner(const std::string& path, FunctionDecl* f, Decl* scope)
{
  std::string at = path;
  if (f->flags & DF_Friend)
    for (Decl* c = scope; c && c->kind == NodeKind::ClassDecl; c = c->parent)
    {
      size_t last = at.rfind("::");
      at.resize(last == std::string::npos ? 0 : last);
    }
  return at;
}

// A function's parameter types as written, without spaces, each up to its name (an operand pair's identity: an
// operator!= and the == of the same parameters).
// unqualified: each name without the namespaces and classes before it (`UE::Geometry::FConfig` is FConfig), for a
// declaration and its definition, which may write their parameters' types unlike.
static std::string notEqualParamText(const std::vector<Token>& toks, std::string_view text, FunctionDecl* f, bool unqualified = false)
{
  std::string s;
  for (Decl* p : f->params)
  {
    auto* pd = static_cast<ParamDecl*>(p);
    // (the type: from its first token up to the name, or the parameter's end, a `,` or `)` outside brackets)
    uint32_t from = pd->type ? std::min(pd->type->token, pd->token) : pd->token;
    std::string t;
    int depth = 0;
    for (uint32_t k = from; k < toks.size(); ++k)
    {
      if (toks[k].getKind() == TokenKind::Identifier && pd->name != UINT32_MAX && toks[k].id == pd->name && depth == 0)
        break;
      if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::Less))
        ++depth;
      else if (toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::Greater))
      {
        if (depth == 0)
          break;
        --depth;
      }
      else if (depth == 0 && (toks[k].is(P::Comma) || toks[k].is(P::Assign)))
        break;
      if (unqualified && (toks[k].is(P::ColonColon) || (toks[k].getKind() == TokenKind::Identifier && k + 1 < toks.size() && toks[k + 1].is(P::ColonColon))))
        continue;
      t += text.substr(toks[k].offset, toks[k].length);
    }
    s += t + ",";
  }
  return s;
}

// The template arguments from open, a `<`, to its `>`, as a class's path has them: without spaces and the namespaces
// before a name, the template parameters of d by numbers in the order they come, `<Vec2<$0>>` of `template <class T> class
// Box<Vec2<T>>` and of its member's definition below it, `template <class U> bool Box<Vec2<U>>::operator!=(...)`. Nothing
// for parameters alone, the primary template's (`Box<V>::operator!=`).
static std::string pathArguments(const std::vector<Token>& toks, std::string_view text, uint32_t open, const Decl* d)
{
  std::string written;
  std::vector<uint32_t> parameters; // (those met, by symbol)
  int depth = 0;
  bool primary = true;
  for (uint32_t k = open; k < toks.size(); ++k)
  {
    if (toks[k].is(P::Less))
      ++depth;
    else if (toks[k].is(P::Greater) || toks[k].is(P::Shr))
      depth -= toks[k].is(P::Shr) ? 2 : 1;
    if (toks[k].is(P::ColonColon) || (toks[k].getKind() == TokenKind::Identifier && k + 1 < toks.size() && toks[k + 1].is(P::ColonColon)))
      continue;
    bool parameter = toks[k].getKind() == TokenKind::Identifier &&
                     std::any_of(d->templateParams.begin(), d->templateParams.end(), [&](const Decl* p)
                                 { return p->kind == NodeKind::TemplateParamDecl && static_cast<const TemplateParamDecl*>(p)->name == toks[k].id; });
    if (parameter)
    {
      size_t number = size_t(std::find(parameters.begin(), parameters.end(), toks[k].id) - parameters.begin());
      if (number == parameters.size())
        parameters.push_back(toks[k].id);
      else
        primary = false; // (`Pair<T, T>`)
      written += "$" + std::to_string(number);
    }
    else
    {
      written += text.substr(toks[k].offset, toks[k].length);
      primary = primary && (k == open || depth <= 0 || toks[k].is(P::Comma) || toks[k].is(P::Ellipsis));
    }
    if (depth <= 0)
      break;
  }
  return primary && !parameters.empty() ? std::string() : written;
}

// The path a declaration is at, "A::B::C" of C in the namespace A::B: its enclosing one's, `::`, its name (nothing for
// one without a name but a namespace, whose names are its file's: the file's text's hash), a specialization's with its
// arguments (pathArguments).
static std::string pathInside(const std::string& path, Decl* d, const SymbolTable& symbols, const std::vector<Token>& toks, std::string_view text)
{
  std::string at = path;
  auto add = [&](uint32_t symbol)
  {
    if (symbol != UINT32_MAX)
      at += (at.empty() ? "" : "::") + std::string(symbols.name(symbol));
  };
  if (d->kind == NodeKind::ClassDecl)
  {
    if (auto* c = static_cast<ClassDecl*>(d); !c->name.empty())
    {
      for (const NamePart& part : c->name.parts)
        add(part.symbol);
      if (c->name.last().hasTemplateArgs)
        for (uint32_t k = c->token; k + 1 < toks.size() && k < c->endToken && !toks[k].is(P::LBrace); ++k)
          if (toks[k].getKind() == TokenKind::Identifier && toks[k].id == c->name.last().symbol && toks[k + 1].is(P::Less))
          {
            at += pathArguments(toks, text, k + 1, d);
            break;
          }
    }
    return at;
  }
  auto* n = static_cast<NamespaceDecl*>(d);
  if (n->name == UINT32_MAX && n->nested.empty())
    return at + (at.empty() ? "" : "::") + "@" + std::to_string(std::hash<std::string_view>{}(text));
  if (n->nested.parts.size() > 1)
    for (const NamePart& part : n->nested.parts)
      add(part.symbol);
  else
    add(n->name);
  return at;
}

// The not-equal operators of the whole program, for one whose declaration and definition are not beside each other: a
// class's in one output file and its definition, below the class, in another (Unreal's ConfigCacheIni.h and
// ConfigCacheIni.cpp, in Public/ and Private/), or a friend's and its definition at namespace scope. noteNotEqualsAcross
// reads every output file's declarations, then noteNotEqualDecisions what withNotEqualsDropped does with each
// definition, and last withNotEqualsDropped, a declaration's file, does the same with the declaration. Each by key: the
// path of its class, or of the namespace of a friend and a function, its parameter types unqualified, const.
struct NotEqualsAcross
{
  // declared: its declarations without a body in this program. follows: one declares it as its definition can be decided
  // for (a bool, neither virtual, defaulted nor deleted).
  struct Declared { int count = 0; bool follows = true; };
  std::map<std::string, Declared> declared;
  // (the == declared, and those defined, defaulted or deleted; the definitions of !=)
  std::set<std::string> equalsDeclared, equalsDefined, defined;
  // (what became of each definition of !=, a letter each: d dropped, m made the ==, k kept)
  std::map<std::string, std::string> decided;
  // (the classes of the files that name a comparison operator: their paths, by their last names)
  std::map<std::string, std::set<std::string>> classPaths;
  // (the names of the classes with an operator!= that returns another type than bool, or auto: a call of their
  // operator!= is not known to be the negation of their ==, withNotEqualsDropped's terms)
  std::set<std::string, std::less<>> otherReturns;
  static std::string key(std::string_view path, const std::string& unqualifiedParams, bool isConst)
  {
    return std::string(path) + "|" + unqualifiedParams + "|" + (isConst ? "c" : "");
  }
  // What became of every definition of a key's operator!=, where the program has one declaration of it: 0 none, or not alike.
  char outcome(const std::string& key, bool member) const
  {
    auto at = decided.find(key);
    auto d = declared.find(key);
    if (at == decided.end() || at->second.empty() || d == declared.end() || (member && d->second.count != 1) || !d->second.follows)
      return 0;
    return at->second.find_first_not_of(at->second[0]) == std::string::npos ? at->second[0] : 0;
  }
  // The path of the class or namespace that a definition's qualified name names (`bool A::C::operator!=`), of a
  // definition f at path: the class so named there, else the one class below path so named (a using-directive's), else
  // the name as written, a namespace's.
  std::string ownerPath(const std::string& path, const FunctionDecl* f, const SymbolTable& symbols, const std::vector<Token>& toks,
                        std::string_view text) const
  {
    const Span<NamePart>& parts = f->name.parts;
    // (each class's template arguments, read back from the `operator`)
    std::vector<std::string> arguments(parts.size());
    uint32_t at = f->returnType ? std::min(f->returnType->token, f->token) : f->token;
    while (at < f->endToken && !toks[at].is(Kw::operator_))
      ++at;
    for (size_t k = parts.size() - 1; k-- > 0 && at > 1 && toks[at - 1].is(P::ColonColon);)
    {
      --at;
      if (parts[k].hasTemplateArgs)
      {
        int depth = 0;
        do
        {
          --at;
          depth += toks[at].is(P::Greater) ? 1 : toks[at].is(P::Shr) ? 2 : toks[at].is(P::Less) ? -1 : 0;
        } while (depth > 0 && at > 1);
        arguments[k] = pathArguments(toks, text, at, f);
      }
      if (at > 0)
        --at; // (its name)
    }
    std::string written, last;
    for (size_t k = 0; k + 1 < parts.size(); ++k)
      if (parts[k].symbol != UINT32_MAX)
      {
        last = symbols.name(parts[k].symbol);
        written += (written.empty() ? "" : "::") + last + arguments[k];
      }
    std::string prefix = path.empty() ? "" : path + "::", exact = prefix + written;
    auto classes = classPaths.find(last);
    if (classes == classPaths.end() || classes->second.count(exact))
      return exact;
    std::string found;
    for (const std::string& c : classes->second)
      if (c.size() > written.size() + 2 && c.compare(0, prefix.size(), prefix) == 0 && c.compare(c.size() - written.size() - 2, std::string::npos, "::" + written) == 0)
      {
        if (!found.empty())
          return exact;
        found = c;
      }
    return found.empty() ? exact : found;
  }
  // The classes of every output file by name (noteClassHeads), for a virtual operator!=: C++ has two functions to
  // override where kpp has one ==, so where a class derived from its class declares == alone, its objects' a != b runs
  // the base's != in C++ and the derived == negated in kpp. derived: by a name as a base names it, its last name, with
  // `<>` after it where template arguments follow (`IteratorBase<Traits, Tag>` is IteratorBase<>), the classes naming
  // it so and the aliases of it (`typedef __point_iterator<Traits> iterator;`, `using A = X<T>;`), each marked where
  // it is an alias that is no template, which a base names without arguments only (mantaflow's `class Iterator :
  // iterator<InputIteratorTag, T>` is no class derived from Freestyle's `typedef ... iterator;`); comparing: the
  // classes overriding an operator== or operator!=; anyBases: the classes whose base is a template parameter or a name
  // that depends on one (`public T`, `public Traits::base`), and the aliases of such a name: any class may be theirs.
  // An override's parameter types are its base function's, so a class counts only where the type its == or != takes
  // may be the one the class's == takes (Freestyle's CurvePointIterator, `operator==(const Interface0DIteratorNested&)
  // override`, overrides no __point_iterator's `operator==(const Self&)`): overrideParams, by class, the names of the
  // types its overriding ones take ("" where the conversion cannot tell: a template parameter's, more than one), and
  // aliasTargets, by alias, the names of the types it names ("" alike).
  std::map<std::string, std::set<std::pair<std::string, bool>>> derived; // (a name, a plain alias)
  std::set<std::string> comparing, anyBases;
  std::map<std::string, std::set<std::string>> overrideParams, aliasTargets;
  // (the names a type's name may stand for, through aliases; "" in it where one of them is not known)
  std::set<std::string> namesOf(const std::string& type) const
  {
    std::set<std::string> names{type};
    std::vector<std::string> next{type};
    while (!next.empty())
    {
      std::string at = next.back();
      next.pop_back();
      if (auto it = aliasTargets.find(at); it != aliasTargets.end())
        for (const std::string& target : it->second)
          if (names.insert(target).second)
            next.push_back(target);
    }
    return names;
  }
  bool mayTakeSame(const std::string& at, const std::set<std::string>& takes) const
  {
    if (takes.empty() || takes.count(""))
      return true;
    auto it = overrideParams.find(at);
    if (it == overrideParams.end())
      return true;
    for (const std::string& param : it->second)
    {
      if (param.empty())
        return true;
      for (const std::string& name : namesOf(param))
        if (name.empty() || takes.count(name))
          return true;
    }
    return false;
  }
  // Whether a class derived from one named so, or one the conversion cannot tell apart from such, overrides == or !=
  // taking what its == takes (a type's name, "" where it is not known).
  bool descendantCompares(const std::string& name, const std::string& param) const
  {
    std::set<std::string> takes = param.empty() ? std::set<std::string>{} : namesOf(param);
    auto subtreeCompares = [&](const std::string& root, bool withRoot)
    {
      std::set<std::pair<std::string, bool>> seen{{root, false}};
      std::vector<std::pair<std::string, bool>> next{{root, false}};
      while (!next.empty())
      {
        auto [at, plainAlias] = next.back();
        next.pop_back();
        if ((withRoot || at != root) && comparing.count(at) && mayTakeSame(at, takes))
          return true;
        // (a class or a template alias is named with arguments too, a plain alias never)
        for (const std::string& key : {at, at + "<>"})
        {
          if (key != at && plainAlias)
            continue;
          if (auto it = derived.find(key); it != derived.end())
            for (const auto& d : it->second)
              if (seen.insert(d).second)
                next.push_back(d);
        }
      }
      return false;
    };
    for (const std::string& w : anyBases)
      if (subtreeCompares(w, true))
        return true;
    return subtreeCompares(name, false);
  }
};

// The class heads and aliases of an output file, for NotEqualsAcross::descendantCompares, read from its tokens alone
// (every file's: a class derived from another file's need not mention an operator).
static void noteClassHeads(const std::string& text, NotEqualsAcross& across)
{
  SymbolTable symbols;
  LexResult lexed = lex(text, symbols);
  const std::vector<Token>& toks = lexed.tokens;
  auto spell = [&](uint32_t t) { return std::string(std::string_view(text).substr(toks[t].offset, toks[t].length)); };
  auto identifier = [&](uint32_t t) { return t < toks.size() && toks[t].getKind() == TokenKind::Identifier; };
  // (the token after the `<...>` that starts at open)
  auto pastAngles = [&](uint32_t open)
  {
    int depth = 0;
    for (uint32_t k = open; k < toks.size(); ++k)
    {
      if (toks[k].is(P::Less))
        ++depth;
      else if (toks[k].is(P::Greater))
        --depth;
      else if (toks[k].is(P::Shr))
        depth -= 2;
      else if (toks[k].is(P::Semi) || toks[k].is(P::LBrace))
        return k;
      if (depth <= 0)
        return k + 1;
    }
    return uint32_t(toks.size());
  };
  // The file's template parameters, by name: `template<typename T, class Base>`
  std::set<std::string> templateParams;
  for (uint32_t t = 0; t + 1 < toks.size(); ++t)
  {
    if (!toks[t].is(Kw::template_) || !toks[t + 1].is(P::Less))
      continue;
    for (uint32_t k = t + 2, end = pastAngles(t + 1); k + 1 < end && k + 1 < toks.size(); ++k)
    {
      if (!toks[k].is(Kw::typename_) && !toks[k].is(Kw::class_))
        continue;
      uint32_t at = toks[k + 1].is(P::Ellipsis) ? k + 2 : k + 1; // (`typename... Ts`)
      if (identifier(at))
        templateParams.insert(spell(at));
    }
  }
  // The type the tokens [from, to) name, as a base or an alias names it: its last name outside template arguments and
  // parentheses, `<>` after it where arguments follow; dependent where a template parameter or `>::` comes before it
  // (`Traits::base`, `X<T>::type`: any class)
  struct Named { std::string key; bool dependent = false; };
  auto namedType = [&](uint32_t from, uint32_t to) -> Named
  {
    Named out;
    bool dependent = false;
    int depth = 0;
    for (uint32_t k = from; k < to; ++k)
    {
      if (toks[k].is(P::Less) || toks[k].is(P::LParen) || toks[k].is(P::LBrace) || toks[k].is(P::LBracket))
        ++depth;
      else if (toks[k].is(P::Greater) || toks[k].is(P::RParen) || toks[k].is(P::RBrace) || toks[k].is(P::RBracket))
      {
        if (--depth == 0 && toks[k].is(P::Greater) && k + 1 < to && toks[k + 1].is(P::ColonColon))
          dependent = true;
      }
      else if (toks[k].is(P::Shr))
      {
        depth -= 2;
        if (depth == 0 && k + 1 < to && toks[k + 1].is(P::ColonColon))
          dependent = true;
      }
      else if (depth == 0 && identifier(k))
      {
        out.dependent = dependent || templateParams.count(spell(k));
        dependent = out.dependent;
        out.key = spell(k) + (k + 1 < to && toks[k + 1].is(P::Less) ? "<>" : "");
      }
    }
    return out;
  };
  auto noteAlias = [&](const std::string& alias, uint32_t from, uint32_t to, bool aliasTemplate)
  {
    Named named = namedType(from, to);
    if (named.key.empty())
      return;
    across.derived[named.key].insert({alias, !aliasTemplate});
    across.aliasTargets[alias].insert(named.dependent ? std::string() : named.key.substr(0, named.key.find('<')));
    if (named.dependent)
      across.anyBases.insert(alias);
  };
  for (uint32_t t = 0; t + 2 < toks.size(); ++t)
  {
    // an alias: `using A = ...;`, `typedef ... A;`, of the type it names
    if (toks[t].is(Kw::using_) && identifier(t + 1) && toks[t + 2].is(P::Assign))
    {
      bool aliasTemplate = t > 0 && (toks[t - 1].is(P::Greater) || toks[t - 1].is(P::Shr));
      uint32_t end = t + 3;
      while (end < toks.size() && !toks[end].is(P::Semi))
        ++end;
      noteAlias(spell(t + 1), t + 3, end, aliasTemplate);
      continue;
    }
    if (toks[t].is(Kw::typedef_))
    {
      uint32_t end = t + 1;
      int depth = 0;
      for (; end < toks.size() && !(depth == 0 && toks[end].is(P::Semi)); ++end)
        if (toks[end].is(P::LBrace))
          ++depth;
        else if (toks[end].is(P::RBrace))
          --depth;
      if (end < toks.size() && identifier(end - 1) && depth == 0)
        noteAlias(spell(end - 1), t + 1, end - 1, false);
      continue;
    }
    if (!(toks[t].is(Kw::class_) || toks[t].is(Kw::struct_) || toks[t].is(Kw::union_)) || (t > 0 && toks[t - 1].is(Kw::enum_)))
      continue;
    uint32_t k = t + 1;
    // (attributes and alignas before the name)
    while (k < toks.size() && (toks[k].is(P::LBracket) || toks[k].is(Kw::alignas_)))
    {
      int depth = 0;
      for (; k < toks.size(); ++k)
      {
        if (toks[k].is(P::LBracket) || toks[k].is(P::LParen))
          ++depth;
        else if ((toks[k].is(P::RBracket) || toks[k].is(P::RParen)) && --depth == 0)
          break;
      }
      ++k;
    }
    if (!identifier(k))
      continue;
    std::string name = spell(k);
    ++k;
    if (k < toks.size() && toks[k].is(P::Less))
      k = pastAngles(k); // (a specialization's arguments)
    if (identifier(k) && spell(k) == "final")
      ++k;
    if (k >= toks.size() || !(toks[k].is(P::Colon) || toks[k].is(P::LBrace)))
      continue;
    if (toks[k].is(P::Colon))
    {
      // the bases, each as namedType reads it (`public IteratorBase<Traits, Tag>`, `public ViewEdgeInternal::ViewEdgeIterator`)
      bool anyBase = false;
      int depth = 0;
      uint32_t from = k + 1;
      for (++k; k < toks.size(); ++k)
      {
        if (toks[k].is(P::Less) || toks[k].is(P::LParen))
          ++depth;
        else if (toks[k].is(P::Greater) || toks[k].is(P::RParen))
          --depth;
        else if (toks[k].is(P::Shr))
          depth -= 2;
        else if (depth == 0 && (toks[k].is(P::Comma) || toks[k].is(P::LBrace) || toks[k].is(P::Semi)))
        {
          if (Named base = namedType(from, k); !base.key.empty())
          {
            across.derived[base.key].insert({name, false});
            anyBase = anyBase || base.dependent;
          }
          from = k + 1;
          if (!toks[k].is(P::Comma))
            break;
        }
      }
      if (k >= toks.size() || !toks[k].is(P::LBrace))
        continue;
      if (anyBase)
        across.anyBases.insert(name);
    }
    // (its body: an operator== or operator!= of its own that says override. Only a member overrides, and an override
    // the converter leaves unmarked is an error in kpp, so one with no `override` overrides nothing: nlohmann json's
    // byte_container_with_subtype comparing itself, lemon's MapExtender whose iterators, classes of their own, compare)
    int depth = 0;
    for (uint32_t b = k; b + 1 < toks.size(); ++b)
    {
      if (toks[b].is(P::LBrace))
        ++depth;
      else if (toks[b].is(P::RBrace) && --depth == 0)
        break;
      else if (depth == 1 && toks[b].is(Kw::operator_) && (toks[b + 1].is(P::EqEq) || toks[b + 1].is(P::NotEq)))
      {
        int parens = 0;
        bool overrides = false;
        uint32_t open = 0, close = 0, commas = 0;
        for (uint32_t d = b + 2; d < toks.size() && !(parens == 0 && (toks[d].is(P::LBrace) || toks[d].is(P::Semi))); ++d)
          if (toks[d].is(P::LParen) || toks[d].is(P::Less) || toks[d].is(P::LBracket))
          {
            if (parens++ == 0 && toks[d].is(P::LParen) && !open)
              open = d;
          }
          else if (toks[d].is(P::RParen) || toks[d].is(P::Greater) || toks[d].is(P::RBracket))
          {
            if (--parens == 0 && toks[d].is(P::RParen) && !close)
              close = d;
          }
          else if (toks[d].is(P::Shr))
            parens -= 2;
          else if (parens == 1 && open && !close && toks[d].is(P::Comma))
            ++commas;
          else if (parens == 0 && identifier(d) && spell(d) == "override")
            overrides = true;
        if (!overrides)
          continue;
        across.comparing.insert(name);
        // (the type it takes: the parameter without its name)
        std::string param;
        if (open && close > open + 1 && commas == 0)
        {
          uint32_t to = close;
          if (identifier(to - 1) && to - 1 > open + 1 && !toks[to - 2].is(P::ColonColon))
            --to;
          if (Named taken = namedType(open + 1, to); !taken.dependent)
            param = taken.key.substr(0, taken.key.find('<'));
        }
        across.overrideParams[name].insert(param);
      }
    }
  }
}

// Whether a text names a comparison for equality (noteNotEqualsAcross: an == whose != another file declares).
static bool mentionsEqualityOperator(const std::string& text)
{
  for (size_t at = text.find("operator"); at != std::string::npos; at = text.find("operator", at + 8))
  {
    size_t next = text.find_first_not_of(" \t\r\n", at + 8);
    if (next != std::string::npos && (text.compare(next, 2, "!=") == 0 || text.compare(next, 2, "==") == 0))
      return true;
  }
  return false;
}

// An output file's == and != by key, for NotEqualsAcross; the paths of the classes it has. definitionsOf: a second
// reading, of the definitions, whose qualified names are read by every file's classes.
static void noteNotEqualsAcross(const std::string& text, NotEqualsAcross& across, bool definitionsOf)
{
  if (!mentionsEqualityOperator(text))
    return;
  SymbolTable symbols;
  LexResult lexed = lex(text, symbols);
  const std::vector<Token>& toks = lexed.tokens;
  ParsedFile parsed;
  parseOutputText(lexed, text, symbols, parsed);
  std::function<void(Span<Decl*>, const std::string&, Decl*)> collect = [&](Span<Decl*> decls, const std::string& path, Decl* scope)
  {
    bool member = scope && scope->kind == NodeKind::ClassDecl;
    std::string enclosing = path; // (a friend's: its class's namespace)
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
        collect(static_cast<NamespaceDecl*>(d)->decls, pathInside(path, d, symbols, toks, text), d);
      else if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isDefinition && !static_cast<ClassDecl*>(d)->name.empty())
      {
        std::string at = pathInside(path, d, symbols, toks, text);
        if (!definitionsOf)
          across.classPaths[std::string(symbols.name(static_cast<ClassDecl*>(d)->name.last().symbol))].insert(at);
        collect(static_cast<ClassDecl*>(d)->members, at, d);
      }
      else if (d->kind == NodeKind::FunctionDecl)
      {
        auto* f = static_cast<FunctionDecl*>(d);
        uint32_t op = f->name.empty() || f->name.last().special != 2 ? 0u : f->name.last().opToken;
        if (op != uint32_t(P::NotEq) && op != uint32_t(P::EqEq))
          continue;
        bool notEqual = op == uint32_t(P::NotEq), qualified = f->name.parts.size() > 1;
        bool returnsBool = f->returnType && text.compare(toks[f->returnType->token].offset, toks[f->returnType->token].length, "bool") == 0;
        if (notEqual && !returnsBool && (member || qualified))
          across.otherReturns.insert(std::string(symbols.name(qualified ? f->name.parts[f->name.parts.size() - 2].symbol
                                                                        : static_cast<ClassDecl*>(scope)->name.last().symbol)));
        if (qualified != definitionsOf)
          continue;
        std::string key = NotEqualsAcross::key(qualified ? across.ownerPath(path, f, symbols, toks, text) : notEqualOwner(path, f, scope),
                                               notEqualParamText(toks, text, f, true), f->flags & DF_Const);
        bool has = f->body || (f->flags & (DF_Default | DF_Delete));
        if (!notEqual)
        {
          (has ? across.equalsDefined : across.equalsDeclared).insert(key);
          continue;
        }
        if (has)
        {
          across.defined.insert(key);
          continue;
        }
        NotEqualsAcross::Declared& declared = across.declared[key];
        ++declared.count;
        declared.follows = declared.follows && returnsBool && !(f->flags & (DF_Virtual | DF_Override));
      }
  };
  collect(parsed.decls, "", nullptr);
}

// A declaration at namespace scope is never static in kpp (design.md 15, kovarex 2026-12-05: "We have private for file
// only stuff"): the conversion writes a source file's own static names private (FileConverterC.inl's writePrivate) and
// drops a header's `static`; one it left (a declaration a macro writes, one its parse did not read, one in a named
// namespace, a template's whose header has a default argument) loses the word here, the last pass over an output
// file's text, which is parsed as kpp with both sides of every `when` and declaration-scope `if constexpr` read
// (format mode): its name is global, as kpp took it while the word was allowed there and ignored.
static std::string withTopLevelStaticsDropped(const std::string& text, Counts& counts)
{
  if (text.find("static") == std::string::npos)
    return text;
  SymbolTable symbols;
  LexResult lexed = lex(text, symbols);
  std::vector<uint8_t> roles(text.size() + 1, 0);
  ParsedFile parsed;
  parsed.formatRoles = &roles;
  parseOutputText(lexed, text, symbols, parsed);
  if (parsed.topLevelStatics.empty())
    return text;
  // (After an error the parse may have left a function that goes on, and takes the function's own static for one at the
  // namespace's scope: dropped, it would be a new variable in each call. One after an error stays: kpp refuses it where it
  // is at that scope after all)
  uint32_t error = UINT32_MAX;
  for (const Diagnostic& d : parsed.diagnostics)
    if (std::find(parsed.topLevelStatics.begin(), parsed.topLevelStatics.end(), d.token) == parsed.topLevelStatics.end())
      error = std::min(error, d.token);
  std::vector<uint32_t> offsets;
  for (uint32_t t : parsed.topLevelStatics)
    if (t < error)
      offsets.push_back(lexed.tokens[t].offset);
    else
      counts.add("statics that may be at namespace scope left: their file's text has an error before them");
  std::sort(offsets.begin(), offsets.end());
  offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());
  std::string out;
  size_t from = 0;
  for (uint32_t offset : offsets)
  {
    if (text.compare(offset, 6, "static") != 0 || offset < from)
      continue;
    // (the word and the blanks after it; a line it leaves blank goes with it)
    size_t end = offset + 6;
    while (end < text.size() && (text[end] == ' ' || text[end] == '\t'))
      ++end;
    size_t lineStart = offset;
    while (lineStart > from && (text[lineStart - 1] == ' ' || text[lineStart - 1] == '\t'))
      --lineStart;
    if ((lineStart == 0 || text[lineStart - 1] == '\n') && (end == text.size() || text[end] == '\n' || text[end] == '\r'))
    {
      offset = uint32_t(lineStart);
      while (end < text.size() && text[end] != '\n')
        ++end;
      if (end < text.size())
        ++end;
    }
    out.append(text, from, offset - from);
    from = end;
    counts.add("statics at namespace scope the conversion left, dropped (their names global, as kpp took them)");
  }
  out.append(text, from, std::string::npos);
  return out;
}

// C: the functions that a scoped library's interface declares (names) have C linkage, as C code that includes its headers
// calls them by their C names. The conversion gives it to those whose definition it parses (convertC), but it parses no
// macro's expansion, whose functions get it here, from an output file's text: OpenSSL's `BLOCK_CIPHER_generic_pack(NID_aes,
// 128, 0)` writes `const EVP_CIPHER *EVP_aes_128_cbc(void) { return &aes_128_cbc; }` after the cipher's table. Not those
// whose definition it parsed and left with kpp's linkage (kept).
static std::string withInterfaceLinkage(const std::string& text, const std::set<std::string>& names, const std::set<std::string>& kept,
                                        Counts& counts)
{
  SymbolTable symbols;
  LexResult lexed = lex(text, symbols);
  ParsedFile parsed;
  parseOutputText(lexed, text, symbols, parsed);
  std::string out;
  size_t from = 0;
  for (Decl* d : parsed.decls)
  {
    auto* f = static_cast<FunctionDecl*>(d);
    if (d->kind != NodeKind::FunctionDecl || !f->body || d->isTemplate || d->filePrivate || d->audience || (d->flags & (DF_Static | DF_ExternC)) ||
        f->name.parts.size() != 1 || f->name.last().symbol == UINT32_MAX)
      continue;
    const std::string name(symbols.name(f->name.last().symbol));
    if (!names.count(name) || kept.count(name))
      continue;
    const Token& first = lexed.tokens[d->token];
    const bool declaredExtern = first.is(Kw::extern_); // (`extern int f(...) {...}`)
    const size_t at = first.offset + (declaredExtern ? first.length : 0);
    out.append(text, from, at - from);
    out += declaredExtern ? " \"C\"" : "extern \"C\" ";
    from = at;
    counts.add("C functions of the interface that a macro's expansion defines given C linkage");
  }
  out.append(text, from, std::string::npos);
  return out;
}

// The forward declarations that the output files' texts still have, and what the texts define. The conversion removes those
// whose definition its parse sees (convertDecls), as kpp needs none, but it parses no macro's expansion, which may hold the
// declaration (OpenSSL's list.h ends DEFINE_LIST_OF_IMPL with `struct ossl_list_st_##name`, for the `;` after its use: an
// error beside a .c file's struct, which is `private`) or the definition (evp.h's `const EVP_CIPHER
// *EVP_aes_128_cbc(void);`, which e_aes.c's BLOCK_CIPHER_generic defines). Read here from the texts: the types at a
// namespace's scope, and the functions of a C library, which C does not overload.
struct ForwardDeclarations
{
  struct Declaration
  {
    std::string name;    // with its namespace's (pathInside), a function's `()` after it
    bool own;            // `private`: of its file's definition alone
    uint32_t begin, end; // its place in the text, its `;` too
  };
  std::map<std::string, std::vector<Declaration>> declared; // by output file
  std::map<std::string, std::set<std::string>> defined;     // by name: the files whose own it is, "" where it is the program's

  void read(const std::string& file, const std::string& text, bool c, Counts& counts);
  std::string without(const std::string& file, const std::string& text, Counts& counts) const;
};

void ForwardDeclarations::read(const std::string& file, const std::string& text, bool c, Counts& counts)
{
  SymbolTable symbols;
  LexResult lexed = lex(text, symbols);
  const std::vector<Token>& toks = lexed.tokens;
  ParsedFile parsed;
  parseOutputText(lexed, text, symbols, parsed);
  if (parsed.diagnostics.size() > parsed.topLevelStatics.size()) // (a `static` left there is one: withTopLevelStaticsDropped)
  {
    // (after an error a class's member may stand at its namespace's scope)
    counts.add("files whose text does not parse yet: the forward declarations in them and of what they define left");
    return;
  }
  std::function<void(Span<Decl*>, const std::string&)> collect = [&](Span<Decl*> decls, const std::string& path)
  {
    for (Decl* d : decls)
    {
      if (d->kind == NodeKind::NamespaceDecl)
      {
        collect(static_cast<NamespaceDecl*>(d)->decls, pathInside(path, d, symbols, toks, text));
        continue;
      }
      auto* type = d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d) : nullptr;
      auto* enumeration = d->kind == NodeKind::EnumDecl ? static_cast<EnumDecl*>(d) : nullptr;
      auto* function = c && d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
      if ((!type && !enumeration && !function) || d->isTemplate || d->endToken <= d->token || d->endToken > toks.size())
        continue;
      const QualifiedName& name = type ? type->name : enumeration ? enumeration->name : function->name;
      if (name.empty() || name.last().symbol == UINT32_MAX || name.last().special || name.last().hasTemplateArgs)
        continue;
      const std::string at = (path.empty() ? "" : path + "::") + nameText(name, symbols) + (function ? "()" : "");
      const bool own = d->filePrivate || d->audience;
      if (type ? type->isDefinition : enumeration ? enumeration->isDefinition : function->body != nullptr)
      {
        defined[at].insert(own ? file : std::string());
        continue;
      }
      uint32_t first = d->token, last = toks[d->endToken - 1].is(P::Semi) || d->endToken == toks.size() ? d->endToken - 1 : d->endToken;
      while (first > 0 && !toks[first - 1].is(P::Semi) && !toks[first - 1].is(P::LBrace) && !toks[first - 1].is(P::RBrace))
        --first;
      if (!toks[last].is(P::Semi))
        continue;
      const uint32_t begin = toks[first].offset, end = toks[last].offset + toks[last].length;
      if (function)
      {
        // (not one that says what its definition may not: that it does not return, its C linkage)
        if ((d->flags & DF_ExternC) || std::string_view(text).substr(begin, end - begin).find("noreturn") != std::string_view::npos)
          continue;
      }
      else
      {
        // `struct NAME;`, `enum class NAME : u8;` alone (`struct NAME *next;` declares a variable)
        uint32_t k = first + toks[first].is(Kw::private_);
        if (!toks[k].is(Kw::struct_) && !toks[k].is(Kw::class_) && !toks[k].is(Kw::union_) && !toks[k].is(Kw::enum_))
          continue;
        k += toks[k].is(Kw::enum_) && (toks[k + 1].is(Kw::class_) || toks[k + 1].is(Kw::struct_)) ? 2 : 1;
        if (toks[k].getKind() != TokenKind::Identifier || toks[k].id != name.last().symbol ||
            !(toks[k + 1].is(P::Semi) || (enumeration && toks[k + 1].is(P::Colon))))
          continue;
      }
      declared[file].push_back({at, own, begin, end});
    }
  };
  collect(parsed.decls, "");
}

// The text without the forward declarations of what the program defines for the file to see. The merge's marks written in
// one stay (`struct ossl_list_st_urxe/*kpp:endif ...*/;`).
std::string ForwardDeclarations::without(const std::string& file, const std::string& text, Counts& counts) const
{
  auto declarations = declared.find(file);
  if (declarations == declared.end())
    return text;
  std::string out;
  size_t from = 0;
  for (const Declaration& d : declarations->second)
  {
    auto definition = defined.find(d.name);
    if (definition == defined.end() || !(definition->second.count(file) || (!d.own && definition->second.count(""))) || d.begin < from)
      continue;
    std::string marks;
    for (size_t i = text.find("/*kpp:", d.begin); i < d.end; i = text.find("/*kpp:", i + 1))
      marks.append(text, i, commentEnd(text, i) - i);
    // (with the blanks before it, or after it at its line's start; a line it leaves blank goes with it)
    size_t begin = d.begin, end = d.end;
    while (begin > from && (text[begin - 1] == ' ' || text[begin - 1] == '\t'))
      --begin;
    if (begin == 0 || text[begin - 1] == '\n')
    {
      while (end < text.size() && (text[end] == ' ' || text[end] == '\t' || text[end] == '\r'))
        ++end;
      if (marks.empty() && end < text.size() && text[end] == '\n')
        ++end;
      else
        begin = d.begin; // (its line's indentation is what follows it's)
    }
    out.append(text, from, begin - from);
    out += marks;
    from = end;
    counts.add("forward declarations removed that a macro's expansion makes, or of what one defines");
  }
  out.append(text, from, std::string::npos);
  return out;
}

// `a != b` is only ever `!(a == b)` (design.md 4, kovarex 2026-11-09): a declared operator!= that returns bool goes
// where it provably is the negation of the class's ==, so that the checker's coming error finds none and no call
// changes meaning. On an output file's text, after resolveInlineBodies (an out-of-line body is at its declaration):
// - dropped: `= default`; a body `return !(*this == p);`, `!(p1 == p2)`, `!operator==(...)`, `!this->operator==(p)`
//   (whatever == it calls is what kpp's `!(a == b)` calls); a body `return x != y || ...;` (`|` between
//   parenthesized terms too) whose scope's == with the same parameter types is `return x == y && ...;` over the same
//   pairs (each `x != y` of a bool comparison is `!(x == y)`, IEEE's NaN too);
// - made the ==, where the scope has no == of those parameter types: `!=` written `==` and its body negated,
//   `return !x;` as `return x;`, `return x != y || ...;` as `return x == y && ...;` (an iterator's
//   `position != other.position`, a sentinel's `!this->ended()`);
// - kept, each a TODO line in CONVERSION.md for review: a virtual or override one (its chain spans files), one
//   whose == is written through !=, one with no body here, one returning another type than bool, and any other body.
// Single `&` and `|` count only between parenthesized terms (`(x != o.x) | (y != o.y)`), never a type's `&`.
// A declaration goes as its definition does, in this file or another (NotEqualsAcross). decided: where a reading before
// the last notes what becomes of each definition, by key (noteNotEqualDecisions).
static std::string withNotEqualsDropped(const std::string& text, Counts& counts, std::vector<std::string>& review,
                                        const NotEqualsAcross& across, std::map<std::string, std::string>* decisions = nullptr)
{
  if (!mentionsNotEqualOperator(text))
    return text;
  SymbolTable symbols;
  LexResult lexed = lex(text, symbols);
  const std::vector<Token>& toks = lexed.tokens;
  ParsedFile parsed;
  parseOutputText(lexed, text, symbols, parsed);
  auto spell = [&](uint32_t t) { return std::string_view(text).substr(toks[t].offset, toks[t].length); };
  // the tokens [from, to) as text without spaces (an operand's identity)
  auto joined = [&](uint32_t from, uint32_t to)
  {
    std::string s;
    for (uint32_t t = from; t < to; ++t)
      s += spell(t);
    return s;
  };
  // The same, each parameter of fn named by its position (#0, #1), not a member of that name (`o.#0`): two functions'
  // operands compared whatever they name their parameters (`ColorB.R` of == and `Other.R` of != are `#0.R`)
  auto joinedOf = [&](uint32_t from, uint32_t to, FunctionDecl* fn)
  {
    std::string s;
    for (uint32_t t = from; t < to; ++t)
    {
      size_t k = fn ? fn->params.size() : 0;
      if (toks[t].getKind() == TokenKind::Identifier && !(t > from && (toks[t - 1].is(P::Dot) || toks[t - 1].is(P::Arrow) || toks[t - 1].is(P::ColonColon))))
        for (k = 0; k < fn->params.size(); ++k)
          if (static_cast<ParamDecl*>(fn->params[k])->name != UINT32_MAX && toks[t].id == static_cast<ParamDecl*>(fn->params[k])->name)
            break;
      s += fn && k < fn->params.size() ? "#" + std::to_string(k) : std::string(spell(t));
    }
    return s;
  };
  // An expression of the return statement, read as a tree of the operators that matter here.
  struct Node { char kind; uint32_t from, to, op; std::vector<Node> kids; }; // kind: '|' or, '&' and, '!' not, '=' ==, 'n' !=, 'a' atom
  std::function<bool(uint32_t, uint32_t, Node&)> parse = [&](uint32_t from, uint32_t to, Node& out) -> bool
  {
    while (from + 1 < to && toks[from].is(P::LParen))
    {
      // (strip parentheses around the whole)
      int depth = 0;
      uint32_t t = from;
      for (; t < to; ++t)
      {
        if (toks[t].is(P::LParen) || toks[t].is(P::LBracket) || toks[t].is(P::LBrace))
          ++depth;
        else if (toks[t].is(P::RParen) || toks[t].is(P::RBracket) || toks[t].is(P::RBrace))
          --depth;
        if (depth == 0)
          break;
      }
      if (t != to - 1)
        break;
      ++from;
      --to;
    }
    if (from >= to)
      return false;
    // the lowest-precedence top-level operator: || then && then | then & then == !=, a leading ! last
    auto find = [&](auto test) -> uint32_t
    {
      int depth = 0;
      uint32_t found = UINT32_MAX;
      for (uint32_t t = from; t < to; ++t)
      {
        if (toks[t].is(P::LParen) || toks[t].is(P::LBracket) || toks[t].is(P::LBrace))
          ++depth;
        else if (toks[t].is(P::RParen) || toks[t].is(P::RBracket) || toks[t].is(P::RBrace))
          --depth;
        else if (depth == 0 && test(t) && !(t > 0 && toks[t - 1].is(Kw::operator_)))
          found = t; // (the last: left associative)
        // (a named cast's type, `static_cast<uint8>(a) != static_cast<uint8>(b)`: its `<` and `>` are no operators)
        if (t + 1 < to && toks[t + 1].is(P::Less) && (toks[t].is(Kw::static_cast_) || toks[t].is(Kw::reinterpret_cast_) || toks[t].is(Kw::const_cast_)))
        {
          int angles = 0;
          for (++t; t < to; ++t)
            if (toks[t].is(P::Less))
              ++angles;
            else if ((toks[t].is(P::Greater) && --angles == 0) || (toks[t].is(P::Shr) && (angles -= 2) <= 0))
              break;
        }
      }
      return found;
    };
    auto bitwise = [&](uint32_t t, P p) { return toks[t].is(p) && t > from && t + 1 < to && toks[t - 1].is(P::RParen) && toks[t + 1].is(P::LParen); };
    for (auto [kind, test] : std::initializer_list<std::pair<char, std::function<bool(uint32_t)>>>{
           {'|', [&](uint32_t t) { return toks[t].is(P::OrOr); }}, {'&', [&](uint32_t t) { return toks[t].is(P::AndAnd); }},
           {'|', [&](uint32_t t) { return bitwise(t, P::Pipe); }}, {'&', [&](uint32_t t) { return bitwise(t, P::Amp); }}})
      if (uint32_t t = find(test); t != UINT32_MAX)
      {
        out = {kind, from, to, t, {}};
        Node l, r;
        if (!parse(from, t, l) || !parse(t + 1, to, r))
          return false;
        out.kids = {l, r};
        return true;
      }
    // (a top-level `?`, `<`, `,`, an assignment: no form this reads)
    if (find([&](uint32_t t) { return toks[t].is(P::Question) || toks[t].is(P::Comma) || toks[t].is(P::Less) || toks[t].is(P::Greater) || toks[t].is(P::Assign); }) !=
        UINT32_MAX)
    {
      out = {'a', from, to, 0, {}};
      return true;
    }
    if (uint32_t t = find([&](uint32_t t) { return toks[t].is(P::EqEq) || toks[t].is(P::NotEq); }); t != UINT32_MAX)
    {
      out = {toks[t].is(P::EqEq) ? '=' : 'n', from, to, t, {}};
      // An operand in parentheses is one whatever it holds (FGuid's `((X.A ^ Y.A) | (X.B ^ Y.B)) != 0`); unparenthesized
      // (`(x) | (y) != z`), the comparison binds tighter than the `|`: no form this reads.
      auto wrapped = [&](uint32_t f, uint32_t e)
      {
        if (f + 1 >= e || !toks[f].is(P::LParen) || !toks[e - 1].is(P::RParen))
          return false;
        int depth = 0;
        for (uint32_t k = f; k < e; ++k)
        {
          if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
            ++depth;
          else if (toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::RBrace))
            --depth;
          if (depth == 0 && k + 1 < e)
            return false;
        }
        return true;
      };
      Node l, r;
      if (!parse(from, t, l) || !parse(t + 1, to, r))
        return false;
      if (l.kind != 'a')
      {
        if (!wrapped(from, t))
          return false;
        l = {'a', from, t, 0, {}};
      }
      if (r.kind != 'a')
      {
        if (!wrapped(t + 1, to))
          return false;
        r = {'a', t + 1, to, 0, {}};
      }
      out.kids = {l, r};
      return true;
    }
    if (toks[from].is(P::Bang))
    {
      out = {'!', from, to, from, {}};
      Node x;
      if (!parse(from + 1, to, x))
        return false;
      out.kids = {x};
      return true;
    }
    out = {'a', from, to, 0, {}};
    // `a.b.operator!=(c)`, the call of an object's comparison, is `a.b != c` (Unreal's TSharedStruct on the struct it holds);
    // `this->operator!=(c)`, the class's own, stays a call, which the forms below name
    if (toks[to - 1].is(P::RParen))
    {
      int depth = 0;
      uint32_t open = to - 1;
      for (;; --open)
      {
        if (toks[open].is(P::RParen) || toks[open].is(P::RBracket) || toks[open].is(P::RBrace))
          ++depth;
        else if ((toks[open].is(P::LParen) || toks[open].is(P::LBracket) || toks[open].is(P::LBrace)) && --depth == 0)
          break;
        if (open == from)
          return true;
      }
      if (open < from + 4 || open + 2 > to - 1 || !toks[open - 2].is(Kw::operator_) || !(toks[open - 1].is(P::EqEq) || toks[open - 1].is(P::NotEq)) ||
          !(toks[open - 3].is(P::Dot) || toks[open - 3].is(P::Arrow)) || (open == from + 4 && toks[from].is(Kw::this_)))
        return true;
      for (uint32_t t = open + 1, inside = 0; t < to - 1; ++t)
        if (toks[t].is(P::LParen) || toks[t].is(P::LBracket) || toks[t].is(P::LBrace))
          ++inside;
        else if (toks[t].is(P::RParen) || toks[t].is(P::RBracket) || toks[t].is(P::RBrace))
          --inside;
        else if (!inside && toks[t].is(P::Comma))
          return true;
      out = {toks[open - 1].is(P::EqEq) ? '=' : 'n', from, to, open - 1, {{'a', from, open - 3, 0, {}}, {'a', open + 1, to - 1, 0, {}}}};
    }
    return true;
  };
  // The terms of an or-tree of != (kind '|') or an and-tree of == (kind '&'), each an unordered operand pair.
  // (fn: the function whose parameters the operands name, by position: joinedOf)
  std::function<bool(const Node&, char, char, std::multiset<std::pair<std::string, std::string>>&, FunctionDecl*)> terms =
    [&](const Node& n, char tree, char comparison, std::multiset<std::pair<std::string, std::string>>& out, FunctionDecl* fn) -> bool
  {
    if (n.kind == tree)
      return terms(n.kids[0], tree, comparison, out, fn) && terms(n.kids[1], tree, comparison, out, fn);
    // A call of a class's operator of the comparison, qualified by the class (`Vec3<T>::operator!=(other)` of an or-tree of
    // !=, `Vec3<T>::operator==(other)` of an and-tree of ==, Imath's Euler<T> on its base), the pair of the class and the
    // arguments: kpp's operator!= that returns bool is only ever the negation of the ==, one that is not an error, so the
    // call of one is the negation of the call of the other. Not where a class of that name has an operator!= that returns
    // another type (NotEqualsAcross::otherReturns), a SIMD mask, whose != need not be the =='s negation.
    if (n.kind == 'a' && n.to >= n.from + 6 && toks[n.to - 1].is(P::RParen) && toks[n.from].getKind() == TokenKind::Identifier &&
        !across.otherReturns.count(spell(n.from)))
    {
      uint32_t op = n.from;
      while (op + 1 < n.to && !(toks[op].is(Kw::operator_) && toks[op + 1].is(comparison == 'n' ? P::NotEq : P::EqEq)))
        ++op;
      int depth = 0;
      uint32_t close = op + 2;
      if (op + 2 < n.to && toks[op + 2].is(P::LParen))
        for (; close < n.to; ++close)
        {
          if (toks[close].is(P::LParen) || toks[close].is(P::LBracket) || toks[close].is(P::LBrace))
            ++depth;
          else if ((toks[close].is(P::RParen) || toks[close].is(P::RBracket) || toks[close].is(P::RBrace)) && --depth == 0)
            break;
        }
      // (the class: its name, its template arguments, `::`)
      uint32_t qualifier = n.from + 1;
      if (qualifier < op && toks[qualifier].is(P::Less))
      {
        int angles = 0;
        for (; qualifier < op; ++qualifier)
          if (toks[qualifier].is(P::Less))
            ++angles;
          else if (toks[qualifier].is(P::Greater) && --angles == 0)
            break;
        ++qualifier; // (past the `>`; a `>>` closes no class here)
      }
      if (op + 2 < n.to && toks[op + 2].is(P::LParen) && close == n.to - 1 && qualifier + 1 == op && toks[qualifier].is(P::ColonColon))
      {
        out.insert({joinedOf(n.from, op, fn) + "operator==()", joinedOf(op + 3, n.to - 1, fn)});
        return true;
      }
    }
    if (n.kind != comparison)
      return false;
    std::string a = joinedOf(n.kids[0].from, n.kids[0].to, fn), b = joinedOf(n.kids[1].from, n.kids[1].to, fn);
    out.insert(a < b ? std::make_pair(a, b) : std::make_pair(b, a));
    return true;
  };
  // (owner: the path of its class, or of the namespace of a friend and a function; member: a class's own; elsewhere: a
  // member defined here whose class another file has)
  struct Function { FunctionDecl* f; Decl* scope; std::string params; bool isConst; std::string owner; bool member = false, elsewhere = false; };
  std::vector<Function> equals, notEquals;
  auto paramText = [&](FunctionDecl* f) { return notEqualParamText(toks, text, f); };
  // The file's classes by path, for a member defined below its class (a class template's, whose body stays outside:
  // `template<typename T> bool Range<T>::operator!=(const Sentinel&) const {...}`); a path two classes have is none.
  std::map<std::string, Decl*> classesByPath;
  std::function<void(Span<Decl*>, const std::string&)> collectClasses = [&](Span<Decl*> decls, const std::string& path)
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
        collectClasses(static_cast<NamespaceDecl*>(d)->decls, pathInside(path, d, symbols, toks, text));
      else if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isDefinition && !static_cast<ClassDecl*>(d)->name.empty())
      {
        std::string at = pathInside(path, d, symbols, toks, text);
        if (auto [it, fresh] = classesByPath.insert({at, d}); !fresh)
          it->second = nullptr;
        collectClasses(static_cast<ClassDecl*>(d)->members, at);
      }
  };
  collectClasses(parsed.decls, "");
  std::function<void(Span<Decl*>, Decl*, const std::string&)> collect = [&](Span<Decl*> decls, Decl* scope, const std::string& path)
  {
    for (Decl* d : decls)
    {
      if (d->kind == NodeKind::NamespaceDecl)
        collect(static_cast<NamespaceDecl*>(d)->decls, d, pathInside(path, d, symbols, toks, text));
      else if (d->kind == NodeKind::ClassDecl)
        collect(static_cast<ClassDecl*>(d)->members, d, pathInside(path, d, symbols, toks, text));
      else if (d->kind == NodeKind::FunctionDecl)
      {
        auto* f = static_cast<FunctionDecl*>(d);
        // (a class of the function's own, by its file's text and its place: Unreal's FTrackInfo in
        // FSampleTrackContainer::RemoveRedundantTracks, a struct with an operator!= alone)
        if (f->body)
          forEachNodeExcept(
            f->body,
            [&](::Node* x)
            {
              if (x->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(x)->isDefinition)
                collect(static_cast<ClassDecl*>(x)->members, static_cast<ClassDecl*>(x),
                        "@" + std::to_string(std::hash<std::string_view>{}(text)) + ":" + std::to_string(x->token));
            },
            [](::Node* x) { return x->kind == NodeKind::ClassDecl; });
        uint32_t op = f->name.empty() || f->name.last().special != 2 ? 0u : f->name.last().opToken;
        if (op != uint32_t(P::NotEq) && op != uint32_t(P::EqEq))
          continue;
        Function x{f, scope, paramText(f), bool(f->flags & DF_Const), path};
        if (f->name.parts.size() > 1)
        {
          // (a member defined below its class, here or in another file; else a function of the namespace it names, a
          // friend's: Unreal's FVersePath, `bool UE::Core::operator!=(...)`)
          if (!f->body)
            continue;
          x.owner = across.ownerPath(path, f, symbols, toks, text);
          auto c = classesByPath.find(x.owner);
          if (c != classesByPath.end() && !c->second)
            continue;
          x.scope = c != classesByPath.end() ? c->second : nullptr;
          x.elsewhere = c == classesByPath.end() && f->params.size() == 1;
          x.member = x.scope || x.elsewhere;
        }
        else
        {
          x.owner = notEqualOwner(path, f, scope);
          x.member = scope && scope->kind == NodeKind::ClassDecl && !(f->flags & DF_Friend);
        }
        (op == uint32_t(P::NotEq) ? notEquals : equals).push_back(x);
      }
    }
  };
  collect(parsed.decls, nullptr, "");
  if (notEquals.empty())
    return text;
  struct Edit { uint32_t offset, length; std::string text; };
  std::vector<Edit> edits;
  auto declStart = [&](FunctionDecl* f)
  {
    // back from the return type to just after what ends the declaration before it (`;`, a brace, an access label):
    // its specifiers, attributes, template header and requires-clause with it
    uint32_t t = f->returnType ? f->returnType->token : f->token;
    while (t > 0)
    {
      uint32_t p = t - 1;
      if (toks[p].is(P::Semi) || toks[p].is(P::LBrace) || toks[p].is(P::RBrace) ||
          (toks[p].is(P::Colon) && p > 0 && (toks[p - 1].is(Kw::public_) || toks[p - 1].is(Kw::private_) || toks[p - 1].is(Kw::protected_))))
        break;
      t = p;
    }
    // (a requires clause's own braces stop there: `template <...> requires (requires { a == b; }) bool operator!=(...)`)
    for (uint32_t k = t; k <= (f->returnType ? f->returnType->token : f->token); ++k)
      if (uint32_t head = constrainedTemplateHead(toks, k); head < t)
        return head;
    return t;
  };
  // the `!=` of `operator!=` (f->endToken when not found)
  auto operatorToken = [&](FunctionDecl* f)
  {
    uint32_t t = declStart(f);
    while (t + 1 < f->endToken && !(toks[t].is(Kw::operator_) && toks[t + 1].is(P::NotEq)))
      ++t;
    return t + 1 < f->endToken ? t + 1 : f->endToken;
  };
  auto removeDeclaration = [&](FunctionDecl* f)
  {
    uint32_t start = toks[declStart(f)].offset;
    uint32_t end = toks[f->endToken - 1].offset + toks[f->endToken - 1].length;
    uint32_t lineStart = start;
    while (lineStart > 0 && (text[lineStart - 1] == ' ' || text[lineStart - 1] == '\t'))
      --lineStart;
    uint32_t lineEnd = end;
    while (lineEnd < text.size() && (text[lineEnd] == ' ' || text[lineEnd] == '\t' || text[lineEnd] == '\r'))
      ++lineEnd;
    if ((lineStart == 0 || text[lineStart - 1] == '\n') && (lineEnd == text.size() || text[lineEnd] == '\n'))
      edits.push_back({lineStart, uint32_t(lineEnd + (lineEnd < text.size() ? 1 : 0) - lineStart), ""});
    else
      edits.push_back({start, end - start, ""});
  };
  auto keep = [&](const Function& n, const std::string& why)
  {
    // (its class, and its declaration as written up to its body, blanks collapsed)
    std::string owner;
    if (n.scope && n.scope->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(n.scope)->name.empty())
      owner = std::string(symbols.name(static_cast<ClassDecl*>(n.scope)->name.last().symbol)) + ": ";
    uint32_t from = toks[declStart(n.f)].offset, to = toks[n.f->endToken - 1].offset + toks[n.f->endToken - 1].length;
    std::string written;
    for (uint32_t k = from; k < to && written.size() < 160; ++k)
      if (!isspace((unsigned char)text[k]))
        written += text[k];
      else if (!written.empty() && written.back() != ' ')
        written += ' ';
    review.push_back("operator!= kept (" + why + "): " + owner + "`" + written + "`");
    counts.add("operator!= kept for review: " + why);
  };
  // (the definitions first: a declaration whose definition is below it in the file follows what was decided for it)
  std::stable_partition(notEquals.begin(), notEquals.end(), [](const Function& x) { return x.f->body != nullptr; });
  auto keyOf = [](const Function& x) { return (x.member ? std::to_string(uintptr_t(x.scope)) : "") + x.owner + "|" + x.params + "|" + (x.isConst ? "c" : ""); };
  auto acrossKey = [&](const Function& x) { return NotEqualsAcross::key(x.owner, notEqualParamText(toks, text, x.f, true), x.isConst); };
  std::map<std::string, char> decided; // 'd' dropped, 'm' made the ==
  // the `;` that ends the statement starting at start, at its depth (UINT32_MAX: none)
  auto statementEnd = [&](uint32_t start) -> uint32_t
  {
    int depth = 0;
    for (uint32_t k = start; k < toks.size(); ++k)
    {
      if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
        ++depth;
      else if (toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::RBrace))
        --depth;
      else if (depth == 0 && toks[k].is(P::Semi))
        return k;
    }
    return UINT32_MAX;
  };
  auto paramName = [&](FunctionDecl* g, size_t k) -> std::string
  {
    auto* p = static_cast<ParamDecl*>(g->params[k]);
    return p->name == UINT32_MAX ? std::string() : std::string(symbols.name(p->name));
  };
  // Whether a comparison (a node '=' or 'n') compares g's own operands in their order: `*this` and its parameter for a
  // member, its two parameters for a free function or a friend
  auto ownPair = [&](FunctionDecl* g, const Node& x) -> bool
  {
    if (x.kind != '=' && x.kind != 'n')
      return false;
    std::string a = joined(x.kids[0].from, x.kids[0].to), b = joined(x.kids[1].from, x.kids[1].to);
    bool member = ((g->parent && g->parent->kind == NodeKind::ClassDecl) || g->name.parts.size() > 1) && !(g->flags & (DF_Static | DF_Friend));
    if (member)
      return g->params.size() == 1 && a == "*this" && !paramName(g, 0).empty() && b == paramName(g, 0);
    return g->params.size() == 2 && !paramName(g, 0).empty() && a == paramName(g, 0) && b == paramName(g, 1);
  };
  // Whether g's body is one return of its own operands' == or != (as ownPair) negated: `return !(*this != other);`,
  // `return (!((*this) != m));`, `return !operator==(other);` (kind: '=' or 'n')
  auto returnsOwnNegated = [&](FunctionDecl* g, char kind) -> bool
  {
    if (!g->body || g->body->kind != NodeKind::BlockStmt)
      return false;
    auto* b = static_cast<BlockStmt*>(g->body);
    if (b->stmts.size() != 1 || !b->stmts[0] || b->stmts[0]->kind != NodeKind::ReturnStmt)
      return false;
    uint32_t from = b->stmts[0]->token + 1, to = statementEnd(from);
    Node x;
    if (to == UINT32_MAX || to == from || !parse(from, to, x) || x.kind != '!')
      return false;
    const Node& inner = x.kids[0];
    if (inner.kind == kind)
      return ownPair(g, inner);
    if (g->params.size() != 1 || paramName(g, 0).empty() || g->flags & (DF_Static | DF_Friend))
      return false;
    std::string call = joined(inner.from, inner.to), op = kind == '=' ? "operator==(" : "operator!=(";
    return call == op + paramName(g, 0) + ")" || call == "this->" + op + paramName(g, 0) + ")";
  };
  // The edits that make g's every return give the negation of its value (its lambdas' and local classes' returns
  // aside): `true` and `false` swapped, a leading `!` taken away, `x != y` written `x == y` (and an or of such, an and of
  // ==: in kpp, a != b is !(a == b)), any other value `!(value)`. False where a return has no value.
  auto negatedReturns = [&](FunctionDecl* g, std::vector<Edit>& out) -> bool
  {
    std::vector<ReturnStmt*> returns;
    forEachNodeExcept(
      g->body, [&](::Node* x) { if (x->kind == NodeKind::ReturnStmt) returns.push_back(static_cast<ReturnStmt*>(x)); },
      [](::Node* x) { return x->kind == NodeKind::LambdaExpr || x->kind == NodeKind::ClassDecl; });
    if (returns.empty())
      return false;
    for (ReturnStmt* r : returns)
    {
      uint32_t from = r->token + 1, to = statementEnd(from);
      if (!r->value || to == UINT32_MAX || to == from)
        return false;
      Node x;
      bool parsed = parse(from, to, x);
      std::multiset<std::pair<std::string, std::string>> unused;
      if (to == from + 1 && (spell(from) == "true" || spell(from) == "false"))
        out.push_back({toks[from].offset, toks[from].length, spell(from) == "true" ? "false" : "true"});
      else if (parsed && x.kind == '!')
        out.push_back({toks[x.from].offset, toks[x.from].length, ""});
      else if (parsed && x.kind != 'a' && terms(x, '|', 'n', unused, g))
      {
        std::function<void(const Node&)> flip = [&](const Node& y)
        {
          if (y.kind == 'n')
            out.push_back({toks[y.op].offset, toks[y.op].length, "=="});
          else if (y.kind == '|')
          {
            out.push_back({toks[y.op].offset, toks[y.op].length, toks[y.op].is(P::OrOr) ? "&&" : "&"});
            flip(y.kids[0]);
            flip(y.kids[1]);
          }
        };
        flip(x);
      }
      else
      {
        out.push_back({toks[from].offset, 0, "!("});
        out.push_back({toks[to - 1].offset + toks[to - 1].length, 0, ")"});
      }
    }
    return true;
  };
  for (const Function& n : notEquals)
  {
    FunctionDecl* f = n.f;
    if (f->returnType && spell(f->returnType->token) != "bool")
    {
      keep(n, "it returns " + std::string(spell(f->returnType->token)) + ", not bool");
      continue;
    }
    const Function* eq = nullptr;
    for (const Function& e : equals)
      if (e.member == n.member && (!n.member || e.scope == n.scope) && e.owner == n.owner && e.params == n.params && e.isConst == n.isConst &&
          (!eq || !eq->f->body))
        eq = &e; // (its definition rather than a declaration of it)
    // (an == of the same class, or namespace, and parameters that this file does not have: its != is not made the ==)
    std::string programKey = acrossKey(n);
    bool equalsElsewhere = !eq && (across.equalsDeclared.count(programKey) || across.equalsDefined.count(programKey));
    if (n.elsewhere)
      if (auto d = across.declared.find(programKey); d == across.declared.end() || d->second.count != 1 || !d->second.follows)
      {
        keep(n, "its class in another file, which has no such declaration, or more than one");
        continue;
      }
    // A virtual one (or one beside a virtual ==) goes by the rules below only where its class has its == and no class
    // derived from it overrides == or != (NotEqualsAcross::descendantCompares); otherwise only where it returns its
    // object's == negated, which the call dispatches as kpp's `!(a == b)` does (`return !(*this == other);`).
    bool overridable = (f->flags & (DF_Virtual | DF_Override)) || (eq && (eq->f->flags & (DF_Virtual | DF_Override)));
    std::string ownerName;
    if (n.scope && n.scope->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(n.scope)->name.empty())
      ownerName = std::string(symbols.name(static_cast<ClassDecl*>(n.scope)->name.last().symbol));
    // (what an alias named so in the class's own body names: its type's name, "" where it depends on a template parameter)
    auto aliasInClass = [&](Decl* cls, const std::string& alias) -> std::optional<std::string>
    {
      auto targetOf = [&](uint32_t from, uint32_t to) -> std::string
      {
        std::string out;
        bool dependent = false;
        int depth = 0;
        for (uint32_t k = from; k < to; ++k)
        {
          if (toks[k].is(P::Less) || toks[k].is(P::LParen) || toks[k].is(P::LBracket))
            ++depth;
          else if (toks[k].is(P::Greater) || toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::Shr))
          {
            depth -= toks[k].is(P::Shr) ? 2 : 1;
            if (depth <= 0 && k + 1 < to && toks[k + 1].is(P::ColonColon))
              dependent = true;
            depth = std::max(depth, 0);
          }
          else if (depth == 0 && toks[k].getKind() == TokenKind::Identifier)
          {
            out = std::string(spell(k));
            for (Decl* d = cls; d && !dependent; d = d->parent)
              for (Decl* tp : d->templateParams)
                if (static_cast<TemplateParamDecl*>(tp)->name == toks[k].id)
                  dependent = true;
          }
        }
        return dependent ? "" : out;
      };
      int depth = 0;
      for (uint32_t k = cls->token; k < cls->endToken && k < toks.size(); ++k)
      {
        if (toks[k].is(P::LBrace))
          ++depth;
        else if (toks[k].is(P::RBrace))
          --depth;
        else if (depth != 1)
          continue;
        else if (toks[k].is(Kw::using_) && k + 2 < toks.size() && spell(k + 1) == alias && toks[k + 2].is(P::Assign))
        {
          uint32_t end = k + 3;
          while (end < toks.size() && !toks[end].is(P::Semi))
            ++end;
          return targetOf(k + 3, end);
        }
        else if (toks[k].is(Kw::typedef_))
        {
          uint32_t end = k + 1;
          while (end < toks.size() && !toks[end].is(P::Semi) && !toks[end].is(P::LBrace))
            ++end;
          if (end < toks.size() && toks[end].is(P::Semi) && spell(end - 1) == alias)
            return targetOf(k + 1, end - 1);
        }
      }
      return std::nullopt;
    };
    // (the name of the type its == takes, "" where it is not known: a template parameter's, `typename X<T>::type`)
    auto takenName = [&](FunctionDecl* g) -> std::string
    {
      if (g->params.size() != 1)
        return "";
      auto* pd = static_cast<ParamDecl*>(g->params[0]);
      uint32_t from = pd->type ? std::min(pd->type->token, pd->token) : pd->token;
      std::string name;
      bool dependent = false;
      int depth = 0;
      for (uint32_t k = from; k < toks.size(); ++k)
      {
        if (toks[k].getKind() == TokenKind::Identifier && pd->name != UINT32_MAX && toks[k].id == pd->name && depth == 0)
          break;
        if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::Less))
          ++depth;
        else if (toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::Greater) || toks[k].is(P::Shr))
        {
          if (depth == 0)
            break;
          depth -= toks[k].is(P::Shr) ? 2 : 1;
          if (depth <= 0 && k + 1 < toks.size() && toks[k + 1].is(P::ColonColon))
            dependent = true;
          depth = std::max(depth, 0);
        }
        else if (depth == 0 && (toks[k].is(P::Comma) || toks[k].is(P::Assign)))
          break;
        else if (depth == 0 && toks[k].getKind() == TokenKind::Identifier)
        {
          name = std::string(spell(k));
          for (Decl* d = g; d && !dependent; d = d->parent)
            for (Decl* tp : d->templateParams)
              if (static_cast<TemplateParamDecl*>(tp)->name == toks[k].id)
                dependent = true;
        }
      }
      if (dependent)
        return "";
      // (an alias of its class stands for the type it names, not for the program's aliases so named: Freestyle's
      // `typedef __point_iterator<Traits> Self;` beside other classes' Self)
      for (int hops = 0; hops < 4 && n.scope; ++hops)
      {
        std::optional<std::string> target = aliasInClass(n.scope, name);
        if (!target)
          break;
        if (target->empty() || *target == name)
          return *target;
        name = *target;
      }
      return name;
    };
    bool dispatchedOnly =
        overridable && (!eq || ownerName.empty() || across.descendantCompares(ownerName, takenName(eq->f)));
    if (f->flags & DF_Default)
    {
      removeDeclaration(f);
      decided[keyOf(n)] = 'd';
      counts.add("operator!= dropped: defaulted");
      continue;
    }
    auto onlyReturn = [&](FunctionDecl* g, uint32_t& from, uint32_t& to) -> bool
    {
      if (!g->body || g->body->kind != NodeKind::BlockStmt)
        return false;
      auto* b = static_cast<BlockStmt*>(g->body);
      if (b->stmts.size() != 1 || !b->stmts[0] || b->stmts[0]->kind != NodeKind::ReturnStmt)
        return false;
      from = b->stmts[0]->token + 1;
      int depth = 0;
      for (to = from; to < toks.size(); ++to)
      {
        if (toks[to].is(P::LParen) || toks[to].is(P::LBracket) || toks[to].is(P::LBrace))
          ++depth;
        else if (toks[to].is(P::RParen) || toks[to].is(P::RBracket) || toks[to].is(P::RBrace))
          --depth;
        else if (depth == 0 && toks[to].is(P::Semi))
          break;
      }
      return to < toks.size() && from < to;
    };
    // The body's last statement a return, and nothing before it returning or throwing (`ensure(...); return a != b;`,
    // Unreal's TRangedForIterator): its expression, which an operator!= made the == negates alone; never for one
    // dropped, whose statements before would go with it.
    auto lastReturn = [&](FunctionDecl* g, uint32_t& from, uint32_t& to) -> bool
    {
      if (!g->body || g->body->kind != NodeKind::BlockStmt)
        return false;
      auto* b = static_cast<BlockStmt*>(g->body);
      Stmt* last = b->stmts.empty() ? nullptr : b->stmts[b->stmts.size() - 1];
      if (!last || last->kind != NodeKind::ReturnStmt)
        return false;
      // (a lambda's own return is none of the function's: `ensure(c, [&]() { return "..."; });`, the message of Unreal's
      // ensureMsgf before TRangedForIterator's return)
      bool leaves = false;
      for (size_t k = 0; k + 1 < b->stmts.size(); ++k)
        forEachNodeExcept(
          b->stmts[k],
          [&](::Node* x) { leaves = leaves || x->kind == NodeKind::ReturnStmt || x->kind == NodeKind::ThrowExpr || x->kind == NodeKind::GotoStmt; },
          [](::Node* x) { return x->kind == NodeKind::LambdaExpr; });
      if (leaves)
        return false;
      from = last->token + 1;
      int depth = 0;
      for (to = from; to < toks.size(); ++to)
      {
        if (toks[to].is(P::LParen) || toks[to].is(P::LBracket) || toks[to].is(P::LBrace))
          ++depth;
        else if (toks[to].is(P::RParen) || toks[to].is(P::RBracket) || toks[to].is(P::RBrace))
          --depth;
        else if (depth == 0 && toks[to].is(P::Semi))
          break;
      }
      return to < toks.size() && from < to;
    };
    // `check(this); return !(*this == Other);` (Unreal's FCommonInputActionDataBase): an assert of `this`, which is never
    // null, says nothing: its return alone
    auto afterThisAssert = [&](FunctionDecl* g, uint32_t& from, uint32_t& to) -> bool
    {
      auto* b = g->body && g->body->kind == NodeKind::BlockStmt ? static_cast<BlockStmt*>(g->body) : nullptr;
      if (!b || b->stmts.size() != 2 || !b->stmts[0])
        return false;
      uint32_t end = statementEnd(b->stmts[0]->token);
      std::string assertion = end == UINT32_MAX ? "" : joined(b->stmts[0]->token, end);
      return (assertion == "release_assert(this)" || assertion == "assert(this)") && lastReturn(g, from, to);
    };
    uint32_t from = 0, to = 0;
    if (dispatchedOnly)
    {
      // (Freestyle's Interface0DIteratorNested: `virtual bool operator!=(const Interface0DIteratorNested &it) const {
      // return !(*this == it); }` beside a pure virtual ==, which the iterators derived from it override)
      if (returnsOwnNegated(f, '='))
      {
        removeDeclaration(f);
        decided[keyOf(n)] = 'd';
        counts.add("operator!= dropped: virtual, the negation of its object's ==");
        continue;
      }
      if (!f->body)
        if (auto d = decided.find(keyOf(n)); d != decided.end() && d->second == 'd')
        {
          removeDeclaration(f);
          counts.add("operator!= declaration dropped with its definition");
          continue;
        }
      keep(n, eq ? "virtual, a class derived from its class overrides == or !=" : "virtual, no == of its parameters beside it");
      continue;
    }
    if (f->flags & DF_Delete)
    {
      // `friend bool operator!=(const TSet&, const TSet&) = delete;` beside a deleted == (Unreal's containers): kpp's
      // `a != b` is `!(a == b)`, which the deleted == refuses already
      if (eq && (eq->f->flags & DF_Delete))
      {
        removeDeclaration(f);
        decided[keyOf(n)] = 'd';
        counts.add("operator!= dropped: deleted, as its == is");
        continue;
      }
      keep(n, "deleted, its == not");
      continue;
    }
    if (!f->body)
    {
      if (auto d = decided.find(keyOf(n)); d != decided.end() && d->second == 'd')
      {
        removeDeclaration(f);
        counts.add("operator!= declaration dropped with its definition");
        continue;
      }
      // (its definition made the ==, the == it was beside dropped: that =='s declaration stays, where there is one)
      if (auto d = decided.find(keyOf(n)); d != decided.end() && d->second == 'm' && eq)
      {
        removeDeclaration(f);
        counts.add("operator!= declaration dropped: its definition made the ==");
        continue;
      }
      // (its definition in another file, or here at a friend's namespace's scope: as was decided for that)
      if (char outcome = across.outcome(programKey, n.member); outcome == 'd' || (outcome == 'm' && eq))
      {
        removeDeclaration(f);
        counts.add("operator!= declaration dropped with its definition in another file or scope");
        continue;
      }
      else if (uint32_t opTok = outcome == 'm' && !equalsElsewhere ? operatorToken(f) : f->endToken; opTok < f->endToken)
      {
        edits.push_back({toks[opTok].offset, toks[opTok].length, "=="});
        counts.add("operator!= declaration made the == its definition in another file or scope is");
        continue;
      }
      if (across.defined.count(programKey))
      {
        keep(n, "its definition kept, or not the only one");
        continue;
      }
      // Declared beside an == declared alike, neither defined anywhere in the program (Unreal's FSetByCallerFloat): no
      // program that builds calls it, and kpp's a != b, !(a == b), calls that ==, undefined as the != was
      if (eq && !eq->f->body && !(eq->f->flags & (DF_Default | DF_Delete)) && across.equalsDeclared.count(programKey) &&
          !across.equalsDefined.count(programKey))
      {
        removeDeclaration(f);
        counts.add("operator!= dropped: declared and never defined, as its == is");
        continue;
      }
      // `template <typename T2> bool operator!=(scoped_array<T2> const& p2) const;` beside an == declared alike, neither
      // defined (libmv's scoped_array, Google's way to forbid comparing two kinds of it): a template's member that the
      // program does not define is called by no program that builds, and kpp's a != b, !(a == b), calls that ==,
      // undefined and private as the != was
      bool templated = f->isTemplate || (n.scope && n.scope->kind == NodeKind::ClassDecl && n.scope->isTemplate);
      if (eq && templated && !eq->f->body && !(eq->f->flags & (DF_Default | DF_Delete)) &&
          std::none_of(notEquals.begin(), notEquals.end(), [&](const Function& x) { return x.f->body && keyOf(x) == keyOf(n); }) &&
          std::none_of(equals.begin(), equals.end(), [&](const Function& x) { return x.f->body && keyOf(x) == keyOf(*eq); }))
      {
        removeDeclaration(f);
        decided[keyOf(n)] = 'd';
        counts.add("operator!= dropped: a template's, declared and never defined, as its == is");
        continue;
      }
      if (!eq && !equalsElsewhere)
      {
        // A declaration whose body is elsewhere (a class template's member defined below its class, Unreal's
        // TDirectoryTree::TIterator): with no == of its parameters, its definition is made the == where it is (below),
        // so the declaration is too (a definition kept for review leaves the two apart: an error, never another call)
        uint32_t opTok = operatorToken(f);
        if (opTok >= f->endToken)
        {
          keep(n, "its operator token not found");
          continue;
        }
        edits.push_back({toks[opTok].offset, toks[opTok].length, "=="});
        counts.add("operator!= declaration made the == its definition is: no == of its parameters");
        continue;
      }
      keep(n, "no body here");
      continue;
    }
    // An == written as this != negated (`return !(a != b);`, Blender's iterators, Freestyle's materials): the != is the
    // test, so it is made the ==, each of its returns negated, and that == goes (its declaration elsewhere stays)
    if (eq && eq->f->body && eq->f->params.size() == f->params.size() && returnsOwnNegated(eq->f, 'n'))
    {
      std::vector<Edit> negation;
      uint32_t opTok = operatorToken(f);
      if (opTok >= f->endToken || !negatedReturns(f, negation))
      {
        keep(n, "its == is written through !=, a return of it not read");
        continue;
      }
      removeDeclaration(eq->f);
      edits.push_back({toks[opTok].offset, toks[opTok].length, "=="});
      edits.insert(edits.end(), negation.begin(), negation.end());
      counts.add("operator!= made the ==, its == written through it dropped");
      decided[keyOf(n)] = 'm';
      continue;
    }
    // Whether an expression x of the != is one y of the ==, or its negation by De Morgan's laws, their operands in either
    // order: `(Type != Other.Type) || (!IsOpen() && (Value != Other.Value))` of `(Type == Other.Type) && (IsOpen() ||
    // (Value == Other.Value))` (Unreal's TRangeBound; FMD5Hash's the same with the validity first)
    std::function<bool(const Node&, const Node&)> same, negation;
    auto pairOf = [&](const Node& x, FunctionDecl* fx)
    {
      std::string a = joinedOf(x.kids[0].from, x.kids[0].to, fx), b = joinedOf(x.kids[1].from, x.kids[1].to, fx);
      return a < b ? std::make_pair(a, b) : std::make_pair(b, a);
    };
    // (x of the !=, y of the ==)
    same = [&](const Node& x, const Node& y) -> bool
    {
      if (x.kind != y.kind)
        return false;
      switch (x.kind)
      {
        case 'a':
          return joinedOf(x.from, x.to, f) == joinedOf(y.from, y.to, eq->f);
        case '=':
        case 'n':
          return pairOf(x, f) == pairOf(y, eq->f);
        case '!':
          return same(x.kids[0], y.kids[0]);
        default:
          return toks[x.op].is(P::OrOr) == toks[y.op].is(P::OrOr) && toks[x.op].is(P::AndAnd) == toks[y.op].is(P::AndAnd) &&
                 ((same(x.kids[0], y.kids[0]) && same(x.kids[1], y.kids[1])) || (same(x.kids[0], y.kids[1]) && same(x.kids[1], y.kids[0])));
      }
    };
    negation = [&](const Node& x, const Node& y) -> bool
    {
      if (x.kind == '!' && same(x.kids[0], y))
        return true;
      if (y.kind == '!' && same(x, y.kids[0]))
        return true;
      if ((x.kind == 'n' && y.kind == '=') || (x.kind == '=' && y.kind == 'n'))
        return pairOf(x, f) == pairOf(y, eq->f);
      // (|| against &&, never the bitwise | and &: their operands are not bools)
      if (((x.kind == '|' && y.kind == '&') || (x.kind == '&' && y.kind == '|')) && toks[x.op].is(x.kind == '|' ? P::OrOr : P::AndAnd) &&
          toks[y.op].is(y.kind == '|' ? P::OrOr : P::AndAnd))
        return (negation(x.kids[0], y.kids[0]) && negation(x.kids[1], y.kids[1])) ||
               (negation(x.kids[0], y.kids[1]) && negation(x.kids[1], y.kids[0]));
      return false;
    };
    Node e;
    if (!(onlyReturn(f, from, to) || afterThisAssert(f, from, to) || (!eq && lastReturn(f, from, to))) || !parse(from, to, e))
    {
      // Statement by statement the =='s, each return its negation (Unreal's TRange: `if (IsEmpty() && Other.IsEmpty())
      // return false; return (LowerBound != Other.LowerBound) || ...;` beside == returning true and the `==`s and `&&`s)
      auto closing = [&](uint32_t open) -> uint32_t
      {
        int depth = 0;
        for (uint32_t k = open; k < toks.size(); ++k)
        {
          if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
            ++depth;
          else if ((toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::RBrace)) && --depth == 0)
            return k;
        }
        return UINT32_MAX;
      };
      auto semicolon = [&](uint32_t start) -> uint32_t // (the `;` that ends a simple statement, at its depth)
      {
        int depth = 0;
        for (uint32_t k = start; k < toks.size(); ++k)
        {
          if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
            ++depth;
          else if (toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::RBrace))
            --depth;
          else if (depth == 0 && toks[k].is(P::Semi))
            return k;
        }
        return UINT32_MAX;
      };
      auto negates = [&](uint32_t xf, uint32_t xt, FunctionDecl* fx, uint32_t ef, uint32_t et, FunctionDecl* fe) -> bool
      {
        while (xt > xf + 1 && toks[xf].is(P::LParen) && closing(xf) == xt - 1)
          ++xf, --xt;
        while (et > ef + 1 && toks[ef].is(P::LParen) && closing(ef) == et - 1)
          ++ef, --et;
        if (xt == xf + 1 && et == ef + 1)
          return (spell(xf) == "false" && spell(ef) == "true") || (spell(xf) == "true" && spell(ef) == "false");
        Node x, y;
        if (!parse(xf, xt, x) || !parse(ef, et, y))
          return false;
        if (x.kind == '!' && joinedOf(x.kids[0].from, x.kids[0].to, fx) == joinedOf(ef, et, fe))
          return true;
        if (y.kind == '!' && joinedOf(y.kids[0].from, y.kids[0].to, fe) == joinedOf(xf, xt, fx))
          return true;
        std::multiset<std::pair<std::string, std::string>> xs, ys;
        return (terms(x, '|', 'n', xs, fx) && terms(y, '&', '=', ys, fe) && xs == ys) || negation(x, y);
      };
      std::function<bool(Stmt*, Stmt*)> negatedStatement = [&](Stmt* a, Stmt* b) -> bool
      {
        if (!a || !b || a->kind != b->kind)
          return false;
        switch (a->kind)
        {
          case NodeKind::BlockStmt:
          {
            auto* x = static_cast<BlockStmt*>(a);
            auto* y = static_cast<BlockStmt*>(b);
            if (x->stmts.size() != y->stmts.size())
              return false;
            for (uint32_t k = 0; k < x->stmts.size(); ++k)
              if (!negatedStatement(x->stmts[k], y->stmts[k]))
                return false;
            return true;
          }
          case NodeKind::ReturnStmt:
          {
            uint32_t xe = semicolon(a->token + 1), ye = semicolon(b->token + 1);
            return xe != UINT32_MAX && ye != UINT32_MAX && xe > a->token + 1 && ye > b->token + 1 &&
                   negates(a->token + 1, xe, f, b->token + 1, ye, eq->f);
          }
          case NodeKind::ForStmt:
          case NodeKind::RangeForStmt:
          case NodeKind::WhileStmt:
          {
            // (the same head, from the keyword to the body, and the bodies each other's negation: Freestyle's Vec,
            // `for (uint i = 0; i < N; i++) { if (this->_coord[i] != v[i]) { return true; } } return false;`)
            auto body = [](Stmt* s) -> Stmt*
            {
              if (s->kind == NodeKind::ForStmt)
                return static_cast<ForStmt*>(s)->body;
              if (s->kind == NodeKind::RangeForStmt)
                return static_cast<RangeForStmt*>(s)->body;
              return static_cast<WhileStmt*>(s)->body;
            };
            Stmt* xb = body(a);
            Stmt* yb = body(b);
            if (!xb || !yb || xb->token <= a->token || yb->token <= b->token)
              return false;
            for (uint32_t k = a->token; k < xb->token; ++k)
              if (toks[k].is(Kw::return_) || toks[k].is(Kw::throw_))
                return false;
            return joinedOf(a->token, xb->token, f) == joinedOf(b->token, yb->token, eq->f) && negatedStatement(xb, yb);
          }
          case NodeKind::IfStmt:
          {
            auto* x = static_cast<IfStmt*>(a);
            auto* y = static_cast<IfStmt*>(b);
            if (x->init || y->init || x->ifConsteval || y->ifConsteval || x->isConstexpr != y->isConstexpr || !x->cond || !y->cond ||
                !toks[a->token + 1].is(P::LParen) || !toks[b->token + 1].is(P::LParen))
              return false;
            uint32_t xc = closing(a->token + 1), yc = closing(b->token + 1);
            if (xc == UINT32_MAX || yc == UINT32_MAX || joinedOf(a->token + 2, xc, f) != joinedOf(b->token + 2, yc, eq->f))
              return false;
            if (!negatedStatement(x->then, y->then))
              return false;
            return (!x->else_ && !y->else_) || negatedStatement(x->else_, y->else_);
          }
          default:
          {
            // (any other statement: the same, returning nothing)
            uint32_t xe = semicolon(a->token), ye = semicolon(b->token);
            if (xe == UINT32_MAX || ye == UINT32_MAX)
              return false;
            for (uint32_t k = a->token; k < xe; ++k)
              if (toks[k].is(Kw::return_) || toks[k].is(Kw::throw_))
                return false;
            return joinedOf(a->token, xe, f) == joinedOf(b->token, ye, eq->f);
          }
        }
      };
      if (eq && eq->f->body && f->body && eq->f->params.size() == f->params.size() && negatedStatement(f->body, eq->f->body))
      {
        removeDeclaration(f);
        decided[keyOf(n)] = 'd';
        counts.add("operator!= dropped: statement by statement the negation of ==");
        continue;
      }
      if (!eq && !equalsElsewhere)
      {
        // (made the ==, each return negated: Blender's workbench `bool operator!=(const View3DShading &a, const
        // View3DShading &b)`, a run of `if (a.x != b.x) { return true; }` ending `return false;`)
        std::vector<Edit> negation;
        uint32_t opTok = operatorToken(f);
        if (opTok < f->endToken && negatedReturns(f, negation))
        {
          edits.push_back({toks[opTok].offset, toks[opTok].length, "=="});
          edits.insert(edits.end(), negation.begin(), negation.end());
          counts.add("operator!= made the == it negates: no == of its parameters");
          decided[keyOf(n)] = 'm';
          continue;
        }
      }
      keep(n, "a body other than one return");
      continue;
    }
    // the names `*this` and the parameters, whose == is the class's or the pair's
    std::set<std::string> selves;
    if (n.member && !(f->flags & DF_Static))
      selves.insert("*this"); // (a member, also one defined below its class)
    // (`bool operator!=(nullptr_t) const { return !(*this == nullptr); }`: the parameter's one value)
    if (f->params.size() == 1)
      if (std::string type = n.params.substr(0, n.params.size() - 1);
          type == "nullptr_t" || type == "std::nullptr_t" || type == "decltype(nullptr)" || type == "TYPE_OF_NULLPTR")
        selves.insert("nullptr");
    for (Decl* p : f->params)
      if (static_cast<ParamDecl*>(p)->name != UINT32_MAX)
        selves.insert(std::string(symbols.name(static_cast<ParamDecl*>(p)->name)));
    auto isSelfPair = [&](const Node& c)
    {
      std::string a = joined(c.kids[0].from, c.kids[0].to), b = joined(c.kids[1].from, c.kids[1].to);
      return a != b && selves.count(a) && selves.count(b);
    };
    // == written through != (`return !(*this != other);`): this != is the real one
    bool eqThroughNotEqual = false;
    if (eq)
    {
      uint32_t ef = 0, et = 0;
      Node ee;
      if (eq->f->body && onlyReturn(eq->f, ef, et))
      {
        std::string body = joined(ef, et);
        eqThroughNotEqual = body.find("operator!=") != std::string::npos ||
                            (parse(ef, et, ee) && ee.kind == '!' && ee.kids[0].kind == 'n' && isSelfPair(ee.kids[0]));
      }
    }
    if (eqThroughNotEqual)
    {
      keep(n, "its == is written through !=");
      continue;
    }
    if (e.kind == '!')
    {
      const Node& x = e.kids[0];
      std::string inner = joined(x.from, x.to);
      // (`!(FConfigValue::operator==(Other))`: the class's own ==, named through the class)
      std::string ownQualified;
      if (n.member)
        ownQualified = n.owner.substr(n.owner.rfind(':') == std::string::npos ? 0 : n.owner.rfind(':') + 1) + "::operator==(";
      bool callsEquals = (x.kind == '=' && isSelfPair(x)) || inner.rfind("operator==(", 0) == 0 || inner.rfind("this->operator==(", 0) == 0 ||
                         (!ownQualified.empty() && inner.rfind(ownQualified, 0) == 0);
      // `return !this->Equals(other);` beside an == whose body is `return this->Equals(other);`, its parameters named alike
      // or not (Unreal's TBigInt IsEqual, TMemoryView and FCbPackage Equals): the same test, negated.
      if (!callsEquals && eq && eq->f->body && eq->f->params.size() == f->params.size())
      {
        uint32_t ef = 0, et = 0;
        if (onlyReturn(eq->f, ef, et))
        {
          // the tokens' spellings, each parameter's name written as its position
          auto normalized = [&](uint32_t from, uint32_t to, FunctionDecl* fn)
          {
            std::string out;
            for (uint32_t t = from; t < to; ++t)
            {
              std::string_view word = spell(t);
              std::string piece(word);
              for (size_t k = 0; k < fn->params.size(); ++k)
                if (static_cast<ParamDecl*>(fn->params[k])->name != UINT32_MAX && symbols.name(static_cast<ParamDecl*>(fn->params[k])->name) == word)
                  piece = "#" + std::to_string(k);
              out += piece + " ";
            }
            return out;
          };
          uint32_t xf = x.from, xt = x.to;
          // (`!(expression)`: the expression inside the parentheses)
          while (xt > xf + 1 && toks[xf].is(P::LParen) && toks[xt - 1].is(P::RParen))
            ++xf, --xt;
          while (et > ef + 1 && toks[ef].is(P::LParen) && toks[et - 1].is(P::RParen))
            ++ef, --et;
          callsEquals = normalized(xf, xt, f) == normalized(ef, et, eq->f);
        }
      }
      if (callsEquals)
      {
        removeDeclaration(f);
        decided[keyOf(n)] = 'd';
        counts.add("operator!= dropped: the negation of ==");
        continue;
      }
      if (!eq && !equalsElsewhere)
      {
        // (made the ==: `return !x;` is `return x;`)
        uint32_t opTok = operatorToken(f);
        if (opTok >= f->endToken)
        {
          keep(n, "its operator token not found");
          continue;
        }
        edits.push_back({toks[opTok].offset, toks[opTok].length, "=="});
        edits.push_back({toks[e.from].offset, toks[e.from].length, ""});
        counts.add("operator!= made the == it negates: no == of its parameters");
        decided[keyOf(n)] = 'm';
        continue;
      }
      keep(n, "a negation of something else than its ==");
      continue;
    }
    std::multiset<std::pair<std::string, std::string>> ne;
    if (terms(e, '|', 'n', ne, f))
    {
      if (eq)
      {
        uint32_t ef = 0, et = 0;
        Node ee;
        std::multiset<std::pair<std::string, std::string>> eqTerms;
        // (the parameters by position: FLinearColor's == names its ColorB, its != Other)
        if (eq->f->body && eq->f->params.size() == f->params.size() && onlyReturn(eq->f, ef, et) && parse(ef, et, ee) &&
            terms(ee, '&', '=', eqTerms, eq->f) && eqTerms == ne)
        {
          removeDeclaration(f);
          decided[keyOf(n)] = 'd';
          counts.add("operator!= dropped: its terms the negation of =='s");
          continue;
        }
        // (a defaulted == compares the bases and each data member: the same when the class has no base and the terms
        // are `this->m != p.m`, each data member once)
        if ((eq->f->flags & DF_Default) && n.scope && n.scope->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(n.scope)->bases.empty() &&
            f->params.size() == 1 && static_cast<ParamDecl*>(f->params[0])->name != UINT32_MAX)
        {
          std::string other = "#0"; // (its parameter, by position: joinedOf)
          std::multiset<std::pair<std::string, std::string>> members;
          for (Decl* m : static_cast<ClassDecl*>(n.scope)->members)
            if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static) && static_cast<VariableDecl*>(m)->name.parts.size() == 1)
            {
              // (an array member: a defaulted == compares its elements, `this->a != other.a` its addresses)
              for (uint32_t k = m->token; k < m->endToken && k < toks.size(); ++k)
                if (toks[k].is(P::LBracket))
                  members.insert({"[", "array"});
              std::string name(symbols.name(static_cast<VariableDecl*>(m)->name.last().symbol));
              std::string a = "this->" + name, b = other + "." + name;
              members.insert(a < b ? std::make_pair(a, b) : std::make_pair(b, a));
            }
          if (!members.empty() && members == ne)
          {
            removeDeclaration(f);
            decided[keyOf(n)] = 'd';
            counts.add("operator!= dropped: its terms the negation of the defaulted =='s");
            continue;
          }
        }
        keep(n, "its terms are not its =='s negated");
        continue;
      }
      if (equalsElsewhere)
      {
        keep(n, "its == in another file, not its negation as written");
        continue;
      }
      // (made the ==: each != written ==, each || &&, each | &)
      uint32_t opTok = operatorToken(f);
      if (opTok >= f->endToken)
      {
        keep(n, "its operator token not found");
        continue;
      }
      edits.push_back({toks[opTok].offset, toks[opTok].length, "=="});
      std::function<void(const Node&)> flip = [&](const Node& x)
      {
        if (x.kind == 'n')
          edits.push_back({toks[x.op].offset, toks[x.op].length, "=="});
        else if (x.kind == '|')
        {
          edits.push_back({toks[x.op].offset, toks[x.op].length, toks[x.op].is(P::OrOr) ? "&&" : "&"});
          flip(x.kids[0]);
          flip(x.kids[1]);
        }
      };
      flip(e);
      counts.add("operator!= made the == it negates: no == of its parameters");
      decided[keyOf(n)] = 'm';
      continue;
    }
    if (eq && eq->f->body && eq->f->params.size() == f->params.size())
    {
      // `return x;` beside an == whose body is `return !x;` (`operator!=(nullptr_t)` returning `IsValid()` beside an ==
      // returning `!IsValid()`, Unreal's TPimplPtr and TCbFieldIterator; `(bool)*this` beside `!*this`, TFunction), and
      // `return false;` beside `return true;` (FNull): the same test, negated
      uint32_t ef = 0, et = 0;
      Node ee;
      uint32_t xf = e.from, xt = e.to;
      if (xt > xf + 3 && toks[xf].is(P::LParen) && spell(xf + 1) == "bool" && toks[xf + 2].is(P::RParen))
        xf += 3; // (a value tested as a bool: `(bool)x` is x)
      std::string tested = joinedOf(xf, xt, f);
      if (onlyReturn(eq->f, ef, et) && parse(ef, et, ee) &&
          ((ee.kind == '!' && joinedOf(ee.kids[0].from, ee.kids[0].to, eq->f) == tested) ||
           (xt == xf + 1 && et == ef + 1 && ((tested == "false" && spell(ef) == "true") || (tested == "true" && spell(ef) == "false")))))
      {
        removeDeclaration(f);
        decided[keyOf(n)] = 'd';
        counts.add("operator!= dropped: the negation of ==");
        continue;
      }
    }
    if (!eq && !equalsElsewhere)
    {
      // (made the ==: `return x;` is `return !(x);`)
      uint32_t opTok = operatorToken(f);
      if (opTok >= f->endToken)
      {
        keep(n, "its operator token not found");
        continue;
      }
      edits.push_back({toks[opTok].offset, toks[opTok].length, "=="});
      edits.push_back({toks[from].offset, 0, "!("});
      edits.push_back({toks[to - 1].offset + toks[to - 1].length, 0, ")"});
      counts.add("operator!= made the == it negates: no == of its parameters");
      decided[keyOf(n)] = 'm';
      continue;
    }
    {
      // The =='s expression negated by De Morgan's laws
      uint32_t ef = 0, et = 0;
      Node ee;
      if (eq && eq->f->body && eq->f->params.size() == f->params.size() && onlyReturn(eq->f, ef, et) && parse(ef, et, ee) && negation(e, ee))
      {
        removeDeclaration(f);
        decided[keyOf(n)] = 'd';
        counts.add("operator!= dropped: the negation of =='s expression");
        continue;
      }
    }
    keep(n, "a body of another form");
  }
  if (decisions)
  {
    for (const Function& n : notEquals)
      if (n.f->body || (n.f->flags & (DF_Default | DF_Delete)))
      {
        auto d = decided.find(keyOf(n));
        (*decisions)[acrossKey(n)] += d == decided.end() ? 'k' : d->second;
      }
    return text;
  }
  if (edits.empty())
    return text;
  std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.offset > b.offset; });
  std::string out = text;
  for (const Edit& e : edits)
    out.replace(e.offset, e.length, e.text);
  return out;
}

// What becomes of an output file's definitions of !=, into NotEqualsAcross::decided (withNotEqualsDropped's rules).
static void noteNotEqualDecisions(const std::string& text, NotEqualsAcross& across)
{
  Counts counts;
  std::vector<std::string> review;
  withNotEqualsDropped(text, counts, review, across, &across.decided);
}

// The marks markInlineBody left in an output file's text, resolved: each marked definition's body
// (from where its declarator ends) replaces its declaration's `;`, indented as the declaration is,
// and the definition goes. A declaration whose definition this text has not (it is in a part a
// configuration leaves out) keeps its `;`; a definition whose declaration is not here stays.
static std::string resolveInlineBodies(std::string text, Counts& counts)
{
  if (text.find("/*kpp:") == std::string::npos)
    return text;
  auto lineIndent = [&](size_t at)
  {
    size_t lineStart = text.rfind('\n', at);
    lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
    size_t end = lineStart;
    while (end < text.size() && (text[end] == ' ' || text[end] == '\t'))
      ++end;
    return text.substr(lineStart, end - lineStart);
  };
  // (marks that coincide, `*//*kpp:def:`, come from declarations or definitions one macro's use
  // makes, which share its tokens: none of them moves)
  std::set<std::string> shared;
  for (const char* kind : {"/*kpp:def:", "/*kpp:inline:"})
    for (size_t at = text.find(kind); at != std::string::npos; at = text.find(kind, at + 1))
    {
      size_t idStart = at + strlen(kind), idEnd = text.find_first_not_of("0123456789", idStart);
      size_t previous = at >= 2 ? text.rfind("/*", at - 2) : std::string::npos;
      bool before = previous != std::string::npos && text.compare(at - 2, 2, "*/") == 0 && text.compare(previous, 6, "/*kpp:") == 0 &&
                    text.compare(previous, 9, "/*kpp:if ") != 0 && text.compare(previous, 12, "/*kpp:endif ") != 0;
      size_t close = text.find("*/", idStart);
      bool after = close != std::string::npos && text.compare(close + 2, 6, "/*kpp:") == 0 && text.compare(close + 2, 9, "/*kpp:if ") != 0 &&
                   text.compare(close + 2, 12, "/*kpp:endif ") != 0;
      if (before || after)
        shared.insert(text.substr(idStart, idEnd - idStart));
    }
  // The bodies, by id, with the indentation of their definition's first line.
  std::map<std::string, std::pair<std::string, std::string>> bodies;
  std::map<std::string, std::pair<size_t, size_t>> definitionRanges;
  // The `//` lines right above a definition that starts its line (no blank line between): its comment, which goes with
  // the body, above the declaration. (Of several definitions on one line, a macro's, the first one's.)
  auto commentAbove = [&](size_t at, size_t& from)
  {
    size_t lineStart = text.rfind('\n', at);
    lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
    from = lineStart;
    std::vector<std::string> lines;
    if (text.find_first_not_of(" \t", lineStart) < at)
      return lines;
    while (from > 0)
    {
      size_t prevEnd = from - 1, prevStart = text.rfind('\n', prevEnd == 0 ? 0 : prevEnd - 1);
      prevStart = prevStart == std::string::npos || prevEnd == 0 ? 0 : prevStart + 1;
      std::string line = text.substr(prevStart, prevEnd - prevStart);
      size_t first = line.find_first_not_of(" \t");
      if (first == std::string::npos || line.compare(first, 2, "//") != 0)
        break;
      lines.insert(lines.begin(), line.substr(first));
      from = prevStart;
    }
    return lines;
  };
  std::map<std::string, std::vector<std::string>> comments;
  std::map<std::string, size_t> commentStarts;
  // (a definition or declaration inside an #if group, `/*kpp:if FILE:N*/` to its `/*kpp:endif*/` in a
  // conversion the configurations merge, stays: the other configuration may have neither, and the
  // merge aligns the two texts outside the groups)
  std::vector<std::pair<size_t, int>> groupMarks;
  for (size_t at = text.find("/*kpp:"); at != std::string::npos; at = text.find("/*kpp:", at + 1))
    if (text.compare(at, 9, "/*kpp:if ") == 0)
      groupMarks.push_back({at, 1});
    else if (text.compare(at, 12, "/*kpp:endif ") == 0)
      groupMarks.push_back({at, -1});
  auto inGroup = [&](size_t at)
  {
    int depth = 0;
    for (const auto& [mark, step] : groupMarks)
      if (mark < at)
        depth += step;
    return depth > 0;
  };
  for (size_t at = text.find("/*kpp:def:"); at != std::string::npos; at = text.find("/*kpp:def:", at + 1))
  {
    size_t idEnd = text.find("{*/", at);
    if (idEnd == std::string::npos)
      break;
    std::string id = text.substr(at + 10, idEnd - at - 10);
    std::string bodyMark = "/*kpp:body:" + id + "*/", endMark = "/*}kpp:def:" + id + "*/";
    size_t body = text.find(bodyMark, idEnd), end = text.find(endMark, idEnd);
    if (body == std::string::npos || end == std::string::npos || body > end || inGroup(at) || shared.count(id))
      continue;
    // (one definition between the marks: a declarator without `{` or `;`, and a body whose braces
    // close only at its end; a macro's use making several definitions shares one range of text)
    std::string_view declarator(text.data() + idEnd + 3, body - idEnd - 3);
    if (declarator.find_first_of("{;") != std::string_view::npos)
      continue;
    int depth = 0;
    bool closedEarly = false, opened = false;
    for (size_t k = body + bodyMark.size(); k < end; ++k)
      if (text[k] == '{')
      {
        ++depth;
        opened = true;
      }
      else if (text[k] == '}' && --depth == 0 && text.find_first_not_of(" \t\r\n", k + 1) < end)
        closedEarly = true;
    if (!opened || depth != 0 || closedEarly)
      continue;
    // (the definition's indentation: its mark stands before that, at the line's start, markInlineBody's declStart)
    size_t indentEnd = idEnd + 3;
    while (indentEnd < text.size() && (text[indentEnd] == ' ' || text[indentEnd] == '	'))
      ++indentEnd;
    bodies[id] = {text.substr(body + bodyMark.size(), end - body - bodyMark.size()), lineIndent(at) + text.substr(idEnd + 3, indentEnd - idEnd - 3)};
    definitionRanges[id] = {at, end + endMark.size()};
    size_t commentFrom = 0;
    comments[id] = commentAbove(at, commentFrom);
    commentStarts[id] = commentFrom;
  }
  // The declarations that take them.
  std::set<std::string> moved;
  std::string out;
  out.reserve(text.size());
  size_t from = 0;
  // Where each run copied from the text stands in out, for a place of the text before what was last copied.
  std::vector<std::pair<size_t, size_t>> copies;
  std::map<size_t, size_t> written; // the comments written above a line, by its start
  for (size_t at = text.find("/*kpp:inline:"); at != std::string::npos; at = text.find("/*kpp:inline:", at + 1))
  {
    size_t idEnd = text.find("*/", at);
    std::string id = text.substr(at + 13, idEnd - at - 13);
    copies.push_back({from, out.size()});
    out.append(text, from, at - from);
    from = idEnd + 2;
    auto body = bodies.find(id);
    if (body == bodies.end() || from >= text.size() || text[from] != ';' || inGroup(at))
      continue; // (the `;` stays)
    ++from; // (the `;` goes: the body follows the declarator)
    // The declaration's first line, whose indentation the body takes and above which its comment goes: the
    // mark is on the line of its `;`, which for a declaration over several lines is a continuation line
    // (`int padded(int left,` / `             int right = 1) const;`). Each `(` left open before a line's start
    // takes the search to its own line, up to a `;` of an earlier line (a `)` of a comment opens nothing).
    size_t lineStart = text.rfind('\n', at);
    lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
    const size_t ownLine = lineStart;
    for (size_t k = at, open = 0; k > 0;)
    {
      --k;
      if (text[k] == ';' && k < ownLine)
      {
        lineStart = ownLine;
        break;
      }
      if (text[k] == ')')
        ++open;
      else if (text[k] == '(' && open > 0)
        --open;
      else if (text[k] == '\n' && open == 0)
        break;
      if (open > 0 && k < lineStart)
      {
        size_t previous = k == 0 ? std::string::npos : text.rfind('\n', k - 1);
        lineStart = previous == std::string::npos ? 0 : previous + 1;
      }
    }
    std::string indent = lineIndent(lineStart);
    if (const std::vector<std::string>& comment = comments[id]; !comment.empty())
    {
      // (above the declaration's first line, after the comment it may have of its own)
      std::string lines;
      for (const std::string& line : comment)
        lines += indent + line + "\n";
      // (in the run that has the line's start: declarations before this one on its line, a macro's, may have taken their
      // bodies already, so the start's place is not at - lineStart before out's end. Until 2026-12-21 it was taken for that,
      // and the comment split a word of them, `publ// Feature range` in Unreal's NFORDenoise shaders)
      auto run = std::upper_bound(copies.begin(), copies.end(), lineStart, [](size_t place, const auto& copy) { return place < copy.first; });
      size_t& before = written[lineStart];
      out.insert((run - 1)->second + (lineStart - (run - 1)->first) + before, lines);
      before += lines.size();
      for (; run != copies.end(); ++run)
        run->second += lines.size();
    }
    const std::string& defIndent = body->second.second;
    std::string moving;
    const std::string& b = body->second.first;
    for (size_t i = 0; i < b.size(); ++i)
    {
      moving += b[i];
      if (b[i] == '\n')
      {
        size_t skip = 0;
        while (skip < defIndent.size() && i + 1 + skip < b.size() && b[i + 1 + skip] == defIndent[skip])
          ++skip;
        i += skip;
        if (i + 1 < b.size() && b[i + 1] != '\n' && b[i + 1] != '\r')
          moving += indent;
      }
    }
    out += moving;
    moved.insert(id);
  }
  out.append(text, from, std::string::npos);
  text = std::move(out);
  // The declarations' parameters markInlineBody marked: the definition's names where its body moved,
  // their own where it stayed.
  for (size_t at = text.find("/*kpp:p:"); at != std::string::npos; at = text.find("/*kpp:p:", at))
  {
    size_t idEnd = text.find(':', at + 8), newEnd = text.find("*/", idEnd), close = text.find("/*kpp:p*/", newEnd);
    if (idEnd == std::string::npos || newEnd == std::string::npos || close == std::string::npos)
      break;
    std::string id = text.substr(at + 8, idEnd - at - 8);
    bool movedHere = moved.count(id) != 0;
    std::string written = movedHere ? text.substr(idEnd + 1, newEnd - idEnd - 1) : text.substr(newEnd + 2, close - newEnd - 2);
    if (movedHere)
      counts.add(written.empty() ? "parameters left unnamed as the definition leaves them, its body moved into the class"
                                 : "parameters named as the definition names them, its body moved into the class");
    text.replace(at, close + 9 - at, written);
    at += written.size();
  }
  // The default arguments the moved definitions give (markInlineDefaults: `/*kpp:dv:ID:I*/TEXT/*kpp:dv*/`), written at
  // their declarations' parameters (markInlineBody: `/*kpp:dp:ID:I*/`); a definition that stays keeps its own.
  std::map<std::string, std::string> givenDefaults;
  for (size_t at = text.find("/*kpp:dv:"); at != std::string::npos; at = text.find("/*kpp:dv:", at + 1))
  {
    size_t keyEnd = text.find("*/", at), close = keyEnd == std::string::npos ? keyEnd : text.find("/*kpp:dv*/", keyEnd);
    if (close == std::string::npos)
      break;
    std::string key = text.substr(at + 9, keyEnd - at - 9);
    std::string value = text.substr(keyEnd + 2, close - keyEnd - 2);
    size_t first = value.find_first_not_of(" \t\r\n"), last = value.find_last_not_of(" \t\r\n");
    if (moved.count(key.substr(0, key.find(':'))) && first != std::string::npos && value.find("/*kpp:") == std::string::npos)
      givenDefaults[key] = value.substr(first, last + 1 - first);
  }
  for (size_t at = text.find("/*kpp:dp:"); at != std::string::npos; at = text.find("/*kpp:dp:", at))
  {
    size_t end = text.find("*/", at);
    if (end == std::string::npos)
      break;
    auto given = givenDefaults.find(text.substr(at + 9, end - at - 9));
    std::string written = given != givenDefaults.end() ? " = " + given->second : std::string();
    if (given != givenDefaults.end())
      counts.add("default arguments that definitions outside their classes give written at the declarations, the bodies moved");
    text.replace(at, end + 2 - at, written);
    at += written.size();
  }
  // The moved definitions go (with the line they stood on and one blank line before them); the
  // others keep their text, the marks gone.
  for (const std::string& id : moved)
  {
    std::string start = "/*kpp:def:" + id + "{*/", endMark = "/*}kpp:def:" + id + "*/";
    size_t at = text.find(start), end = text.find(endMark);
    if (at == std::string::npos || end == std::string::npos)
      continue;
    end += endMark.size();
    size_t lineStart = text.rfind('\n', at);
    lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
    if (text.find_first_not_of(" \t", lineStart) == at)
    {
      at = lineStart;
      size_t commentFrom = at;
      if (!commentAbove(at, commentFrom).empty())
        at = commentFrom;
    }
    if (end < text.size() && text[end] == '\n')
      ++end;
    if (at >= 2 && text[at - 1] == '\n' && text[at - 2] == '\n' && (end >= text.size() || text[end] == '\n'))
      --at;
    text.erase(at, end - at);
    counts.add("member function bodies moved into their classes");
  }
  for (const char* mark : {"/*kpp:def:", "/*kpp:body:", "/*}kpp:def:", "/*kpp:dv:", "/*kpp:dv*/"})
    for (size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at))
      text.erase(at, text.find("*/", at) + 2 - at);
  return text;
}

// The member functions whose bodies go inside their classes (kovarex, 2026-11-04: "convert the
// hpp+cpp contents in a way, that functions are inlined always"): a member declared in a class and
// defined outside it, in the same output file (X.hpp's class, X.cpp's `void X::f() { ... }`), whose
// definition's body the conversion writes at the declaration instead. Both get one id: the
// declaration's `;` is marked `/*kpp:inline:ID*/`, the definition `/*kpp:def:ID{*/`, its body's start
// `/*kpp:body:ID*/` and its end `/*}kpp:def:ID*/` (resolveInlineBodies). Out-of-class definitions stay
// where moving is not plain: a template (the class's or the member's), a specialization, a
// definition in another file, parameters named otherwise than the declaration names them.
// (InlineBodies: at the file's start)

// A parameter type as written, for comparing a declaration's with its definition's (the resolver's
// match of the two is not taken alone: two overloads whose types are aliases it cannot tell apart,
// LogisticSupply's sumCounts of ItemWithQualityCountsDouble& and of ItemWithQualityCountsBig&).
static bool isTypeNode(const Node* n)
{
  switch (n->kind)
  {
    case NodeKind::NamedType: case NodeKind::BuiltinType: case NodeKind::PointerType: case NodeKind::LRefType:
    case NodeKind::RRefType: case NodeKind::ConstType: case NodeKind::ArrayType: case NodeKind::FunctionType:
    case NodeKind::DecltypeType: case NodeKind::AutoType: case NodeKind::MemberPointerType: case NodeKind::PackType:
      return true;
    default: return false;
  }
}

static std::string writtenType(const Type* t, const SymbolTable& symbols)
{
  if (!t)
    return "?";
  switch (t->kind)
  {
    case NodeKind::NamedType:
    {
      auto* n = static_cast<const NamedType*>(t);
      std::string out = n->name.global ? "::" : "";
      for (const NamePart& part : n->name.parts)
      {
        out += (part.symbol == UINT32_MAX ? std::string("?") : std::string(symbols.name(part.symbol))) + "::";
        if (part.hasTemplateArgs)
        {
          out += "<";
          for (Node* a : part.templateArgs)
            out += (a && isTypeNode(a) ? writtenType(static_cast<const Type*>(a), symbols) : std::string("expr")) + ",";
          out += ">";
        }
      }
      return out;
    }
    case NodeKind::BuiltinType:
    {
      auto* b = static_cast<const BuiltinType*>(t);
      return "builtin" + std::to_string(uint32_t(b->keyword)) + "/" + std::to_string(b->longCount) + (b->isUnsigned ? "u" : "") + (b->isSigned ? "s" : "");
    }
    case NodeKind::PointerType: return writtenType(static_cast<const PointerType*>(t)->pointee, symbols) + "*";
    case NodeKind::LRefType: return writtenType(static_cast<const LRefType*>(t)->referenced, symbols) + "&";
    case NodeKind::RRefType: return writtenType(static_cast<const RRefType*>(t)->referenced, symbols) + "&&";
    case NodeKind::ConstType: return "const " + writtenType(static_cast<const ConstType*>(t)->inner, symbols);
    case NodeKind::ArrayType: return writtenType(static_cast<const ArrayType*>(t)->element, symbols) + "[]";
    default: return "kind" + std::to_string(int(t->kind));
  }
}

// The parameters of a function as written, what tells it from its overloads: a parameter's own const and an array's bound do not
// ([dcl.fct] 5).
static std::string writtenParameters(const FunctionDecl* f, const SymbolTable& symbols)
{
  std::string out = std::to_string(f->templateParams.size()) + ":";
  for (const Decl* p : f->params)
  {
    const Type* t = static_cast<const ParamDecl*>(p)->type;
    while (t && t->kind == NodeKind::ConstType)
      t = static_cast<const ConstType*>(t)->inner;
    out += (t && t->kind == NodeKind::ArrayType ? writtenType(static_cast<const ArrayType*>(t)->element, symbols) + "*" : writtenType(t, symbols)) + ",";
  }
  return out + (f->flags & DF_Variadic ? "..." : "");
}

// C++: a constant a source file declares at a namespace's scope with no `static` and no `extern`, `const int DECIMALS
// = 7;`, has internal linkage ([basic.link] 3): another file's of the name in that namespace is another one, and a
// third file's use of the name never finds it. In kpp it would be the program's, two of them one name declared twice, and one
// found in place of a name of a namespace further out. Written private (FileConverter::ownConstants) where a file that
// this one does not include spells its name; another is the program's, which nothing else names. (OpenColorIO's
// `namespace DefaultValues { const int FLOAT_DECIMALS = 7; }` of 10 files.) One the program declares `extern`
// anywhere has external linkage where that declaration is read, also where a macro declares it: declaredExtern, the names
// that uses of function-like macros at a namespace's scope declare (cppNamespaceMacroDeclarations; until 2026-12-23
// Blender's RNA_enum_types.hh, `#define DEF_ENUM(id) extern const EnumPropertyItem id[];` with 218 uses, left the tables
// private in their files, and the program had no definition of them at the link), and externMacros, the object-like macros
// whose text says `extern`.
static std::set<const Decl*> collectOwnConstants(const std::vector<ConvertInput>& inputs, const std::vector<std::vector<size_t>>& includedInputs,
                                                 const SymbolTable& symbols, const std::set<std::string, std::less<>>& externMacros,
                                                 std::set<std::string, std::less<>> declaredExtern)
{
  std::set<const Decl*> out;
  auto internalConstant = [](const VariableDecl* v)
  {
    if (v->flags & (DF_Static | DF_Extern | DF_ExternC | DF_Inline | DF_Typedef | DF_Specialization))
      return false;
    if (v->name.parts.size() != 1 || v->name.last().symbol == UINT32_MAX || v->name.last().hasTemplateArgs || !v->templateParams.empty())
      return false;
    const Type* t = v->type;
    while (t && t->kind == NodeKind::ArrayType)
      t = static_cast<const ArrayType*>(t)->element;
    if (t && t->kind == NodeKind::ConstType && static_cast<const ConstType*>(t)->isVolatile)
      return false;
    return (v->flags & DF_Constexpr) || (t && t->kind == NodeKind::ConstType && static_cast<const ConstType*>(t)->isConst);
  };
  // (`API_DATA const int LIMIT;` with `#define API_DATA extern`, by the tokens: the parse skips the macro's name, and all of the
  // declaration behind another macro's use without a semicolon)
  for (const ConvertInput& in : inputs)
    if (in.tokens && !externMacros.empty())
      for (size_t i = 0; i < in.tokens->size(); ++i)
      {
        auto name = [&]
        {
          const Token& t = (*in.tokens)[i];
          return t.getKind() == TokenKind::Identifier ? in.text.substr(t.offset, t.length) : std::string_view();
        };
        if (!externMacros.count(name()))
          continue;
        auto ends = [](const Token& t) { return t.is(P::Semi) || t.is(P::Assign) || t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace) || t.is(P::RBrace); };
        std::string_view declared;
        while (++i < in.tokens->size() && !ends((*in.tokens)[i]))
          if (std::string_view n = name(); !n.empty())
            declared = n;
        declaredExtern.insert(std::string(declared));
      }
  std::map<std::string, std::vector<std::pair<const Decl*, size_t>>, std::less<>> constants; // a name -> its declarations and their files
  auto collect = [&](auto& self, Span<Decl*> decls, size_t k, bool source) -> void
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        self(self, n->decls, k, source && (n->name != UINT32_MAX || !n->nested.empty()) && !n->isInline); // (an unnamed one's: private already)
      }
      else if (auto* v = static_cast<VariableDecl*>(d); d->kind == NodeKind::VariableDecl && !v->name.empty() && v->name.last().symbol != UINT32_MAX)
      {
        if (v->flags & DF_Extern)
          declaredExtern.insert(std::string(symbols.name(v->name.last().symbol)));
        else if (source && internalConstant(v))
          constants[std::string(symbols.name(v->name.last().symbol))].push_back({d, k});
      }
  };
  std::set<size_t> includedSomewhere; // (a source file another one includes shares its names with it)
  for (const std::vector<size_t>& included : includedInputs)
    includedSomewhere.insert(included.begin(), included.end());
  for (size_t k = 0; k < inputs.size(); ++k)
    if (!inputs[k].c && inputs[k].parsed && !inputs[k].parsed->isImported)
    {
      std::string ext = inputs[k].path.extension().string();
      collect(collect, inputs[k].parsed->decls, k, (ext == ".cpp" || ext == ".cc" || ext == ".cxx") && !includedSomewhere.count(k));
    }
  std::map<std::string, std::set<size_t>, std::less<>> spelledBy;
  if (!constants.empty())
    for (size_t k = 0; k < inputs.size(); ++k)
      if (inputs[k].tokens)
        for (const Token& t : *inputs[k].tokens)
          if (t.getKind() == TokenKind::Identifier)
            if (auto o = constants.find(inputs[k].text.substr(t.offset, t.length)); o != constants.end())
              spelledBy[o->first].insert(k);
  std::map<size_t, std::set<size_t>> reads; // a source file -> the files it includes, directly or not
  for (const auto& [name, declared] : constants)
  {
    if (declaredExtern.count(name) || spelledBy[name].size() < 2)
      continue;
    for (const auto& [d, k] : declared)
    {
      auto [included, added] = reads.try_emplace(k);
      if (added)
      {
        std::vector<size_t> next{k};
        while (!next.empty())
        {
          size_t at = next.back();
          next.pop_back();
          for (size_t inc : includedInputs[at])
            if (inc != k && included->second.insert(inc).second)
              next.push_back(inc);
        }
      }
      for (size_t other : spelledBy[name])
        if (other != k && !included->second.count(other))
        {
          out.insert(d);
          break;
        }
    }
  }
  return out;
}

// The functions that a C++ source file defines at a namespace's scope (a named one's, the global one's) and that no other
// file declares: in C++ only the file's own code finds such a function ([basic.lookup.unqual]: a name's declarations in the
// translation unit), though it has external linkage, where in kpp every file's does. It hid the function of its name that a
// bare call in another file finds in a namespace farther out, or was one of the overloads of such a call, silently: Unreal's
// QuantizedVectorSerialization.cpp defines `uint32 GetBitsNeeded(int32 Value)` in UE::Net::Private, whose calls of
// BitTwiddling.h's UE::Net::GetBitsNeeded templates, IntNetSerializerBase.h's, took it. So it is written private
// (FileConverter::ownFunctions), its file's own as in C++ (design.md 15), where a file that its own does not include spells
// its name; another's, which nothing else names, is written as it is. The functions of a name in a namespace are the
// file's own together, and they are not where anything but the file's code may find one:
// - A file that declares the name there otherwise: a header (with other parameters too: the types as written do not tell
//   an overload from the declaration of the function itself for certain), a source file that defines none of those
//   parameters (its declaration is of another file's), a file with a declaration of another kind (a variable of a function
//   type's alias declares the function), a function's block or a class's `friend`; a macro whose expansion may: one whose
//   text has the name where a function's declaration does, and a use outside a function's body that is given it; and code
//   that the conversion skips and C++ may read, a declaration in an #if group (Blender's GPU_matrix.hh, whose includers
//   define the group's USE_GPU_PY_MATRIX_API; mantaflow's registry.h, `#ifdef PyMODINIT_FUNC`, a macro of Python's headers).
// - A file its own includes that names it, or a macro there: a header's template finds it by an argument of a class that
//   the source file declares, `describe(value)`, where the source file instantiates it.
// - C++'s own constructs and the library's algorithms, which find it by an argument and spell no name: `swap`, the `begin`
//   and `end` of a range-based for, the `get` of structured bindings. And a program's entry point is no file's own.
// - An inline function or a template that two source files define alike, one function in C++, where it has a static
//   variable, which the two would each have.
// - One defined out of its namespace's block, `int lib::pick(int value) {}`, that its file declares in no block of it: C++
//   has it declared before ([namespace.memdef] 2), so what declares it is where the conversion does not see it.
// - A file that spells the name and that the parse has errors in, or C: what it declares, and in which namespace, the
//   conversion does not know.
static std::set<const Decl*> collectOwnFunctions(const std::vector<ConvertInput>& inputs, const std::vector<std::vector<size_t>>& includedInputs,
                                                 const std::map<std::string, std::vector<const FunctionDecl*>>& namespaceFunctionDecls,
                                                 const std::set<const Decl*>& outOfTheirBlocks,
                                                 const std::unordered_map<std::string, std::vector<uint32_t>>& namespaceNameFiles,
                                                 const std::unordered_map<std::string, std::vector<uint32_t>>& globalFunctionFiles,
                                                 const ScopeNames& scopeNames, const SymbolTable& symbols)
{
  static const std::set<std::string_view> foundUnspelled = {"swap", "begin", "end", "get", "main", "wmain", "WinMain", "wWinMain", "DllMain"};
  std::vector<char> included(inputs.size()), source(inputs.size()), unread(inputs.size());
  for (const std::vector<size_t>& files : includedInputs)
    for (size_t k : files)
      included[k] = 1;
  std::unordered_map<const ParsedFile*, uint32_t> inputOf;
  for (size_t k = 0; k < inputs.size(); ++k)
  {
    const ConvertInput& in = inputs[k];
    unread[k] = in.c || !in.parsed || !in.parsed->diagnostics.empty();
    if (in.c || !in.parsed || in.parsed->isImported)
      continue;
    std::string ext = in.path.extension().string();
    inputOf[in.parsed] = uint32_t(k);
    // (a source file that another file includes is a part of that one's translation unit)
    source[k] = (ext == ".cpp" || ext == ".cc" || ext == ".cxx") && !included[k] && !unread[k];
  }
  auto nameOf = [&](const NamespaceDecl* n)
  { return !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name)); };
  // (a static function, or an unnamed namespace's: its file's own already)
  auto internal = [&](const FunctionDecl* f)
  {
    bool own = (f->flags & DF_Static) != 0;
    for (const Decl* p = f->parent; p && !own; p = p->parent)
      own = p->kind == NodeKind::NamespaceDecl && nameOf(static_cast<const NamespaceDecl*>(p)).empty();
    return own;
  };
  auto parametersOf = [&](const FunctionDecl* f) { return writtenParameters(f, symbols); };
  struct Candidate
  {
    const std::string* qualified = nullptr;
    uint32_t file = 0;
    std::vector<const FunctionDecl*> definitions;
    std::vector<uint32_t> spelledInHeaders; // (the files its own includes that spell the name)
  };
  struct Name
  {
    std::vector<Candidate> candidates;
    std::vector<uint32_t> spelledIn;                       // (the files that spell it)
    std::set<std::pair<uint32_t, std::string>> named;      // (a file and the name, qualified as an expression of it writes it)
    std::set<std::pair<uint32_t, std::string>> declared;   // (a file and the function that a block or a friend of it declares)
    std::set<uint32_t> unread;                             // (the files where a macro or skipped code may declare it)
  };
  std::unordered_map<uint32_t, Name> names; // (by the last name's symbol)
  for (const auto& [qualified, declarations] : namespaceFunctionDecls)
  {
    const uint32_t symbol = declarations.front()->name.last().symbol;
    const bool atGlobalScope = qualified.find("::") == std::string::npos;
    // (the library's: an overload in namespace std, and a definition of C's own function, whose declaration is a system header's)
    if (foundUnspelled.count(symbols.name(symbol)) || qualified.compare(0, 5, "std::") == 0 || (atGlobalScope && cStandardLibraryName(qualified)))
      continue;
    std::map<uint32_t, std::vector<const FunctionDecl*>> definitions;     // (by their file)
    std::map<std::string, std::vector<const FunctionDecl*>> alike;        // (by their parameters)
    std::set<std::pair<uint32_t, std::string>> defined, declared, inBlocks, outOfBlocks;
    std::set<uint32_t> files, templates, specialized;
    bool own = true;
    for (const FunctionDecl* f : declarations)
    {
      auto in = inputOf.find(f->file);
      if (in == inputOf.end() || !source[in->second])
      {
        own = false;
        break;
      }
      const uint32_t file = in->second;
      files.insert(file);
      (outOfTheirBlocks.count(f) ? outOfBlocks : inBlocks).insert({file, parametersOf(f)});
      if (internal(f))
        continue;
      if (f->name.parts.size() != 1 || !f->returnType || (f->flags & (DF_ExternC | DF_Constructor | DF_Destructor | DF_Conversion)))
      {
        own = false;
        break;
      }
      if ((f->flags & DF_Specialization) || f->name.last().hasTemplateArgs)
        specialized.insert(file); // (its template's, private with it)
      else if (!f->body)
        declared.insert({file, parametersOf(f)});
      else
      {
        defined.insert({file, parametersOf(f)});
        definitions[file].push_back(f);
        alike[parametersOf(f)].push_back(f);
        if (!f->templateParams.empty())
          templates.insert(file);
      }
    }
    own = own && !definitions.empty() && std::includes(defined.begin(), defined.end(), declared.begin(), declared.end()) &&
          std::includes(inBlocks.begin(), inBlocks.end(), outOfBlocks.begin(), outOfBlocks.end()) &&
          std::includes(templates.begin(), templates.end(), specialized.begin(), specialized.end());
    for (auto a = alike.begin(); own && a != alike.end(); ++a)
      for (size_t k = 0; own && a->second.size() > 1 && k < a->second.size(); ++k)
        forEachNode(a->second[k]->body, [&](Node* n) { own = own && !(n->kind == NodeKind::VariableDecl && (static_cast<Decl*>(n)->flags & DF_Static)); });
    if (own && atGlobalScope)
      if (auto global = scopeNames.find("(global)"); global != scopeNames.end())
        own = !global->second.count(qualified);
    const auto& declaringFiles = atGlobalScope ? globalFunctionFiles : namespaceNameFiles;
    if (auto declaring = declaringFiles.find(qualified); own && declaring != declaringFiles.end())
      own = std::all_of(declaring->second.begin(), declaring->second.end(), [&](uint32_t file) { return files.count(file) != 0; });
    if (own)
      for (auto& [file, functions] : definitions)
        names[symbol].candidates.push_back({&qualified, file, std::move(functions), {}});
  }
  std::set<const Decl*> out;
  if (names.empty())
    return out;
  std::unordered_map<std::string_view, uint32_t> symbolOf;
  std::unordered_set<std::string_view> functionMacros; // (the names of the program's function-like macros)
  // (whether text's name [at, next) stands where a function's declaration has it: after a type, before its parameters)
  auto asDeclared = [](std::string_view text, size_t at, size_t next)
  {
    auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\\' || c == '\r' || c == '\n'; };
    while (next < text.size() && blank(text[next]))
      ++next;
    while (at > 0 && blank(text[at - 1]))
      --at;
    if (at == 0 || next == text.size() || text[next] != '(')
      return false;
    size_t word = at;
    while (word > 0 && isIdentChar(text[word - 1]))
      --word;
    static const std::set<std::string_view> notTypes = {"define", "return", "else", "do", "throw", "case", "goto", "not", "and", "or", "new", "delete", "co_return", "co_await", "co_yield"};
    if (word < at)
      return !notTypes.count(text.substr(word, at - word)) && !isdigit((unsigned char)text[word]);
    const std::string_view before = text.substr(at < 2 ? 0 : at - 2, at < 2 ? at : 2);
    return (before.back() == '*' || before.back() == '&' || before.back() == '>') && before != "&&" && before != "->";
  };
  // (whether the parameters that open after text's offset next end a declaration: `)` and `;`, with words such as const between)
  auto declarationEnds = [](std::string_view text, size_t next)
  {
    size_t depth = 0;
    for (next = std::min(text.find('(', next), text.size()); next < text.size(); ++next)
      if (text[next] == '(')
        ++depth;
      else if (text[next] == ')' && --depth == 0)
        break;
    next = next < text.size() ? next + 1 : next;
    while (next < text.size() && (isIdentChar(text[next]) || isspace((unsigned char)text[next])))
      ++next;
    return next < text.size() && text[next] == ';';
  };
  std::vector<char> wanted(symbols.size());
  for (const auto& [symbol, name] : names)
  {
    symbolOf[symbols.name(symbol)] = symbol;
    wanted[symbol] = 1;
  }
  for (size_t k = 0; k < inputs.size(); ++k)
  {
    // (not kpp's own <config>, whose constants no C++ file names: `debug`, `platform`)
    if (!inputs[k].tokens || (inputs[k].parsed && inputs[k].parsed->isImported) || inputs[k].path.string().rfind("<", 0) == 0)
      continue;
    auto spells = [&](uint32_t symbol) -> Name&
    {
      Name& name = names.find(symbol)->second;
      if (name.spelledIn.empty() || name.spelledIn.back() != k)
        name.spelledIn.push_back(uint32_t(k));
      return name;
    };
    const std::string_view text = inputs[k].text;
    size_t read = 0; // (the end of the token before)
    for (const Token& t : *inputs[k].tokens)
    {
      if (t.getKind() == TokenKind::Identifier && t.id < wanted.size() && wanted[t.id])
        spells(t.id);
      // (the text between two tokens: comments, and the code of the #if groups that the conversion skips)
      for (size_t at = read, end = std::min(size_t(t.offset), text.size()); at < end;)
      {
        if (text.compare(at, 2, "//") == 0 || text.compare(at, 2, "/*") == 0)
        {
          size_t close = text[at + 1] == '/' ? text.find('\n', at) : text.find("*/", at + 2);
          at = close == std::string_view::npos ? end : close + (text[at + 1] == '/' ? 1 : 2);
          continue;
        }
        size_t next = at;
        while (next < end && isIdentChar(text[next]))
          ++next;
        if (next > at)
          if (auto s = symbolOf.find(text.substr(at, next - at)); s != symbolOf.end() && asDeclared(text, at, next) && declarationEnds(text, next))
            names.find(s->second)->second.unread.insert(uint32_t(k));
        at = std::max(next, at + 1);
      }
      read = std::max(read, size_t(t.offset) + t.length);
    }
    // (its macros' lines, which are no tokens of the parse)
    for (size_t line = 0; line < text.size();)
    {
      size_t end = text.find('\n', line), first = text.find_first_not_of(" \t", line);
      end = end == std::string_view::npos ? text.size() : end;
      if (first < end && text[first] == '#')
      {
        while (end < text.size() && (text[end - 1] == '\\' || (text[end - 1] == '\r' && text[end - 2] == '\\')))
        {
          end = text.find('\n', end + 1);
          end = end == std::string_view::npos ? text.size() : end;
        }
        const std::string_view directive = text.substr(first, end - first);
        bool defined = false; // (the word before is `define`)
        for (size_t at = 0; at < directive.size();)
        {
          size_t next = at;
          while (next < directive.size() && isIdentChar(directive[next]))
            ++next;
          const std::string_view word = directive.substr(at, next - at);
          if (defined && !word.empty() && next < directive.size() && directive[next] == '(')
            functionMacros.insert(word);
          if (auto s = symbolOf.find(word); s != symbolOf.end())
          {
            Name& name = spells(s->second);
            name.named.insert({uint32_t(k), std::string(word)});
            if (asDeclared(directive, at, next))
              name.unread.insert(uint32_t(k));
          }
          defined = word.empty() ? defined : word == "define";
          at = std::max(next, at + 1);
        }
      }
      line = end + 1;
    }
  }
  // (each file's candidates that a file which it does not include spells the name of, with the ones it includes that do)
  std::map<uint32_t, std::vector<std::pair<Name*, Candidate*>>> byFile;
  for (auto& [symbol, name] : names)
    if (name.spelledIn.size() > 1 && std::none_of(name.spelledIn.begin(), name.spelledIn.end(), [&](uint32_t file) { return unread[file]; }))
      for (Candidate& c : name.candidates)
        byFile[c.file].push_back({&name, &c});
  std::vector<uint32_t> readFrom(inputs.size(), UINT32_MAX); // (the source file whose includes reached it last)
  std::vector<std::pair<Name*, Candidate*>> found;
  std::set<uint32_t> walked;
  std::fill(wanted.begin(), wanted.end(), 0);
  for (auto& [file, candidates] : byFile)
  {
    std::vector<size_t> reached{file};
    readFrom[file] = file;
    for (size_t at = 0; at < reached.size(); ++at)
      for (size_t next : includedInputs[reached[at]])
        if (readFrom[next] != file)
        {
          readFrom[next] = file;
          reached.push_back(next);
        }
    for (auto& [name, candidate] : candidates)
    {
      for (uint32_t spelling : name->spelledIn)
        if (spelling != file && readFrom[spelling] == file)
          candidate->spelledInHeaders.push_back(spelling);
      if (candidate->spelledInHeaders.size() + 1 == name->spelledIn.size())
        continue;
      found.push_back({name, candidate});
      walked.insert(name->spelledIn.begin(), name->spelledIn.end());
      wanted[candidate->definitions.front()->name.last().symbol] = 1;
    }
  }
  for (uint32_t k : walked)
  {
    const std::vector<Token>& tokens = *inputs[k].tokens;
    std::vector<std::pair<uint32_t, uint32_t>> bodies; // (the functions' of the file, by their tokens)
    forEachNode(inputs[k].parsed->decls, [&](Node* n)
    {
      if (auto* f = static_cast<FunctionDecl*>(n); n->kind == NodeKind::FunctionDecl && f->body && f->body->token < f->endToken)
        bodies.push_back({f->body->token, f->endToken});
      auto wantedName = [&](const QualifiedName& q) { return !q.empty() && q.last().special == 0 && q.last().symbol < wanted.size() && wanted[q.last().symbol]; };
      if (n->kind == NodeKind::NameExpr)
      {
        if (const QualifiedName& q = static_cast<NameExpr*>(n)->name; wantedName(q))
          names.find(q.last().symbol)->second.named.insert({k, nameText(q, symbols)});
        return;
      }
      auto declares = [&](const Decl* d)
      {
        if (!d || d->kind != NodeKind::FunctionDecl || !wantedName(static_cast<const FunctionDecl*>(d)->name))
          return;
        const QualifiedName& q = static_cast<const FunctionDecl*>(d)->name;
        std::string function = nameText(q, symbols);
        for (const Decl* p = d->parent; p; p = p->parent)
          if (p->kind == NodeKind::NamespaceDecl)
            if (std::string around = nameOf(static_cast<const NamespaceDecl*>(p)); !around.empty())
              function = around + "::" + function;
        names.find(q.last().symbol)->second.declared.insert({k, function});
      };
      if (n->kind == NodeKind::DeclStmt)
        for (const Decl* d : static_cast<DeclStmt*>(n)->decls)
          declares(d);
      else if (n->kind == NodeKind::FriendDecl)
        declares(static_cast<FriendDecl*>(n)->decl);
      else if (n->kind == NodeKind::FunctionDecl && (static_cast<Decl*>(n)->flags & DF_Friend))
        declares(static_cast<Decl*>(n));
    });
    // (what the use of a function-like macro outside a function's body is given a name of, `DECLARE_CHECK(run)`, its
    // expansion may declare)
    std::sort(bodies.begin(), bodies.end());
    std::vector<char> arguments; // (of each `(` open, whether it is in such a use)
    size_t body = 0;
    for (uint32_t t = 0; t < tokens.size(); ++t)
    {
      while (body < bodies.size() && bodies[body].second <= t)
        ++body;
      if (body < bodies.size() && bodies[body].first <= t)
        t = bodies[body].second - 1;
      else if (tokens[t].is(P::LParen))
        arguments.push_back((!arguments.empty() && arguments.back()) ||
                            (t > 0 && tokens[t - 1].getKind() == TokenKind::Identifier && functionMacros.count(symbols.name(tokens[t - 1].id))));
      else if (tokens[t].is(P::RParen) && !arguments.empty())
        arguments.pop_back();
      else if (!arguments.empty() && arguments.back() && tokens[t].getKind() == TokenKind::Identifier && tokens[t].id < wanted.size() && wanted[tokens[t].id])
        names.find(tokens[t].id)->second.unread.insert(k);
    }
  }
  for (const auto& [name, candidate] : found)
  {
    // (a name written qualified in part names the function where the function's own ends with it)
    auto isIt = [&](const std::string& written)
    { return ("::" + *candidate->qualified).ends_with(written.compare(0, 2, "::") == 0 ? written : "::" + written); };
    bool own = std::all_of(name->unread.begin(), name->unread.end(), [&](uint32_t file) { return file == candidate->file; }) &&
               std::none_of(name->declared.begin(), name->declared.end(), [&](const auto& d) { return d.first != candidate->file && isIt(d.second); }) &&
               std::none_of(name->named.begin(), name->named.end(), [&](const auto& use)
                 { return isIt(use.second) && std::binary_search(candidate->spelledInHeaders.begin(), candidate->spelledInHeaders.end(), use.first); });
    if (own)
      out.insert(candidate->definitions.begin(), candidate->definitions.end());
  }
  return out;
}

// The `static` functions of a C++ source file that a template of a header which it includes finds by an argument
// ([basic.lookup.argdep], [temp.dep.candidate]): `Keys<Shared>`, whose hash() calls `typeHash(key)`, takes the `static unsigned
// typeHash(const Shared&)` of the file that has it instantiated. In kpp the instance is the program's, made from the header's file,
// from which another file's private names are hidden (design.md 15): the call was an error, or took a function of the name that the
// header sees by a conversion, silently, until 2026-12-29. So such a function is the program's, its `static` gone
// (FileConverter::foundByArgument):
// - where a template of a file that its own includes, directly or not (but its own header, one file with it in kpp), calls the name
//   bare with as many arguments as it takes,
// - where one of its parameters' types names a class or an enumeration that is a member of the function's namespace, or of a class
//   there, a template's argument too (`Box<Shared>`): what an argument finds it by. Not a type that is the file's own as well: an
//   instance for it is the file's, and sees its private names;
// - and not where another file declares a function of the name there with the same parameters, or a type of the name, nor for a name
//   of the C library's, whose function the program's own would hide.
// (A function of an unnamed namespace is found by an argument of a class of that namespace alone, [basic.lookup.argdep] 4: private.)
static std::set<const Decl*> collectFoundByArgument(const std::vector<ConvertInput>& inputs, const std::vector<std::vector<size_t>>& includedInputs,
                                                    const std::map<std::string, std::vector<const FunctionDecl*>>& namespaceFunctionDecls,
                                                    const std::set<const Decl*>& ownTypes, const SymbolTable& symbols)
{
  auto unnamed = [](const Decl* d)
  { return d->kind == NodeKind::NamespaceDecl && static_cast<const NamespaceDecl*>(d)->name == UINT32_MAX && static_cast<const NamespaceDecl*>(d)->nested.empty(); };
  auto inUnnamed = [&](const Decl* d)
  {
    while (d && !unnamed(d))
      d = d->parent;
    return d != nullptr;
  };
  // (the named namespaces around d, "lib::", an unnamed one's members being its namespace's)
  auto spaceOf = [&](const Decl* d)
  {
    std::string out;
    for (d = d->parent; d; d = d->parent)
      if (auto* n = static_cast<const NamespaceDecl*>(d); d->kind == NodeKind::NamespaceDecl && !unnamed(d))
        out = (n->nested.empty() ? std::string(symbols.name(n->name)) : nameText(n->nested, symbols)) + "::" + out;
    return out;
  };
  auto isCpp = [&](size_t k) { return !inputs[k].c && inputs[k].parsed && !inputs[k].parsed->isImported && inputs[k].tokens; };
  std::unordered_map<const ParsedFile*, size_t> sources;
  for (size_t k = 0; k < inputs.size(); ++k)
    if (std::string ext = inputs[k].path.extension().string(); isCpp(k) && (ext == ".cpp" || ext == ".cc" || ext == ".cxx"))
      sources[inputs[k].parsed] = k;
  struct Candidate
  {
    const FunctionDecl* function;
    std::string space;
  };
  std::map<size_t, std::vector<Candidate>> candidates; // (by their source files)
  std::vector<char> wanted(symbols.size());
  for (const auto& [qualified, declarations] : namespaceFunctionDecls)
    if (qualified.find("::") != std::string::npos || !cStandardLibraryName(qualified))
      for (const FunctionDecl* f : declarations)
      {
        auto in = sources.find(f->file);
        if (in == sources.end() || !f->body || f->params.empty() || f->name.parts.size() != 1 || f->name.last().hasTemplateArgs ||
            (f->flags & (DF_Specialization | DF_ExternC)) || !(f->flags & DF_Static) || inUnnamed(f))
          continue;
        const std::string parameters = writtenParameters(f, symbols);
        if (std::any_of(declarations.begin(), declarations.end(), [&](const FunctionDecl* g) { return g->file != f->file && writtenParameters(g, symbols) == parameters; }))
          continue;
        candidates[in->second].push_back({f, qualified.substr(0, qualified.size() - symbols.name(f->name.last().symbol).size())});
        wanted[f->name.last().symbol] = 1;
      }
  std::set<const Decl*> out;
  if (candidates.empty())
    return out;
  // The calls of these names in the templates of each file, with the number of their arguments (SIZE_MAX: not known, an expansion's).
  std::vector<std::vector<std::pair<uint32_t, size_t>>> called(inputs.size());
  std::unordered_map<uint32_t, std::vector<const Decl*>> types; // (the classes, enumerations and aliases of the program, by name)
  for (size_t k = 0; k < inputs.size(); ++k)
  {
    if (!isCpp(k))
      continue;
    auto addTypes = [&](auto& self, Span<Decl*> decls) -> void
    {
      for (const Decl* d : decls)
        if (d->kind == NodeKind::NamespaceDecl)
          self(self, static_cast<const NamespaceDecl*>(d)->decls);
        else if (auto* c = static_cast<const ClassDecl*>(d); d->kind == NodeKind::ClassDecl)
        {
          if (!c->name.empty())
            types[c->name.last().symbol].push_back(c);
          self(self, c->members);
        }
        else if (auto* e = static_cast<const EnumDecl*>(d); d->kind == NodeKind::EnumDecl && !e->name.empty())
          types[e->name.last().symbol].push_back(e);
        else if (d->kind == NodeKind::UsingAliasDecl)
          types[static_cast<const UsingAliasDecl*>(d)->name].push_back(d);
        else if (auto* v = static_cast<const VariableDecl*>(d); d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef) && !v->name.empty())
          types[v->name.last().symbol].push_back(v);
    };
    addTypes(addTypes, inputs[k].parsed->decls);
    if (std::none_of(inputs[k].tokens->begin(), inputs[k].tokens->end(), [&](const Token& t) { return t.getKind() == TokenKind::Identifier && t.id < wanted.size() && wanted[t.id]; }))
      continue;
    auto addCalls = [&](auto& self, Span<Decl*> decls, bool inTemplate) -> void
    {
      for (Decl* d : decls)
        if (d->kind == NodeKind::NamespaceDecl)
          self(self, static_cast<NamespaceDecl*>(d)->decls, false);
        else if (inTemplate || !d->templateParams.empty())
          forEachNode(d, [&](Node* n)
          {
            auto* call = static_cast<CallExpr*>(n);
            if (n->kind != NodeKind::CallExpr || call->args.empty() || !call->callee || call->callee->kind != NodeKind::NameExpr)
              return;
            const QualifiedName& name = static_cast<NameExpr*>(call->callee)->name;
            if (name.alone() && name.last().special == 0 && name.last().symbol < wanted.size() && wanted[name.last().symbol])
              called[k].push_back({name.last().symbol, std::any_of(call->args.begin(), call->args.end(), [](Expr* a) { return expansionPattern(a) != a; }) ? SIZE_MAX : call->args.size()});
          });
        else if (d->kind == NodeKind::ClassDecl)
          self(self, static_cast<ClassDecl*>(d)->members, false);
    };
    addCalls(addCalls, inputs[k].parsed->decls, false);
  }
  // Whether the types of f's parameters, as its file writes them, name a type that is a member of space or of a class there, and none that is
  // the file's own. Each alias is read once: the paths through them do not end in a program with hundreds of aliases of one name, each of another
  // one's (`using Type = typename Next::Type;`).
  auto foundByParameters = [&](const FunctionDecl* f, const std::string& space)
  {
    std::vector<Node*> toRead;
    for (const Decl* p : f->params)
      toRead.push_back(static_cast<const ParamDecl*>(p)->type);
    std::unordered_set<const Decl*> aliases;
    bool found = false, own = false;
    while (!toRead.empty() && !own)
    {
      Node* type = toRead.back();
      toRead.pop_back();
      forEachNode(type, [&](Node* n)
      {
        auto named = n->kind == NodeKind::NamedType && !static_cast<NamedType*>(n)->name.empty() ? types.find(static_cast<NamedType*>(n)->name.last().symbol) : types.end();
        if (named == types.end())
          return;
        for (const Decl* d : named->second)
          if (d->kind == NodeKind::UsingAliasDecl || d->kind == NodeKind::VariableDecl)
          {
            if (aliases.insert(d).second)
              toRead.push_back(d->kind == NodeKind::UsingAliasDecl ? static_cast<const UsingAliasDecl*>(d)->type : static_cast<const VariableDecl*>(d)->type);
          }
          else if (inUnnamed(d) || ownTypes.count(d))
            own = own || d->file == f->file;
          else
            found = found || spaceOf(d) == space;
      });
    }
    return found && !own;
  };
  auto withoutExtension = [&](size_t k) { return std::filesystem::path(inputs[k].path).replace_extension().generic_string(); };
  std::vector<size_t> readFrom(inputs.size(), SIZE_MAX); // (the source file whose includes reached it last)
  for (const auto& [file, functions] : candidates)
  {
    std::vector<size_t> reached{file};
    readFrom[file] = file;
    std::vector<std::pair<uint32_t, size_t>> calls;
    for (size_t at = 0; at < reached.size(); ++at)
    {
      if (reached[at] != file && !called[reached[at]].empty() && withoutExtension(reached[at]) != withoutExtension(file))
        calls.insert(calls.end(), called[reached[at]].begin(), called[reached[at]].end());
      for (size_t next : includedInputs[reached[at]])
        if (readFrom[next] != file)
        {
          readFrom[next] = file;
          reached.push_back(next);
        }
    }
    for (const auto& [f, space] : functions)
    {
      const uint32_t symbol = f->name.last().symbol;
      const size_t least = size_t(std::count_if(f->params.begin(), f->params.end(), [](const Decl* p) { return !static_cast<const ParamDecl*>(p)->defaultValue && !static_cast<const ParamDecl*>(p)->isPack; }));
      const bool open = (f->flags & DF_Variadic) || std::any_of(f->params.begin(), f->params.end(), [](const Decl* p) { return static_cast<const ParamDecl*>(p)->isPack; });
      if (std::none_of(calls.begin(), calls.end(), [&](const auto& c) { return c.first == symbol && (c.second == SIZE_MAX || (c.second >= least && (open || c.second <= f->params.size()))); }))
        continue;
      if (auto named = types.find(symbol); named != types.end() && std::any_of(named->second.begin(), named->second.end(), [&](const Decl* d) { return d->file != f->file && spaceOf(d) == space; }))
        continue;
      if (foundByParameters(f, space))
        out.insert(f);
    }
  }
  return out;
}

// The names that a namespace declares and a namespace around it, or the global one, declares too, or has by a using-declaration:
// what a bare use of one finds may be another in kpp than in C++ (FileConverter::hiddenNameFinding).
static std::unordered_set<std::string> collectNamesDeclaredAround(const std::unordered_map<std::string, std::vector<uint32_t>>& namespaceNameFiles,
                                                                  const std::unordered_map<std::string, std::vector<uint32_t>>& globalFunctionFiles,
                                                                  const UsingDeclarationTargets& usingDeclarationTargets)
{
  std::unordered_set<std::string> out;
  for (const auto& [qualified, files] : namespaceNameFiles)
  {
    size_t cut = qualified.rfind("::");
    if (cut == std::string::npos || out.count(qualified.substr(cut + 2)))
      continue; // (a global one, "(global)Layer")
    const std::string name = qualified.substr(cut + 2);
    for (std::string scope = qualified.substr(0, cut + 2); !scope.empty();)
    {
      cut = scope.size() < 3 ? std::string::npos : scope.rfind("::", scope.size() - 3);
      scope = cut == std::string::npos ? std::string() : scope.substr(0, cut + 2);
      const std::string key = scope.empty() ? std::string("(global)") : scope;
      auto named = usingDeclarationTargets.find(key);
      if (namespaceNameFiles.count(key + name) || (scope.empty() && globalFunctionFiles.count(name)) ||
          (named != usingDeclarationTargets.end() && named->second.count(name)))
      {
        out.insert(name);
        break;
      }
    }
  }
  return out;
}

// Of those names, the ones that a source file declares in a namespace and the conversion writes private there, a `static` one, a
// constant or a type of its own: by the namespace's ScopeNames key and the name, those files.
static PrivateNames collectPrivateNames(const std::vector<ConvertInput>& inputs, const std::unordered_set<std::string>& names, const std::set<const Decl*>& ownTypes,
                                        const std::set<const Decl*>& ownConstants, const SymbolTable& symbols)
{
  PrivateNames out;
  std::set<std::pair<uint32_t, std::string>> shared; // (what a file declares otherwise too)
  auto collect = [&](auto& self, Span<Decl*> decls, const std::string& scope, uint32_t k, const Decl* around) -> void
  {
    for (Decl* d : decls)
    {
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        const std::string own = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        if (!own.empty())
          self(self, n->decls, namespaceKey(scope, own), k, n);
        continue;
      }
      if (scope.empty())
        continue;
      ScopeNames declared;
      collectScopeNames(Span<Decl*>{&d, 1}, scope, symbols, declared, nullptr, nullptr, around);
      const bool own = ownTypes.count(d) || ownConstants.count(d) || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Static));
      if (auto here = declared.find(scope); here != declared.end())
        for (const std::string& name : here->second)
        {
          if (!names.count(name))
            continue;
          if (own)
            out[scope + name].insert({k, inputs[k].parsed});
          else
            shared.insert({k, scope + name});
        }
    }
  };
  for (size_t k = 0; k < inputs.size(); ++k)
    if (const std::string ext = inputs[k].path.extension().string();
        !inputs[k].c && inputs[k].parsed && !inputs[k].parsed->isImported && (ext == ".cpp" || ext == ".cc" || ext == ".cxx"))
      collect(collect, inputs[k].parsed->decls, "", uint32_t(k), nullptr);
  for (const auto& [k, name] : shared)
    if (auto files = out.find(name); files != out.end())
    {
      files->second.erase(k);
      if (files->second.empty())
        out.erase(files);
    }
  return out;
}

// The source files' classes and enumerations that hide another file's declaration in the rest of the program: C++ finds a
// type of a source file in its translation unit only, kpp in every file of its namespace, before what a namespace around it
// or the global one declares under the name, and so an enumeration's enumerators, silently where the values differ.
// Blender's itasc_plugin.cc has `enum IK_SegmentAxis { IK_X = 0, ... };` in namespace blender, IK_solver.h the same at global
// scope, and until 2026-12-23 iksolver_plugin.cc, of that namespace too, took itasc_plugin.cc's. Such a type is written
// private (FileConverter::ownTypes), its file's own as in C++ (design.md 15), unless another file may mean it: one that
// declares the name in that namespace, that names it as a friend, or that says `struct Name` where its unit declares none.
static void collectHidingTypes(const std::vector<ConvertInput>& inputs, const std::vector<std::vector<size_t>>& includedInputs,
                               const NamespaceFiles& namespaceFiles, const std::unordered_map<std::string, std::vector<uint32_t>>& namespaceNameFiles,
                               const std::unordered_map<std::string, std::vector<uint32_t>>& globalFunctionFiles, const SymbolTable& symbols,
                               std::set<const Decl*>& ownTypes)
{
  std::vector<char> included(inputs.size());
  for (const std::vector<size_t>& files : includedInputs)
    for (size_t k : files)
      included[k] = 1;
  // Whether a file that fits declares the name in the namespace of the ScopeNames key, "" the global one.
  auto declared = [&](const std::string& scope, const std::string& name, auto&& fits)
  {
    auto names = namespaceNameFiles.find((scope.empty() ? std::string("(global)") : scope) + name);
    if (names != namespaceNameFiles.end() && std::any_of(names->second.begin(), names->second.end(), fits))
      return true;
    auto functions = scope.empty() ? globalFunctionFiles.find(name) : globalFunctionFiles.end();
    return functions != globalFunctionFiles.end() && std::any_of(functions->second.begin(), functions->second.end(), fits);
  };
  auto declaredAround = [&](std::string scope, const std::string& name, auto&& fits)
  {
    while (!scope.empty())
    {
      size_t cut = scope.size() < 3 ? std::string::npos : scope.rfind("::", scope.size() - 3);
      scope = cut == std::string::npos ? std::string() : scope.substr(0, cut + 2);
      if (declared(scope, name, fits))
        return true;
    }
    return false;
  };
  struct Candidate
  {
    const Decl* decl = nullptr;
    uint32_t file = 0;
    std::string scope;
  };
  std::multimap<std::string, Candidate, std::less<>> candidates; // (by the type's name, "" for an enumeration without one)
  auto collect = [&](auto& self, Span<Decl*> decls, const std::string& scope, uint32_t k, bool othersOpenIt) -> void
  {
    auto another = [&](uint32_t file) { return file != k; };
    for (const Decl* d : decls)
    {
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<const NamespaceDecl*>(d);
        const std::string own = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        const std::string inner = namespaceKey(scope, own);
        if (own.empty() || inner.compare(0, 5, "std::") == 0)
          continue; // (an unnamed one's are private already)
        auto files = namespaceFiles.find(inner);
        self(self, n->decls, inner, k,
             (n->isInline && othersOpenIt) || (files != namespaceFiles.end() && std::any_of(files->second.begin(), files->second.end(), another)));
        continue;
      }
      const bool enumeration = d->kind == NodeKind::EnumDecl;
      if (!othersOpenIt || (!enumeration && d->kind != NodeKind::ClassDecl) || (d->flags & (DF_ExternC | DF_Friend)))
        continue;
      const QualifiedName& name = enumeration ? static_cast<const EnumDecl*>(d)->name : static_cast<const ClassDecl*>(d)->name;
      if (!(enumeration ? static_cast<const EnumDecl*>(d)->isDefinition : static_cast<const ClassDecl*>(d)->isDefinition) || name.parts.size() > 1 ||
          (!name.empty() && name.last().hasTemplateArgs))
        continue;
      std::string type = name.empty() || name.last().symbol == UINT32_MAX ? std::string() : std::string(symbols.name(name.last().symbol));
      std::vector<std::string> names;
      if (!type.empty())
        names.push_back(type);
      if (enumeration && !static_cast<const EnumDecl*>(d)->isClass)
        for (const Decl* e : static_cast<const EnumDecl*>(d)->enumerators)
          if (uint32_t symbol = static_cast<const EnumeratorDecl*>(e)->name; symbol != UINT32_MAX)
            names.push_back(std::string(symbols.name(symbol)));
      if (std::none_of(names.begin(), names.end(), [&](const std::string& n) { return declared(scope, n, another); }) &&
          std::any_of(names.begin(), names.end(), [&](const std::string& n) { return declaredAround(scope, n, another); }))
        candidates.insert({std::move(type), {d, k, scope}});
    }
  };
  for (size_t k = 0; k < inputs.size(); ++k)
  {
    const ConvertInput& in = inputs[k];
    const std::string ext = in.path.extension().string();
    if (!in.c && in.parsed && !in.parsed->isImported && !included[k] && (ext == ".cpp" || ext == ".cc" || ext == ".cxx"))
      collect(collect, in.parsed->decls, "", uint32_t(k), false);
  }
  if (candidates.empty())
    return;
  std::map<size_t, std::set<size_t>> units; // (a file, and those that it includes, directly or not)
  auto unitOf = [&](size_t k) -> const std::set<size_t>&
  {
    auto [unit, added] = units.try_emplace(k);
    for (std::vector<size_t> next(added, k); !next.empty();)
    {
      const size_t at = next.back();
      next.pop_back();
      if (unit->second.insert(at).second)
        next.insert(next.end(), includedInputs[at].begin(), includedInputs[at].end());
    }
    return unit->second;
  };
  std::set<const Decl*> meant; // (by another file)
  for (size_t k = 0; k < inputs.size(); ++k)
    if (const ConvertInput& in = inputs[k]; !in.c && in.tokens)
      for (size_t i = 1; i + 1 < in.tokens->size(); ++i)
      {
        const Token &t = (*in.tokens)[i], &before = (*in.tokens)[i - 1], &after = (*in.tokens)[i + 1];
        const bool isFriend = before.is(Kw::friend_) || (i > 1 && (*in.tokens)[i - 2].is(Kw::friend_));
        if (t.getKind() != TokenKind::Identifier ||
            !(isFriend || before.is(Kw::struct_) || before.is(Kw::class_) || before.is(Kw::union_) || before.is(Kw::enum_)))
          continue;
        // (a declaration, or a template's parameter, says what it declares)
        if (!isFriend && (after.is(P::LBrace) || after.is(P::Colon) || after.is(P::Semi) || after.is(P::Greater) || after.is(P::Assign)))
          continue;
        for (auto [c, end] = candidates.equal_range(in.text.substr(t.offset, t.length)); c != end; ++c)
          if (c->second.file != k &&
              (isFriend || !declaredAround(c->second.scope, c->first, [&](uint32_t file) { return unitOf(k).count(file) != 0; })))
            meant.insert(c->second.decl);
      }
  for (const auto& [name, c] : candidates)
    if (!meant.count(c.decl))
      ownTypes.insert(c.decl);
}

// Whether alias names the class template instance base does, its template arguments written out to
// the template's defaults (`IDButton<IDType, void>` of `IDButton<IDType>`, its ElemType's default void).
static bool sameButDefaults(const Type* alias, const Type* base, const SymbolTable& symbols)
{
  if (!alias || !base || alias->kind != NodeKind::NamedType || base->kind != NodeKind::NamedType)
    return false;
  auto* a = static_cast<const NamedType*>(alias);
  auto* b = static_cast<const NamedType*>(base);
  if (a->name.empty() || a->name.parts.size() != b->name.parts.size() || a->name.global != b->name.global || !b->resolved ||
      b->resolved->kind != NodeKind::ClassDecl)
    return false;
  for (size_t i = 0; i + 1 < a->name.parts.size(); ++i)
    if (a->name.parts[i].symbol != b->name.parts[i].symbol || a->name.parts[i].hasTemplateArgs || b->name.parts[i].hasTemplateArgs)
      return false;
  const NamePart& al = a->name.last();
  const NamePart& bl = b->name.last();
  Span<Decl*> params = b->resolved->templateParams;
  if (al.symbol != bl.symbol || !al.hasTemplateArgs || al.templateArgs.size() <= bl.templateArgs.size() || al.templateArgs.size() > params.size())
    return false;
  auto written = [&](const Node* n) { return n && isTypeNode(n) ? writtenType(static_cast<const Type*>(n), symbols) : std::string(); };
  for (size_t i = 0; i < al.templateArgs.size(); ++i)
  {
    const Node* given = i < bl.templateArgs.size() ? bl.templateArgs[i] : static_cast<const TemplateParamDecl*>(params[i])->defaultArg;
    std::string x = written(al.templateArgs[i]), y = written(given);
    if (x.empty() || x != y)
      return false;
  }
  return true;
}

// The function that std::to_string of a value is written as where the conversion does not know the value's type
// (stdToString), a template's argument or a call's result: C++'s text of it. `unsignedChar`: the C++ build's char is
// unsigned.
static std::string toStringAsStdText(bool unsignedChar)
{
  return std::string("// C++'s std::to_string of a value whose type kpp --convert did not know where it wrote the call:\n"
                     "// C++'s text of it, by the type that the compiler knows here. A bool, a character and an enumeration\n"
                     "// are the integer that they are promoted to (`1`, `65`), where kpp's text of them is `true`, the\n"
                     "// character and the enumerator's name; a floating value has six decimals (`0.100000`), where kpp's is\n"
                     "// the shortest text that reads back.\n"
                     "template<typename T>\n"
                     "std::String toStringAsStd(T value)\n"
                     "{\n"
                     "  if constexpr (std::isFloatingPoint<T>)\n"
                     "    return std::toString(std::fixed(value, 6));\n"
                     "  if constexpr (std::isEnum<T>)\n"
                     "    return toStringAsStd(static_cast<std::UnderlyingType<T>>(value));\n"
                     "  if constexpr (std::isSame<T, char>)\n"
                     "    return std::toString(i32(") +
         (unsignedChar ? "u8(value)" : "value") +
         "));\n"
         "  if constexpr (std::isSame<T, bool> || std::isSame<T, wchar_t> || std::isSame<T, char16_t> ||\n"
         "                std::isSame<T, char32_t>)\n"
         "    return std::toString(i64(value));\n"
         "  return std::toString(value);\n"
         "}\n";
}

// Each class's own `using super = X;` or `typedef X super;` (SuperAlias). X is the first base when it is written as the
// base's type is (`using super = gui::Frame<Style>;` of `: public gui::Frame<Style>`), or as its last name alone, in the
// class the injected class name of that base (`using super = LuaPrototypeTemplate;` of `: public
// LuaPrototypeTemplate<LuaAchievementPrototype, ...>`, `using super = HorizontalFlow;` of `: public
// agui::HorizontalFlow`), or with the template's default arguments written out (sameButDefaults). Anything
// else is another class (a second base, a grandparent).
static void collectSuperAliases(Span<Decl*> decls, const ConvertInput& in, const SymbolTable& symbols, SuperAliases& out, int depth = 0)
{
  if (depth > 64)
    return;
  const std::vector<Token>& toks = *in.tokens;
  auto spell = [&](uint32_t k) { return in.text.substr(toks[k].offset, toks[k].length); };
  for (Decl* d : decls)
  {
    if (d->kind == NodeKind::NamespaceDecl)
    {
      collectSuperAliases(static_cast<NamespaceDecl*>(d)->decls, in, symbols, out, depth + 1);
      continue;
    }
    if (d->kind != NodeKind::ClassDecl)
      continue;
    auto* c = static_cast<ClassDecl*>(d);
    collectSuperAliases(c->members, in, symbols, out, depth + 1);
    for (Decl* m : c->members)
    {
      const bool typeDefinition = m->kind == NodeKind::VariableDecl && (m->flags & DF_Typedef);
      if ((m->kind != NodeKind::UsingAliasDecl && !typeDefinition) || !m->templateParams.empty())
        continue;
      auto* v = static_cast<VariableDecl*>(m);
      const uint32_t name = !typeDefinition    ? static_cast<UsingAliasDecl*>(m)->name
                            : v->name.empty() ? UINT32_MAX
                                              : v->name.last().symbol;
      Type* type = typeDefinition ? v->type : static_cast<UsingAliasDecl*>(m)->type;
      if (name == UINT32_MAX || symbols.name(name) != "super" || !type || type->token >= toks.size())
        continue;
      uint32_t from = type->token, semi = from;
      while (semi < toks.size() && !toks[semi].is(P::Semi))
        ++semi;
      if (semi >= toks.size())
        continue;
      // (a typedef's name stands at its end)
      if (typeDefinition && spell(--semi) != "super")
        continue;
      if (semi <= from)
        continue;
      SuperAlias alias;
      alias.written = std::string(in.text.substr(toks[from].offset, toks[semi - 1].offset + toks[semi - 1].length - toks[from].offset));
      alias.last = type->kind == NodeKind::NamedType && !static_cast<NamedType*>(type)->name.empty()
                     ? std::string(symbols.name(static_cast<NamedType*>(type)->name.last().symbol))
                     : alias.written;
      if (!c->bases.empty() && !c->bases[0].isPack && c->bases[0].type && c->bases[0].type->token < toks.size())
      {
        uint32_t base = c->bases[0].type->token, n = 0;
        while (from + n < semi && base + n < toks.size() && spell(from + n) == spell(base + n))
          ++n;
        bool baseEnds = base + n < toks.size() && (toks[base + n].is(P::Comma) || toks[base + n].is(P::LBrace));
        if (from + n == semi && baseEnds)
          alias.firstBase = true;
        else if (semi == from + 1 && toks[from].getKind() == TokenKind::Identifier && c->bases[0].type->kind == NodeKind::NamedType)
        {
          const QualifiedName& bn = static_cast<NamedType*>(c->bases[0].type)->name;
          alias.firstBase = !bn.empty() && symbols.name(bn.last().symbol) == spell(from) && (bn.last().hasTemplateArgs || bn.parts.size() > 1);
        }
        if (!alias.firstBase)
          alias.firstBase = sameButDefaults(type, c->bases[0].type, symbols);
      }
      out[c] = alias;
    }
  }
}

// Whether a declaration says [[noreturn]]: `[[noreturn]]` among its tokens before its name, back to the
// previous declaration's end.
static bool saysNoreturn(const Decl* d)
{
  if (!d->file || !d->file->tokens || d->token >= d->file->tokens->size())
    return false;
  const std::vector<Token>& toks = *d->file->tokens;
  for (uint32_t k = d->token; k > 0;)
  {
    --k;
    if (toks[k].is(P::Semi) || toks[k].is(P::LBrace) || toks[k].is(P::RBrace))
      return false;
    if (k >= 2 && toks[k].getKind() == TokenKind::Identifier && d->file->text.substr(toks[k].offset, toks[k].length) == "noreturn" &&
        toks[k - 1].is(P::LBracket) && toks[k - 2].is(P::LBracket))
      return true;
  }
  return false;
}

// The definitions of the functions a declaration of which says [[noreturn]] where the definition does
// not (LuaExceptionHelper.hpp's 15 functions, defined in its .cpp): the declaration of a namespace's
// function goes, and the definition takes the attribute (thread D's check of functions that do not
// return, which needs it on the function the program has).
static void collectNoreturn(Span<Decl*> decls, GlobalScope& global, InlineBodies& out)
{
  for (Decl* d : decls)
  {
    // (a namespace's functions alone: a member function's declaration stays in its class, saying it)
    if (d->kind == NodeKind::NamespaceDecl)
      collectNoreturn(static_cast<NamespaceDecl*>(d)->decls, global, out);
    if (d->kind != NodeKind::FunctionDecl || static_cast<FunctionDecl*>(d)->body || !saysNoreturn(d))
      continue;
    Decl* def = global.definitionOf(d);
    if (def && def != d && def->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(def)->body && !saysNoreturn(def))
      out.noreturn.insert(def);
  }
}

// GCC's attribute that makes a function run at the program's startup or end, constructor or destructor, in a text,
// `__attribute__((unused, constructor))` or `[[gnu::constructor]]`: `__attribute__((constructor))`, its arguments with
// it, or nothing.
static std::string startupAttributeIn(std::string_view written)
{
  std::string text;
  for (char c : written)
    if (!isspace((unsigned char)c))
      text += c;
  for (size_t at = 0; (at = text.find("structor", at)) != std::string::npos; at += 8)
  {
    size_t begin = at, end = at + 8;
    while (begin > 0 && isIdentChar(text[begin - 1]))
      --begin;
    while (end < text.size() && isIdentChar(text[end]))
      ++end;
    std::string word = text.substr(begin, end - begin);
    if (word.size() > 4 && word.starts_with("__") && word.ends_with("__"))
      word = word.substr(2, word.size() - 4);
    if (word != "constructor" && word != "destructor")
      continue;
    // (in an attribute's list, whose brackets are the nearest open ones: no parameter's name)
    size_t open = begin;
    for (int depth = 0; open > 0; --open)
      if (char c = text[open - 1]; c == ')' || c == ']')
        ++depth;
      else if ((c == '(' || c == '[') && depth-- == 0)
        break;
    if (open < 2 || text[open - 1] != text[open - 2])
      continue;
    std::string_view before = std::string_view(text).substr(0, open - 2);
    if (text[open - 1] == '(' ? !before.ends_with("__attribute__") && !before.ends_with("__attribute")
                              : text.substr(open, begin - open).find("gnu") == std::string::npos)
      continue;
    std::string arguments = end < text.size() && text[end] == '(' ? text.substr(end, text.find(')', end) + 1 - end) : std::string();
    return "__attribute__((" + word + arguments + "))";
  }
  return {};
}

// The names of the program's aliases of std::source_location (toml11's `using source_location = std::source_location;`, a typedef,
// an alias of either), whose `current()` is the caller's location, kpp's `caller`; without those that a class of the program has
// too which declares a `current` of its own.
static std::set<std::string> callerLocationAliases(const std::vector<ConvertInput>& inputs, const SymbolTable& symbols)
{
  auto names = [&](const Type* t, auto& self, int depth) -> bool
  {
    while (t && t->kind == NodeKind::ConstType)
      t = static_cast<const ConstType*>(t)->inner;
    if (!t || t->kind != NodeKind::NamedType || depth > 8)
      return false;
    auto* named = static_cast<const NamedType*>(t);
    const Decl* d = named->resolved;
    if (d && d->kind == NodeKind::UsingAliasDecl)
      return self(static_cast<const UsingAliasDecl*>(d)->type, self, depth + 1);
    if (d && d->kind == NodeKind::VariableDecl)
      return (d->flags & DF_Typedef) && self(static_cast<const VariableDecl*>(d)->type, self, depth + 1);
    const QualifiedName& q = named->name;
    return (!d || d->kind == NodeKind::UsingNameDecl) && !q.empty() && q.last().symbol != UINT32_MAX && symbols.name(q.last().symbol) == "source_location" &&
           (q.parts.size() == 1 || d || (q.parts[0].symbol != UINT32_MAX && symbols.name(q.parts[0].symbol) == "std"));
  };
  std::set<std::string> out;
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported && !in.c && in.text.find("source_location") != std::string_view::npos)
      forEachNode(in.parsed->decls, [&](Node* n)
      {
        if (auto* a = static_cast<UsingAliasDecl*>(n); n->kind == NodeKind::UsingAliasDecl && a->templateParams.empty() && a->name != UINT32_MAX &&
                                                        names(a->type, names, 0))
          out.insert(std::string(symbols.name(a->name)));
        if (auto* v = static_cast<VariableDecl*>(n); n->kind == NodeKind::VariableDecl && (v->flags & DF_Typedef) && !v->name.empty() &&
                                                      v->name.last().symbol != UINT32_MAX && names(v->type, names, 0))
          out.insert(std::string(symbols.name(v->name.last().symbol)));
      });
  if (!out.empty())
    for (const ConvertInput& in : inputs)
      if (in.parsed && !in.parsed->isImported && !in.c)
        forEachNode(in.parsed->decls, [&](Node* n)
        {
          auto* c = static_cast<ClassDecl*>(n);
          if (n->kind == NodeKind::ClassDecl && !c->name.empty() && c->name.last().symbol != UINT32_MAX &&
              std::any_of(c->members.begin(), c->members.end(), [&](const Decl* m)
              {
                const auto* f = static_cast<const FunctionDecl*>(m);
                return m->kind == NodeKind::FunctionDecl && !f->name.empty() && f->name.last().symbol != UINT32_MAX && symbols.name(f->name.last().symbol) == "current";
              }))
            out.erase(std::string(symbols.name(c->name.last().symbol)));
        });
  return out;
}

// The program's object-like macros that have that attribute, `#define AT_START __attribute__((constructor))`, or a macro
// that has it: each with the attribute.
static std::map<std::string, std::string> startupMacros(const std::map<std::string, std::string>& macros)
{
  std::map<std::string, std::string> out;
  for (const auto& [name, text] : macros)
    if (std::string attribute = startupAttributeIn(text); !attribute.empty())
      out.emplace(name, std::move(attribute));
  for (size_t before = 0; before != out.size();)
  {
    before = out.size();
    for (const auto& [name, text] : macros)
      for (size_t k = 0, e = 0; k < text.size(); k = e + 1)
      {
        for (e = k; e < text.size() && isIdentChar(text[e]);)
          ++e;
        if (auto it = e > k ? out.find(text.substr(k, e - k)) : out.end(); it != out.end())
        {
          out.emplace(name, std::string(it->second));
          break;
        }
      }
  }
  return out;
}

// That attribute of a function's declaration or definition, before its name or after its parameters, `static void init()
// __attribute__((constructor));`, by itself or by a macro (startupMacros): among its tokens from the previous
// declaration's end.
static std::string startupAttribute(const FunctionDecl* f, const std::map<std::string, std::string>& macros)
{
  if (!f->file || !f->file->tokens || f->token >= f->file->tokens->size())
    return {};
  const std::vector<Token>& toks = *f->file->tokens;
  uint32_t first = f->token, end = std::min(f->body ? f->body->token : f->endToken, uint32_t(toks.size()));
  while (first > 0 && !toks[first - 1].is(P::Semi) && !toks[first - 1].is(P::LBrace) && !toks[first - 1].is(P::RBrace))
    --first;
  std::string text;
  bool attributes = false;
  for (uint32_t k = first; k < end; ++k)
  {
    std::string word(std::string_view(f->file->text).substr(toks[k].offset, toks[k].length));
    auto macro = macros.find(word);
    attributes = attributes || macro != macros.end() || word == "__attribute__" || word == "__attribute" || (word == "[" && text.ends_with("[ "));
    text += (macro != macros.end() ? macro->second : word) + " ";
  }
  return attributes ? startupAttributeIn(text) : std::string();
}

// The definitions of the functions that run at the program's startup or end by the attribute of a declaration, which the
// conversion drops: the definition takes it (kpp runs a function with the constructor attribute at startup, design.md,
// "Globals", and says that the destructor attribute is not supported). Until 2026-12-22 it went with the declaration,
// without a word, and the function never ran.
static void collectStartup(Span<Decl*> decls, GlobalScope& global, const std::map<std::string, std::string>& macros, InlineBodies& out)
{
  for (Decl* d : decls)
  {
    if (d->kind == NodeKind::NamespaceDecl)
      collectStartup(static_cast<NamespaceDecl*>(d)->decls, global, macros, out);
    if (d->kind != NodeKind::FunctionDecl || static_cast<FunctionDecl*>(d)->body)
      continue;
    std::string attribute = startupAttribute(static_cast<FunctionDecl*>(d), macros);
    if (attribute.empty())
      continue;
    Decl* def = global.definitionOf(d);
    if (def && def != d && def->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(def)->body &&
        startupAttribute(static_cast<FunctionDecl*>(def), macros).empty())
      out.startup.emplace(def, std::move(attribute));
  }
}

// The names that a text's `#pragma weak NAME` lines give, GCC's and clang's: symbols of the program's object code, a C
// function's name or a global variable's. (`#pragma weak NAME = OTHER` makes NAME another name of OTHER, which kpp has none of:
// FileConverter::convertPreprocessor says so.)
static void collectWeakNames(std::string_view text, std::set<std::string, std::less<>>& names)
{
  auto blanksAfter = [&](size_t i)
  {
    while (i < text.size() && (text[i] == ' ' || text[i] == '\t'))
      ++i;
    return i;
  };
  auto wordAt = [&](size_t i)
  {
    size_t end = i;
    while (end < text.size() && isIdentChar(text[end]))
      ++end;
    return text.substr(i, end - i);
  };
  for (size_t at = text.find("pragma"); at != std::string_view::npos; at = text.find("pragma", at + 6))
  {
    size_t hash = at;
    while (hash > 0 && (text[hash - 1] == ' ' || text[hash - 1] == '\t'))
      --hash;
    if (hash == 0 || text[hash - 1] != '#')
      continue;
    size_t before = hash > 1 ? text.find_last_not_of(" \t", hash - 2) : std::string_view::npos;
    size_t weak = blanksAfter(at + 6);
    if ((before != std::string_view::npos && text[before] != '\n') || wordAt(weak) != "weak")
      continue;
    size_t name = blanksAfter(weak + 4);
    std::string_view named = wordAt(name);
    if (size_t after = blanksAfter(name + named.size()); !named.empty() && (after == text.size() || text[after] != '='))
      names.emplace(named);
  }
}

// The declarations and definitions of those names, and the definitions of the functions and variables that another
// declaration, which the conversion drops, makes weak. Until 2026-12-23 the pragma went without a word, and a program that asks
// for a function so and does without it where it is missing did not link (oneTBB, for its allocator and three other libraries).
static void collectWeak(Span<Decl*> decls, bool globalNames, bool c, GlobalScope& global, const SymbolTable& symbols,
                        const std::set<std::string, std::less<>>& names, InlineBodies& out)
{
  for (Decl* d : decls)
  {
    if (d->kind == NodeKind::NamespaceDecl)
      collectWeak(static_cast<NamespaceDecl*>(d)->decls, false, c, global, symbols, names, out);
    bool variable = d->kind == NodeKind::VariableDecl;
    if (!variable && d->kind != NodeKind::FunctionDecl)
      continue;
    const QualifiedName& name = variable ? static_cast<VariableDecl*>(d)->name : static_cast<FunctionDecl*>(d)->name;
    auto saysWeak = [&](const Decl* of) { return variable ? static_cast<const VariableDecl*>(of)->weak : static_cast<const FunctionDecl*>(of)->weak; };
    if (saysWeak(d))
    {
      if (Decl* def = global.definitionOf(d); def && def != d && def->kind == d->kind && !saysWeak(def))
        out.weak.insert(def);
    }
    else if ((c || (d->flags & DF_ExternC) || (variable && globalNames)) && name.parts.size() == 1 && name.last().symbol != UINT32_MAX &&
             names.count(symbols.name(name.last().symbol)))
      out.weak.insert(d);
  }
}

static void collectInlineBodies(Span<Decl*> decls, bool inTemplate, GlobalScope& global, const SymbolTable& symbols, InlineBodies& out)
{
  for (Decl* d : decls)
  {
    if (d->kind == NodeKind::NamespaceDecl)
      collectInlineBodies(static_cast<NamespaceDecl*>(d)->decls, inTemplate, global, symbols, out);
    if (d->kind != NodeKind::ClassDecl)
      continue;
    auto* c = static_cast<ClassDecl*>(d);
    if (!c->isDefinition)
      continue;
    bool classTemplate = inTemplate || !c->templateParams.empty();
    collectInlineBodies(c->members, classTemplate, global, symbols, out);
    for (Decl* m : c->members)
    {
      if (m->kind != NodeKind::FunctionDecl)
        continue;
      auto* f = static_cast<FunctionDecl*>(m);
      if (f->body || (f->flags & (DF_Friend | DF_Default | DF_Delete)))
        continue;
      Decl* defDecl = global.definitionOf(f);
      if (!defDecl || defDecl == f || defDecl->kind != NodeKind::FunctionDecl || !static_cast<FunctionDecl*>(defDecl)->body)
        continue;
      auto* def = static_cast<FunctionDecl*>(defDecl);
      const char* why = nullptr;
      if (classTemplate || !f->templateParams.empty() || !def->templateParams.empty())
        why = "a template's";
      else if (def->flags & DF_Specialization)
        why = "a specialization";
      else if (!sameOutputFile(f->file, def->file))
        why = "defined in another file";
      else if (f->params.size() != def->params.size())
        why = "parameters differ";
      else
        for (size_t i = 0; i < f->params.size() && !why; ++i)
        {
          auto* a = static_cast<ParamDecl*>(f->params[i]);
          auto* b = static_cast<ParamDecl*>(def->params[i]);
          const Type* at = a->type;
          const Type* bt = b->type;
          bool aConst = at && at->kind == NodeKind::ConstType, bConst = bt && bt->kind == NodeKind::ConstType;
          if (aConst)
            at = static_cast<const ConstType*>(at)->inner;
          if (bConst)
            bt = static_cast<const ConstType*>(bt)->inner;
          if (writtenType(at, symbols) != writtenType(bt, symbols))
            why = "parameter types written otherwise";
          else if (aConst && !bConst)
            why = "a parameter const in the declaration, not in the definition";
          else if (b->name != UINT32_MAX && a->name != b->name && !paramRenameable(a, symbols))
            why = a->name == UINT32_MAX ? "a parameter unnamed in the declaration" : "a parameter named otherwise in the declaration";
        }
      // (a declaration's parameters renamed as the definition names them: none may be a name its
      // default arguments use, a member's, which the parameter would hide there)
      if (!why && f->file && f->file->tokens && f->params.size() == def->params.size())
      {
        std::set<std::string_view> renamed;
        for (size_t i = 0; i < f->params.size(); ++i)
        {
          auto* a = static_cast<ParamDecl*>(f->params[i]);
          auto* b = static_cast<ParamDecl*>(def->params[i]);
          if (b->name != UINT32_MAX && a->name != b->name)
            renamed.insert(symbols.name(b->name));
        }
        const std::vector<Token>& ftoks = *f->file->tokens;
        for (size_t i = 0; i < f->params.size() && !renamed.empty() && !why; ++i)
        {
          auto* a = static_cast<ParamDecl*>(f->params[i]);
          if (!a->defaultValue)
            continue;
          for (uint32_t k = a->token, e = paramEndToken(a); k < e && k < ftoks.size() && !why; ++k)
            if (ftoks[k].getKind() == TokenKind::Identifier && renamed.count(f->file->text.substr(ftoks[k].offset, ftoks[k].length)))
              why = "a parameter named otherwise in the declaration, a name its default arguments use";
        }
      }
      if (!why && def->body && def->body->kind != NodeKind::BlockStmt)
        why = "a function-try-block";
      if (!why && def->file && def->file->tokens)
        for (uint32_t k = def->token; k < def->body->token && k < def->file->tokens->size(); ++k)
          if ((*def->file->tokens)[k].is(Kw::try_))
            why = "a function-try-block"; // (`X::X() try : a(b) { ... } catch (...) { ... }`)
      if (why)
      {
        ++out.kept[why];
        continue;
      }
      uint32_t id = uint32_t(out.declarations.size());
      out.declarations.emplace(f, id);
      out.definitions.emplace(def, id);
    }
  }
}

// The default arguments that a function's definition gives and its declaration in another file does not. In C++ the calls after
// the definition in its own file have them, and no others ([dcl.fct.default] 4). In kpp the function has one set of them:
// - A member function's, defined in another file than its class (Unreal's UWorld::RunTickGroup, declared in World.h, whose
//   `bool bBlockTillComplete = true` stands in LevelTick.cpp), are written at the class's declaration, as those of two files do
//   not add up (design.md 22). One that names something stays at the definition, where a call that needs it is kpp's error:
//   the name might be another's in the class's file.
// - Where another function of the name takes a call without those arguments, a call in another file is that one's in C++, and
//   the two would be alike in kpp, or this one better, silently: an error of the conversion.
static void collectDefinitionDefaults(const std::map<std::string, std::vector<const FunctionDecl*>>& namespaceFunctionDecls, GlobalScope& global,
                                      DefinitionDefaults& out)
{
  auto definitionOf = [&](const Decl* d) { return global.definitionOf(const_cast<Decl*>(d)); };
  for (const auto& [qualified, functions] : namespaceFunctionDecls)
    for (const FunctionDecl* def : functions)
    {
      if (!def->body || !def->templateParams.empty() || (def->flags & DF_Specialization) || !def->file || !def->file->tokens)
        continue;
      size_t first = 0;
      while (first < def->params.size() && !writesDefault(def, first))
        ++first;
      if (first == def->params.size())
        continue;
      // Its declaration in another file (of several, the one that gives the fewest defaults), and the name's other functions.
      const FunctionDecl* declared = nullptr;
      std::vector<const Decl*> others;
      Decl* owner = def->name.parts.size() > 1 ? global.owningClass(const_cast<FunctionDecl*>(def)) : nullptr;
      if (Decl* cls = owner ? global.definitionOf(owner) : nullptr; cls && cls->kind == NodeKind::ClassDecl)
      {
        for (Decl* m : static_cast<ClassDecl*>(cls)->members)
          if (auto* f = static_cast<FunctionDecl*>(m); m->kind == NodeKind::FunctionDecl)
          {
            if (f != def && definitionOf(f) == def)
              declared = f;
            else if (!(f->flags & DF_Friend) && !f->name.empty() && f->name.last().symbol == def->name.last().symbol && f->name.last().special == def->name.last().special)
              others.push_back(f);
          }
          else if (auto* u = static_cast<UsingNameDecl*>(m);
                   m->kind == NodeKind::UsingNameDecl && !u->name.empty() && u->name.last().symbol == def->name.last().symbol)
            others.push_back(u);
      }
      else if (!owner)
        for (const FunctionDecl* f : functions)
        {
          if (f != def && definitionOf(f) != def)
            others.push_back(f);
          else if (f->file != def->file && (!declared || argumentCounts({f}).first > argumentCounts({declared}).first))
            declared = f;
        }
      if (!declared || declared->params.size() != def->params.size())
        continue;
      const size_t needed = argumentCounts({declared}).first, neededWithIts = argumentCounts({declared, def}).first;
      if (neededWithIts >= needed)
        continue;
      auto takesFewer = [&](const Decl* d)
      {
        if (d->kind != NodeKind::FunctionDecl)
          return true; // (a base's functions, which a using-declaration brings into the class)
        const Decl* its = definitionOf(d);
        auto [least, most] =
          argumentCounts({static_cast<const FunctionDecl*>(d), its && its->kind == NodeKind::FunctionDecl ? static_cast<const FunctionDecl*>(its) : nullptr});
        return least < needed && most >= neededWithIts;
      };
      while (!writesDefault(def, first) || writesDefault(declared, first))
        ++first;
      if (auto other = std::find_if(others.begin(), others.end(), takesFewer); other != others.end())
      {
        out.clashes.push_back({def, first, *other});
        continue;
      }
      if (!owner || sameOutputFile(declared->file, def->file))
        continue;
      std::vector<std::pair<size_t, std::string>> given;
      std::vector<const Decl*> taken;
      const std::vector<Token>& toks = *def->file->tokens;
      bool plain = declared->file && declared->file->tokens;
      for (size_t i = first; plain && i < def->params.size(); ++i)
        if (auto [assign, end] = writtenDefaultIn(toks, def->params[i]); assign != UINT32_MAX && !writesDefault(declared, i))
        {
          plain = assign + 1 < end;
          for (uint32_t k = assign + 1; plain && k < end; ++k)
          {
            std::string_view spelled = def->file->text.substr(toks[k].offset, toks[k].length);
            // (no std::chrono literal, `10ms`, which the token pass writes otherwise)
            plain = toks[k].getKind() == TokenKind::Number ? spelled.back() != 's' && spelled.back() != 'n' && spelled.back() != 'h'
                                                           : toks[k].getKind() == TokenKind::Char || toks[k].getKind() == TokenKind::String ||
                                                               toks[k].is(Kw::true_) || toks[k].is(Kw::false_) || toks[k].is(Kw::nullptr_) ||
                                                               toks[k].is(P::Minus) || toks[k].is(P::Plus) || toks[k].is(P::LParen) || toks[k].is(P::RParen);
          }
          if (plain)
          {
            given.emplace_back(i, std::string(def->file->text.substr(toks[assign + 1].offset, toks[end - 1].offset + toks[end - 1].length - toks[assign + 1].offset)));
            taken.push_back(def->params[i]);
          }
        }
      if (!plain)
        continue;
      out.declarations[declared] = std::move(given);
      out.taken.insert(taken.begin(), taken.end());
    }
}

// The body of Factorio's `#define BITFIELD(Name, ...)` (Util/Container/BitField.hpp) among the inputs, its
// continuation lines joined and its spaces one each: the BITFIELD expansion writes the members this macro
// has, so a source of another version (kpp-2.1.24's, without operator^, ~ and ^=) gets its own (thread P,
// 2026-11-13: the members of master's hard-coded were 14 errors there). Empty when no input defines it.
static std::string collectBitfieldMacro(const std::vector<ConvertInput>& inputs)
{
  for (const ConvertInput& in : inputs)
  {
    std::string_view text = in.text;
    for (size_t at = text.find("BITFIELD("); at != std::string_view::npos; at = text.find("BITFIELD(", at + 1))
    {
      size_t lineStart = text.rfind('\n', at);
      lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;
      std::string head(text.substr(lineStart, at - lineStart));
      head.erase(std::remove_if(head.begin(), head.end(), [](char c) { return isspace((unsigned char)c); }), head.end());
      if (head != "#define")
        continue;
      std::string body;
      size_t p = at;
      while (p < text.size())
      {
        size_t end = text.find('\n', p);
        if (end == std::string_view::npos)
          end = text.size();
        std::string_view line = text.substr(p, end - p);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
          line.remove_suffix(1);
        bool continued = !line.empty() && line.back() == '\\';
        if (continued)
          line.remove_suffix(1);
        body += std::string(line) + " ";
        p = end + 1;
        if (!continued)
          break;
      }
      std::string squeezed;
      for (char c : body)
        if (!isspace((unsigned char)c) || (!squeezed.empty() && squeezed.back() != ' '))
          squeezed += isspace((unsigned char)c) ? ' ' : c;
      return squeezed;
    }
  }
  return std::string();
}

// The classes Factorio's ENUM(Name, ...) and BITFIELD(Name, ...) define at namespace scope, by
// qualified name (`ns::Name`). The resolver sees the macro's use, not the class the converter writes
// for it, so a forward declaration of one (Entity.hpp's `class DrawingFlags;`) finds no definition;
// with this set it goes as any class's forward declaration does. ownMacroIn: whether a macro is one of an input's own.
static std::set<std::string> collectMacroClasses(const std::vector<ConvertInput>& inputs,
                                                 const std::function<bool(size_t, const std::string&)>& ownMacroIn)
{
  std::set<std::string> classes;
  for (const ConvertInput& in : inputs)
  {
    if (!in.parsed || in.parsed->isImported || !in.tokens)
      continue;
    const std::vector<Token>& toks = *in.tokens;
    auto spelling = [&](size_t k) { return in.text.substr(toks[k].offset, toks[k].length); };
    std::vector<std::pair<std::string, int>> namespaces; // a namespace's name ("" anonymous) and the brace depth inside it
    int depth = 0;
    for (size_t k = 0; k < toks.size(); ++k)
    {
      if (toks[k].is(P::LBrace))
        ++depth;
      else if (toks[k].is(P::RBrace))
      {
        if (!namespaces.empty() && namespaces.back().second == depth)
          namespaces.pop_back();
        --depth;
      }
      else if (toks[k].getKind() == TokenKind::Keyword && spelling(k) == "namespace")
      {
        // `namespace a::b {`, `namespace {`; an alias (`namespace fs = ...;`) opens nothing
        std::string name;
        size_t j = k + 1;
        while (j < toks.size() && (toks[j].getKind() == TokenKind::Identifier || toks[j].is(P::ColonColon)))
          name += spelling(j++);
        if (j < toks.size() && toks[j].is(P::LBrace))
        {
          namespaces.push_back({name, depth + 1});
          ++depth;
          k = j;
        }
      }
      else if (toks[k].getKind() == TokenKind::Identifier && (spelling(k) == "ENUM" || spelling(k) == "BITFIELD") && k + 2 < toks.size() &&
               toks[k + 1].is(P::LParen) && toks[k + 2].getKind() == TokenKind::Identifier &&
               depth == (namespaces.empty() ? 0 : namespaces.back().second) &&
                       !ownMacroIn(size_t(&in - inputs.data()), std::string(spelling(k))))
      {
        std::string qualified;
        for (const auto& [name, inside] : namespaces)
          if (!name.empty())
            qualified += name + "::";
        classes.insert(qualified + std::string(spelling(k + 2)));
      }
    }
  }
  return classes;
}

static std::vector<std::pair<std::string, std::filesystem::path>> convertLibraries;
void setConvertLibraries(std::vector<std::pair<std::string, std::filesystem::path>> libraries) { convertLibraries = std::move(libraries); }
// The headers each input has written in place (overrides/in-place-includes.txt, applyConvertInPlaceIncludes, which
// fills it before the conversion), by the input's pathKeyOf: their file names, imgui_draw.cpp's stb_truetype.h.
static std::map<std::string, std::set<std::string>> convertInPlaceHeaders;
// The inputs written in place that no input includes any more, by pathKeyOf: their includers' code only, their own text
// gone (applyConvertInPlaceIncludes), and left out of the conversion where given alone too, as SDL3's Linux build's list
// of its files gives yuv_rgb_sse_func.h.
static std::set<std::string> convertInPlaceOnly;

// The line a converted interface header's file starts with.
static const char* const scopeInterfaceLine =
  "// The library's interface (interface.txt): its users write its names qualified (design.md 16).";
// The line after it that lists the interface's functions, whose declarations the conversion removes
// (they are defined in the library's files), continued on `//  ` lines, the names comma-separated.
static const char* const scopeFunctionsLine = "// Its functions, defined in the library's files:";

// What a name is, as a set: C has a function beside a struct of its name (stat).
struct NameKind
{
  enum : uint8_t
  {
    Function = 1,
    Variable = 2,
    Constant = 4,
    Type = 8,
    Any = Function | Variable | Constant | Type
  };
};

// The names that a file's top-level declarations give the program's other files: each declaration that is not private
// (functions, classes, enumerations and their enumerators, aliases, variables and constants).
static void forEachPublicName(Span<Decl*> decls, const SymbolTable& symbols, const std::function<void(const std::string&, uint8_t, Decl*)>& each)
{
  for (Decl* d : decls)
  {
    if (d->filePrivate || d->audience)
      continue;
    auto name = [&](uint32_t symbol, uint8_t kind)
    {
      if (symbol != UINT32_MAX)
        each(std::string(symbols.name(symbol)), kind, d);
    };
    auto unqualified = [&](const QualifiedName& written, uint8_t kind)
    {
      if (written.parts.size() == 1)
        name(written.last().symbol, kind);
    };
    if (d->kind == NodeKind::FunctionDecl)
      unqualified(static_cast<FunctionDecl*>(d)->name, NameKind::Function);
    else if (d->kind == NodeKind::ClassDecl)
      unqualified(static_cast<ClassDecl*>(d)->name, NameKind::Type);
    else if (d->kind == NodeKind::VariableDecl)
      unqualified(static_cast<VariableDecl*>(d)->name, d->flags & DF_Typedef ? NameKind::Type : NameKind::Variable);
    else if (d->kind == NodeKind::UsingAliasDecl)
      name(static_cast<UsingAliasDecl*>(d)->name, NameKind::Type);
    else if (d->kind == NodeKind::EnumDecl)
    {
      unqualified(static_cast<EnumDecl*>(d)->name, NameKind::Type);
      if (!static_cast<EnumDecl*>(d)->isClass)
        for (Decl* e : static_cast<EnumDecl*>(d)->enumerators)
          if (e->kind == NodeKind::EnumeratorDecl)
            name(static_cast<EnumeratorDecl*>(e)->name, NameKind::Constant);
    }
  }
}

// A scoped library's names, as its users write them qualified (design.md 16), and what each is (NameKind): the public
// ones of its interface files under dir (scopeInterfaceLine: what C's users include, zstd.h, not its internal mem.h's
// BYTE, which Windows' headers declare too), parsed as kpp parses them. And its C headers, each as the library's users
// include it (`headers`), and its macros' functions (macroArguments, C's only templates).
static std::map<std::string, uint8_t> scopedNamesOf(const std::string& library, const std::filesystem::path& dir, std::set<std::string>& headers,
                                                    MacroArguments& macroArguments)
{
  std::map<std::string, uint8_t> names;
  std::error_code ec;
  SymbolTable symbols;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec))
  {
    if (!entry.is_regular_file() || entry.path().extension() != ".kpp")
      continue;
    std::string text;
    if (!readFile(entry.path(), text) || text.find(scopeInterfaceLine) == std::string::npos)
      continue;
    // (its C header's name: zlib.kpp is zlib.h's, stb_image.kpp stb_image.hpp's. Of a header in a directory of the library's
    // include directory its path there, include/openssl/types.kpp openssl/types.h: the program has a types.h of its own,
    // and C a sys/types.h)
    std::filesystem::path header;
    bool belowInclude = false;
    for (const std::filesystem::path& part : entry.path().lexically_relative(dir))
      if (part == "include")
      {
        header.clear();
        belowInclude = true;
      }
      else
        header /= part;
    if (!belowInclude)
      header = header.filename();
    headers.insert(header.replace_extension(".h").generic_string());
    headers.insert(header.replace_extension(".hpp").generic_string());
    if (size_t list = text.find(scopeFunctionsLine); list != std::string::npos)
    {
      size_t at = list + strlen(scopeFunctionsLine);
      for (;;)
      {
        size_t end = text.find('\n', at);
        std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        for (size_t k = 0; k < line.size();)
          if (isIdentChar(line[k]))
          {
            size_t e = k;
            while (e < line.size() && isIdentChar(line[e]))
              ++e;
            names[line.substr(k, e - k)] |= NameKind::Function;
            k = e;
          }
          else
            ++k;
        if (end == std::string::npos || text.compare(end + 1, 4, "//  ") != 0)
          break;
        at = end + 5;
      }
    }
    LexResult lexed = lex(text, symbols);
    ParsedFile parsed;
    // (in format mode, which reads every declaration: a name declared for one configuration is the
    // library's too, and a merged conversion declares some by platform, opus_types.kpp's
    // `when (config::platform == Platform::Windows) typedef __int32 opus_int32;` and Linux's beside it.
    // With no configuration to decide them, a `when` and a namespace's `if constexpr` were errors
    // whose recovery lost the declaration and the one after the block, opus_defines.kpp's
    // OPUS_SET_APPLICATION_REQUEST after its `if constexpr` blocks of OPUS_EXPORT: a user's uses
    // stayed bare, `'opus_int32' is not declared`)
    std::vector<uint8_t> roles(text.size() + 1, 0);
    parsed.formatRoles = &roles;
    parseFile(lexed.tokens, text, symbols, parsed, Dialect::Cpp);
    forEachPublicName(parsed.decls, symbols,
                      [&](const std::string& name, uint8_t kind, Decl* d)
                      {
                        names[name] |= kind;
                        if (d->kind == NodeKind::FunctionDecl && !d->templateParams.empty() && static_cast<FunctionDecl*>(d)->body)
                          macroArguments.add(library, static_cast<FunctionDecl*>(d), symbols, lexed.tokens, text);
                      });
  }
  return names;
}

// The names of the standard library's global classes, unions, enums and aliases: a top-level
// declaration line (no indentation), after a template header on it if any, `struct Set`,
// `template<> struct AtomicWord<1> ...`, `using Byte = uint8_t;`.
std::set<std::string> libraryTypeNames(const std::filesystem::path& libraryDir)
{
  std::set<std::string> names;
  std::error_code ec;
  if (libraryDir.empty() || !std::filesystem::is_directory(libraryDir, ec))
    return names;
  auto word = [](std::string_view line, size_t& at)
  {
    while (at < line.size() && line[at] == ' ')
      ++at;
    size_t b = at;
    while (at < line.size() && (isalnum((unsigned char)line[at]) || line[at] == '_'))
      ++at;
    return line.substr(b, at - b);
  };
  for (const auto& entry : std::filesystem::recursive_directory_iterator(libraryDir, ec))
  {
    if (!entry.is_regular_file() || entry.path().extension() != ".kpp")
      continue;
    std::string text;
    if (!readFile(entry.path(), text))
      continue;
    for (size_t pos = 0; pos < text.size();)
    {
      size_t end = text.find('\n', pos);
      if (end == std::string::npos)
        end = text.size();
      std::string_view line(text.data() + pos, end - pos);
      pos = end + 1;
      if (line.empty() || !isalpha((unsigned char)line[0]))
        continue; // not at the top level
      if (line.rfind("template<", 0) == 0)
      {
        // (the header may go on over several lines, as MersenneTwisterEngine's: the declaration is after its end)
        int depth = 0;
        size_t close = line.data() - text.data();
        for (; close < text.size(); ++close)
          if (text[close] == '<')
            ++depth;
          else if (text[close] == '>' && --depth == 0)
            break;
        if (close == text.size())
          break;
        end = std::min(text.find('\n', close), text.size());
        line = std::string_view(text).substr(close + 1, end - close - 1);
        pos = end + 1;
      }
      size_t at = 0;
      std::string_view first = word(line, at);
      if (first == "using")
      {
        std::string_view name = word(line, at);
        while (at < line.size() && line[at] == ' ')
          ++at;
        if (!name.empty() && name != "namespace" && at < line.size() && line[at] == '=')
          names.insert(std::string(name));
        continue;
      }
      if (first == "union" || first == "enum")
      {
        size_t next = at;
        std::string_view second = word(line, next);
        if (second == "class" || second == "struct" || second == "enum")
          at = next;
      }
      else if (first != "class" && first != "struct")
        continue;
      std::string_view name = word(line, at);
      if (!name.empty() && !isdigit((unsigned char)name[0]))
        names.insert(std::string(name));
    }
  }
  return names;
}

// An object-like macro's #define line in an input's text: the offset of its `define`, its name, and its text on one line
// without its comments.
struct ObjectMacroLine
{
  uint32_t at;
  std::string name, text;
};

// The names that the code of a macro's text names unqualified, and no member's.
static std::vector<std::string> unqualifiedNamesOf(const std::string& text)
{
  std::vector<std::string> names;
  if (!isStringLiterals(text))
    identifiersIn(text, 0, text.size(), false,
                  [&](std::string name, size_t at)
                  {
                    size_t before = at == 0 ? std::string::npos : text.find_last_not_of(" \t", at - 1);
                    if (before != std::string::npos &&
                        (text[before] == '.' || (before > 0 && (text.compare(before - 1, 2, "->") == 0 ||
                                                                text.compare(before - 1, 2, "::") == 0))))
                      return;
                    names.push_back(std::move(name));
                  });
  return names;
}

// C++: by input, the object-like macros whose text names what the place of their #define line does not see, and the code
// that uses them does: written out at their uses (readHeaderMacros, macroToKppText), as the preprocessor rescans them there.
// Such a name is
// - one that the program declares in other scopes alone than the global one and those around the line: Blender's
//   transform.cc has `#define T_PROP_EDIT_ALL (T_PROP_EDIT | T_PROP_CONNECTED | T_PROP_PROJECTED)` above `namespace
//   blender::ed::transform {`, whose enumerators these are, and gpencil_defines.hh `#define GPENCIL_RENDER_FORMAT
//   SFLOAT_16_16_16_16`, an enumerator of a scoped enumeration that a use names, `gpu::TextureFormat::GPENCIL_RENDER_FORMAT`
//   (one that a using-directive of the file finds too, which the conversion writes in full at the uses);
// - or a macro of a header that the file does not include, its includers do, whose text can be no constant
//   (textCanBeNoConstant): UI_view2d.hh's `#define UI_TIME_CACHE_MARGIN_Y (UI_TIME_SCRUB_MARGIN_Y / 6.0f)` names one that
//   names UI_SCALE_FAC, the preferences' scale in DNA_theme_types.h.
// The names of the macros that the text names (the ones with one text in the program) count as its own. Until 2026-12-22 such
// a line was a constant of the program, "'T_PROP_EDIT' is not declared".
// (lines: each input's object-like macros; texts: each such macro's text by its name, the first where severalTexts has it)
static std::vector<std::set<std::string>> macrosOfOtherPlaces(const std::vector<ConvertInput>& inputs, const SymbolTable& symbols,
                                                              const std::vector<std::vector<size_t>>& includedInputs,
                                                              const std::map<size_t, std::vector<ObjectMacroLine>>& lines,
                                                              const std::map<std::string, std::string>& texts,
                                                              const std::set<std::string>& severalTexts,
                                                              const std::set<std::string>& functionMacroNames, const std::set<std::string>& varyingNames)
{
  std::vector<std::set<std::string>> out(inputs.size());
  std::map<std::string, std::string> oneText; // (the macros with one text)
  for (const auto& [name, text] : texts)
    if (!severalTexts.count(name))
      oneText.emplace(name, text);
  // The program's scopes, their names and those of their using-declarations, the global functions among the global names
  // ("(global)"), and the scoped enumerations' enumerators.
  ScopeNames scopes;
  std::set<std::string> scopedEnumerators;
  std::function<void(Span<Decl*>, bool)> read = [&](Span<Decl*> decls, bool global)
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
        read(static_cast<NamespaceDecl*>(d)->decls, false);
      else if (d->kind == NodeKind::ClassDecl)
        read(static_cast<ClassDecl*>(d)->members, false);
      else if (d->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(d)->isClass)
      {
        for (Decl* e : static_cast<EnumDecl*>(d)->enumerators)
          scopedEnumerators.insert(std::string(symbols.name(static_cast<EnumeratorDecl*>(e)->name)));
      }
      else if (auto* f = static_cast<FunctionDecl*>(d); global && d->kind == NodeKind::FunctionDecl && f->name.parts.size() == 1 &&
                                                        f->name.last().special == 0 && f->name.last().symbol != UINT32_MAX)
        scopes["(global)"].insert(std::string(symbols.name(f->name.last().symbol)));
  };
  for (const ConvertInput& in : inputs)
    if (in.parsed && !in.parsed->isImported)
    {
      collectScopeNames(in.parsed->decls, "", symbols, scopes);
      collectUsingDeclarationNames(in.parsed->decls, "", symbols, scopes);
      read(in.parsed->decls, true);
    }
  std::set<std::string> inOtherScopes = scopedEnumerators;
  for (const auto& [key, names] : scopes)
    if (key != "(global)")
      inOtherScopes.insert(names.begin(), names.end());
  std::map<std::string, std::vector<size_t>> definers;
  for (const auto& [k, macros] : lines)
    for (const ObjectMacroLine& macro : macros)
      if (definers[macro.name].empty() || definers[macro.name].back() != k)
        definers[macro.name].push_back(k);
  auto has = [&](const std::string& key, const std::string& name)
  {
    auto names = scopes.find(key);
    return names != scopes.end() && names->second.count(name) != 0;
  };
  std::map<std::string, bool> noConstants; // (whether the text of a macro with one text can be no constant)
  auto noConstant = [&](const std::string& name, const std::string& text)
  {
    auto [it, added] = noConstants.emplace(name, false);
    if (added)
      it->second = textCanBeNoConstant(text, oneText, &functionMacroNames, &varyingNames);
    return it->second;
  };
  for (const auto& [k, macros] : lines)
  {
    if (inputs[k].c || !inputs[k].parsed || inputs[k].parsed->isImported)
      continue;
    std::vector<ScopeRange> ranges;
    collectScopeRanges(inputs[k].parsed->decls, "", *inputs[k].tokens, symbols, ranges);
    std::set<size_t> reached; // (the inputs that k includes, itself too, read when a macro of another is named)
    auto reaches = [&](const std::string& macro)
    {
      if (reached.empty())
        for (std::vector<size_t> next = {k}; !next.empty();)
        {
          size_t h = next.back();
          next.pop_back();
          if (reached.insert(h).second)
            next.insert(next.end(), includedInputs[h].begin(), includedInputs[h].end());
        }
      auto files = definers.find(macro);
      return files != definers.end() && std::any_of(files->second.begin(), files->second.end(), [&](size_t h) { return reached.count(h) != 0; });
    };
    for (const ObjectMacroLine& macro : macros)
    {
      auto seen = [&](const std::string& name)
      {
        // (an unnamed namespace's names, "::", are the file's too)
        std::set<std::string> around = {"(global)", "::"};
        for (const ScopeRange& range : ranges)
          if (range.begin <= macro.at && macro.at < range.end)
            around.insert(range.key);
        return std::any_of(around.begin(), around.end(), [&](const std::string& key) { return has(key, name); });
      };
      std::set<std::string> namesRead = {macro.name};
      std::function<bool(const std::string&)> namesOther = [&](const std::string& text)
      {
        for (const std::string& name : unqualifiedNamesOf(text))
        {
          if (!namesRead.insert(name).second)
            continue;
          if (auto other = oneText.find(name); other != oneText.end())
          {
            if ((noConstant(name, other->second) && !reaches(name)) || namesOther(other->second))
              return true;
          }
          else if (!texts.count(name) && !functionMacroNames.count(name) && inOtherScopes.count(name) && !seen(name))
            return true;
        }
        return false;
      };
      if (namesOther(macro.text))
        out[k].insert(macro.name);
    }
  }
  return out;
}

// Whether a macro's text compares or joins by && || !, as the condition of an #if line does.
static bool isConditionText(const std::string& text)
{
  for (size_t i = 0; i < text.size();)
    if (size_t literal = quotedEnd(text, i); literal != std::string::npos)
      i = literal;
    else if (text.compare(i, 2, "<<") == 0 || text.compare(i, 2, ">>") == 0 || text.compare(i, 2, "->") == 0)
      i += 2;
    else if (text[i] == '<' || text[i] == '>' || text[i] == '!' || text.compare(i, 2, "==") == 0 ||
             text.compare(i, 2, "&&") == 0 || text.compare(i, 2, "||") == 0)
      return true;
    else
      ++i;
  return false;
}

// C++: adds to `out`, by input, the object-like macros for #if lines alone whose text names, by other macros' texts too,
// what no code of the program has: `#define HAS_MSVC (_MSC_VER > 1900)`, `(defined(HAS_THREADS) && THREADS)`, a
// compiler's macro in most. Until 2026-12-29 the constant made of one was the error "'_MSC_VER' is not declared". One
// that code names stays a constant, `#define LOCK_INITIALIZER PTHREAD_MUTEX_INITIALIZER`, and so does a value that no #if
// line asks for: the name may be a C header's, and the constant one for a library's users.
// (lines: each input's object-like macros; isRead(k, at): whether C++ reads the #define line of input k whose `define` is
// at `at`)
static void addMacrosOfConditions(const std::vector<ConvertInput>& inputs, const SymbolTable& symbols,
                                  const std::map<size_t, std::vector<ObjectMacroLine>>& lines,
                                  const std::set<std::string>& functionMacroNames,
                                  const std::function<bool(size_t, uint32_t)>& isRead, std::vector<std::set<std::string>>& out)
{
  std::unordered_set<std::string_view> inCode; // (every file's names)
  for (uint32_t id = 0; id < symbols.size(); ++id)
    inCode.insert(symbols.name(id));
  // The macros whose lines C++ reads, each with the names of its texts. (A text that is a build's define alone, `__cplusplus`,
  // is written as its value.)
  std::map<std::string, std::vector<std::string>> read;
  for (const auto& [k, macros] : lines)
    for (const ObjectMacroLine& macro : macros)
      if (isRead(k, macro.at))
        if (std::vector<std::string>& names = read[macro.name]; !buildDefines().count(macro.text))
          for (std::string& name : unqualifiedNamesOf(macro.text))
            names.push_back(std::move(name));
  std::map<std::string, bool> unknown;
  std::function<bool(const std::string&)> namesUnknown = [&](const std::string& macro)
  {
    if (auto [it, added] = unknown.emplace(macro, false); !added) // (false while its own text is read)
      return it->second;
    bool names = false;
    for (const std::string& name : read.at(macro))
      names = names || name == "defined" ||
              (read.count(name) ? namesUnknown(name)
                                : name != "std" && !inCode.count(name) && !functionMacroNames.count(name) &&
                                    lookupKeyword(name) == UINT32_MAX && !knownMacros.count(name) && !kppNumberName(name));
    unknown[macro] = names;
    return names;
  };
  // Whether an #if line's value reads the macro, by the texts of others too: read for the first one that asks.
  std::set<std::string> asked;
  bool askedRead = false;
  auto isAsked = [&](const std::string& macro)
  {
    std::vector<std::string> next;
    auto add = [&](const std::string& name)
    {
      if (read.count(name) && asked.insert(name).second)
        next.push_back(name);
    };
    if (!askedRead)
      for (const ConvertInput& in : inputs)
      {
        const std::string_view t = in.text;
        for (size_t at = t.find('#'); at != std::string_view::npos; at = t.find('#', at + 1))
        {
          size_t word = t.find_first_not_of(" \t", at + 1), end = word;
          while (end < t.size() && isIdentChar(t[end]))
            ++end;
          if (word == std::string_view::npos || (t.substr(word, end - word) != "if" && t.substr(word, end - word) != "elif"))
            continue;
          bool defined = false; // (`defined(NAME)` does not read its value)
          identifiersIn(t, end, logicalLineEnd(t, at, false), false, [&](const std::string& name, size_t)
          {
            if (!defined)
              add(name);
            defined = name == "defined";
          });
        }
      }
    askedRead = true;
    while (!next.empty())
    {
      const std::string name = next.back();
      next.pop_back();
      for (const std::string& inner : read.at(name))
        add(inner);
    }
    return asked.count(macro) != 0;
  };
  for (const auto& [k, macros] : lines)
    if (!inputs[k].c && inputs[k].parsed && !inputs[k].parsed->isImported)
      for (const ObjectMacroLine& macro : macros)
        if (isRead(k, macro.at) && !inCode.count(macro.name) && namesUnknown(macro.name) &&
            (isConditionText(macro.text) || isAsked(macro.name)))
          out[k].insert(macro.name);
}

static int convertErrors = 0;
int convertErrorCount()
{
  return convertErrors;
}

