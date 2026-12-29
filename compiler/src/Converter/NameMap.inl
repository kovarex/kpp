// NameMap.inl: the game's class renames, std names, aliases and scope names.
// Part of convert.cpp, included where it stood in its anonymous namespace (a file of its own since 2026-11-05, moved without a change).

  // Whether text, without its spaces, is `X::current()` of one of names, qualified or not (`cxx::source_location::current()`).
  bool currentOfAlias(std::string_view text, const std::set<std::string>& names)
  {
    constexpr std::string_view call = "::current()";
    if (text.size() <= call.size() || text.substr(text.size() - call.size()) != call)
      return false;
    text.remove_suffix(call.size());
    if (!std::all_of(text.begin(), text.end(), [](char c) { return isalnum((unsigned char)c) || c == '_' || c == ':'; }))
      return false;
    const size_t colons = text.rfind(':');
    return names.count(std::string(colons == std::string_view::npos ? text : text.substr(colons + 1))) != 0;
  }

  // Text of the game's C++ carried into the output by hand (a default argument a declaration that
  // goes had, a type written again): std:: names mapped as the token pass maps them
  // (`std::atomic<bool>` is std::Atomic<bool>).
  // (callerLocations: callerLocationAliases')
  std::string mapStdText(std::string value, const std::set<std::string>* callerLocations = nullptr)
  {
    // `std::source_location::current()`, the default of a declaration that goes (OpenTTD's stdafx.h declares
    // `[[noreturn]] void NOT_REACHED(const std::source_location location = std::source_location::current());`, error.cpp
    // defines it): the caller's location, `caller`, as the token pass writes it where it is written (design.md 7). Until
    // 2026-12-01 carried as `std::CallerLocation::current()`, which kpp's CallerLocation has no member of: "std::CallerLocation
    // has no member 'current'", and each of the 410 functions calling NOT_REACHED refused by codegen.
    std::string bare;
    for (char c : value)
      if (!isspace((unsigned char)c))
        bare += c;
    if (bare == "std::source_location::current()" || (callerLocations && currentOfAlias(bare, *callerLocations)))
      return "caller";
    for (size_t at = value.find("std::"); at != std::string::npos; at = value.find("std::", at))
    {
      size_t nameEnd = at + 5;
      while (nameEnd < value.size() && (isalnum((unsigned char)value[nameEnd]) || value[nameEnd] == '_'))
        ++nameEnd;
      std::string name = value.substr(at + 5, nameEnd - at - 5);
      auto it = stdNames.find(name);
      std::string to = it != stdNames.end() ? it->second : cStandardLibraryName(name) ? name : "std::" + name;
      value.replace(at, nameEnd - at, to);
      at += to.size();
    }
    return value;
  }

  // One of kpp's number types' names (design.md 13), which nothing in kpp code may declare.
  bool kppNumberName(std::string_view name)
  {
    static const std::set<std::string_view> names = {"i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "usize", "f32", "f64"};
    return names.count(name) != 0;
  }

  // The kpp number name (design.md 13) a type written in C or C++ is: `uint8_t` and `unsigned char` are u8, `int` i32,
  // `unsigned long long` and MSVC's `unsigned __int64` u64, `double` f64, and kpp's names are themselves; none for C's
  // long, plain char, long double or any other type.
  std::string_view kppNumberNameOf(const Type* type, const SymbolTable& symbols)
  {
    if (type && type->kind == NodeKind::BuiltinType)
    {
      auto* b = static_cast<const BuiltinType*>(type);
      switch (b->keyword)
      {
        case Kw::char_: return b->isUnsigned ? "u8" : b->isSigned ? "i8" : "";
        case Kw::short_: return b->isUnsigned ? "u16" : "i16";
        case Kw::int_:
        case Kw::long_: // (`int` with longCount for `long` and `long long`, `long` for MSVC's __int64)
          if (b->longCount == 0 && b->keyword == Kw::int_)
            return b->isUnsigned ? "u32" : "i32";
          return b->longCount == 2 ? (b->isUnsigned ? "u64" : "i64") : "";
        case Kw::float_: return "f32";
        case Kw::double_: return b->longCount == 0 ? "f64" : "";
        default: return "";
      }
    }
    if (!type || type->kind != NodeKind::NamedType)
      return "";
    const QualifiedName& name = static_cast<const NamedType*>(type)->name;
    if (name.parts.empty() || name.parts.size() > 2 || name.last().hasTemplateArgs || name.last().symbol == UINT32_MAX ||
        (name.parts.size() == 2 && (name.parts[0].symbol == UINT32_MAX || symbols.name(name.parts[0].symbol) != "std")))
      return "";
    static const std::map<std::string_view, std::string_view> names = {
      {"uint8_t", "u8"},   {"uint16_t", "u16"}, {"uint32_t", "u32"},  {"uint64_t", "u64"},  {"int8_t", "i8"},     {"int16_t", "i16"},
      {"int32_t", "i32"},  {"int64_t", "i64"},  {"size_t", "usize"},  {"ptrdiff_t", "i64"}, {"intptr_t", "i64"},  {"uintptr_t", "u64"},
      {"intmax_t", "i64"}, {"uintmax_t", "u64"},
      {"u8", "u8"},        {"u16", "u16"},      {"u32", "u32"},       {"u64", "u64"},       {"i8", "i8"},         {"i16", "i16"},
      {"i32", "i32"},      {"i64", "i64"},      {"usize", "usize"},   {"f32", "f32"},       {"f64", "f64"}};
    auto it = names.find(symbols.name(name.last().symbol));
    return it == names.end() ? std::string_view() : it->second;
  }

  // A C or C++ alias of a kpp number name for that same type (Monocypher's `typedef uint8_t u8;` and `typedef int32_t
  // i32;`): kpp's names are built in and nothing may declare one (design.md 13), so it goes (FileConverter::convertDecls)
  // and its uses are kpp's type, which it named. One for another type (`typedef unsigned u8;`) stays, an error.
  bool kppNumberSelfAlias(const Decl* d, const SymbolTable& symbols)
  {
    uint32_t name = UINT32_MAX;
    const Type* type = nullptr;
    if (d->kind == NodeKind::UsingAliasDecl && d->templateParams.empty())
    {
      name = static_cast<const UsingAliasDecl*>(d)->name;
      type = static_cast<const UsingAliasDecl*>(d)->type;
    }
    else if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef) && static_cast<const VariableDecl*>(d)->name.parts.size() == 1)
    {
      name = static_cast<const VariableDecl*>(d)->name.parts[0].symbol;
      type = static_cast<const VariableDecl*>(d)->type;
    }
    if (name == UINT32_MAX || !type)
      return false;
    std::string_view number = kppNumberNameOf(type, symbols);
    return !number.empty() && symbols.name(name) == number;
  }

  // The aliases the program declares (`using X = ...;` and typedefs), at any scope: their name,
  // the file, whether at namespace scope (in C++ a .cpp file's namespace-scope alias is its
  // own; in kpp every namespace-scope name is the program's), and the scope's ScopeNames key (collectScopeNames';
  // "(global)" at global scope; a block's is none). Not an alias of a kpp number name for that type, which goes.
  struct AliasDeclaration
  {
    std::string name;
    const void* file;
    bool namespaceScope;
    std::string scope;
  };
  std::string nameText(const QualifiedName& name, const SymbolTable& symbols);
  // The ScopeNames key of the namespace named name (its nameText, empty for an unnamed one) declared in the scope of key
  // prefix: prefix, its name and `::`. An unnamed namespace inside a named one has the named one's key: the code around
  // it finds its names as the named one's ([namespace.unnamed] 1: its using-directive), and kpp names them through that
  // one (`::lib::Circle`), so they are one scope. (Until 2026-12-12 it was a scope of its own, "lib::::": a class of it
  // named in lib beside a removed using-directive's namespace that declares one of that name was written as that
  // namespace's, without a word, and a std::variant of it was named `::lib::::Holder::ShapeVariant`, a parse error.) One
  // at the top is "::", apart from the global namespace's "(global)".
  inline std::string namespaceKey(const std::string& prefix, const std::string& name)
  {
    return name.empty() && !prefix.empty() ? prefix : prefix + name + "::";
  }
  // Whether d is defined out of its namespace's block, `int lib::f() {...}`, where around is the namespace whose block it is
  // written in, none at the file's top: the resolver has made it the namespace's member, its name the last part alone.
  inline bool definedOutOfItsBlock(const Decl* d, const Decl* around)
  {
    return d->parent && d->parent != around && d->parent->kind == NodeKind::NamespaceDecl;
  }
  // The names of the namespaces that d is in, the outermost first, each as its block writes it (`a::b`): empty for an unnamed one.
  std::vector<std::string> namespaceNamesAround(const Decl* d, const SymbolTable& symbols)
  {
    std::vector<std::string> out;
    for (const Decl* p = d->parent; p; p = p->parent)
      if (auto* n = static_cast<const NamespaceDecl*>(p); p->kind == NodeKind::NamespaceDecl)
        out.push_back(!n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name)));
    std::reverse(out.begin(), out.end());
    return out;
  }
  void collectAliasesIn(Stmt* s, const void* file, const SymbolTable& symbols, std::vector<AliasDeclaration>& out);
  void collectAliases(Span<Decl*> decls, const void* file, bool namespaceScope, const std::string& prefix, const SymbolTable& symbols,
                      std::vector<AliasDeclaration>& out)
  {
    std::string scope = !namespaceScope ? prefix : prefix.empty() ? "(global)" : prefix;
    for (Decl* d : decls)
      switch (d->kind)
      {
        case NodeKind::NamespaceDecl:
        {
          auto* n = static_cast<NamespaceDecl*>(d);
          std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
          collectAliases(n->decls, file, true, namespaceKey(prefix, name), symbols, out);
          break;
        }
        case NodeKind::ClassDecl:
        {
          auto* c = static_cast<ClassDecl*>(d);
          collectAliases(c->members, file, false, c->name.empty() ? prefix : prefix + nameText(c->name, symbols) + "::", symbols, out);
          break;
        }
        case NodeKind::UsingAliasDecl:
          if (!kppNumberSelfAlias(d, symbols))
            out.push_back({std::string(symbols.name(static_cast<UsingAliasDecl*>(d)->name)), file, namespaceScope, scope});
          break;
        case NodeKind::VariableDecl:
          if ((d->flags & DF_Typedef) && static_cast<VariableDecl*>(d)->name.parts.size() == 1 && !kppNumberSelfAlias(d, symbols))
            out.push_back({std::string(symbols.name(static_cast<VariableDecl*>(d)->name.parts[0].symbol)), file, namespaceScope, scope});
          break;
        case NodeKind::FunctionDecl: collectAliasesIn(static_cast<FunctionDecl*>(d)->body, file, symbols, out); break;
        default: break;
      }
  }
  void collectAliasesIn(Stmt* s, const void* file, const SymbolTable& symbols, std::vector<AliasDeclaration>& out)
  {
    if (!s)
      return;
    switch (s->kind)
    {
      case NodeKind::BlockStmt:
        for (Stmt* inner : static_cast<BlockStmt*>(s)->stmts)
          collectAliasesIn(inner, file, symbols, out);
        break;
      case NodeKind::DeclStmt: collectAliases(static_cast<DeclStmt*>(s)->decls, file, false, "", symbols, out); break;
      case NodeKind::IfStmt:
        collectAliasesIn(static_cast<IfStmt*>(s)->then, file, symbols, out);
        collectAliasesIn(static_cast<IfStmt*>(s)->else_, file, symbols, out);
        break;
      case NodeKind::ForStmt: collectAliasesIn(static_cast<ForStmt*>(s)->body, file, symbols, out); break;
      case NodeKind::RangeForStmt: collectAliasesIn(static_cast<RangeForStmt*>(s)->body, file, symbols, out); break;
      case NodeKind::WhileStmt: collectAliasesIn(static_cast<WhileStmt*>(s)->body, file, symbols, out); break;
      case NodeKind::DoStmt: collectAliasesIn(static_cast<DoStmt*>(s)->body, file, symbols, out); break;
      case NodeKind::SwitchStmt: collectAliasesIn(static_cast<SwitchStmt*>(s)->body, file, symbols, out); break;
      case NodeKind::TryStmt:
        collectAliasesIn(static_cast<TryStmt*>(s)->body, file, symbols, out);
        for (const TryStmt::Handler& h : static_cast<TryStmt*>(s)->handlers)
          collectAliasesIn(h.body, file, symbols, out);
        break;
      default: break;
    }
  }

  // --- hand-written overrides ---

  // What an override file defines, by qualified name: those definitions of the converted file
  // are dropped and the override file's text is appended.
  struct OverrideKeys
  {
    std::set<std::string> functions;           // "ns::name/arity", or "ns::name/*" for every overload
    std::map<std::string, int> functionCounts; // definitions per qualified name
    std::set<std::string> classes;             // "ns::Class" (its out-of-line members go too)
    std::set<std::string> variables;           // "ns::name"
  };

  std::string nameText(const QualifiedName& name, const SymbolTable& symbols)
  {
    std::string s;
    for (size_t i = 0; i < name.parts.size(); ++i)
    {
      const NamePart& p = name.parts[i];
      if (i)
        s += "::";
      if (p.special == 1)
        s += "~";
      if (p.special == 2)
        s += "operator#" + std::to_string(p.opToken);
      else if (p.special == 3)
        s += "operator-conversion";
      else if (p.symbol != UINT32_MAX)
        s += std::string(symbols.name(p.symbol));
    }
    return s;
  }

  // ScopeNames from a scope's declarations; prefix is the scope's qualified name and `::` ("" at
  // global scope). The global namespace's names are under "(global)" ("::" is an unnamed
  // namespace's): its classes, aliases and variables, which a name a using-directive finds is
  // ambiguous with, not its functions (one overload set with the directive's). With namespaces, the keys of the
  // namespaces among them, as against the classes'; with types, each scope's names of namespaces and types (classes,
  // enumerations, aliases, typedefs), what a name before `::` finds ([basic.lookup.qual] 1). A declaration written out of
  // its namespace's block (around: the scope whose block these are written in) is a name of its namespace. A friend's name
  // is none of its class's ([class.friend] 11, [namespace.memdef] 3).
  void collectScopeNames(Span<Decl*> decls, const std::string& prefix, const SymbolTable& symbols, ScopeNames& out,
                         std::set<std::string>* namespaces = nullptr, ScopeNames* types = nullptr, const Decl* around = nullptr)
  {
    auto declare = [&](std::string_view name, bool type = false)
    {
      if (name.empty())
        return;
      const std::string key = prefix.empty() ? "(global)" : prefix;
      out[key].insert(std::string(name));
      if (type && types)
        (*types)[key].insert(std::string(name));
    };
    for (Decl* d : decls)
    {
      if (d->flags & DF_Friend)
        continue;
      if (definedOutOfItsBlock(d, around))
      {
        std::string key;
        for (const std::string& name : namespaceNamesAround(d, symbols))
          key = namespaceKey(key, name);
        collectScopeNames(Span<Decl*>{&d, 1}, key, symbols, out, namespaces, types, d->parent);
        continue;
      }
      switch (d->kind)
      {
        case NodeKind::NamespaceDecl:
        {
          auto* n = static_cast<NamespaceDecl*>(d);
          std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
          // (a namespace's name in the namespace around it, not the global one's: `VectorUtil::BarycentricCoords(...)`,
          // that a directive naming UE::Geometry finds, is qualified as UE::Geometry's functions are; `namespace A::B {`
          // declares B in A)
          std::string scope = prefix;
          for (size_t start = 0; !name.empty();)
          {
            size_t end = name.find("::", start);
            std::string part = name.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!scope.empty() && !part.empty())
            {
              out[scope].insert(part);
              if (types)
                (*types)[scope].insert(part);
            }
            if (end == std::string::npos)
              break;
            scope += part + "::";
            if (namespaces)
              namespaces->insert(scope);
            start = end + 2;
          }
          if (namespaces)
            namespaces->insert(namespaceKey(prefix, name));
          collectScopeNames(n->decls, namespaceKey(prefix, name), symbols, out, namespaces, types, n);
          break;
        }
        case NodeKind::ClassDecl:
        {
          auto* c = static_cast<ClassDecl*>(d);
          if (c->name.empty() || c->name.last().symbol == UINT32_MAX)
            break;
          std::string_view own = symbols.name(c->name.last().symbol);
          declare(own, true);
          if (c->isDefinition)
          {
            std::string inner = prefix + nameText(c->name, symbols) + "::";
            out[inner].insert(std::string(own)); // the injected class name
            if (types)
              (*types)[inner].insert(std::string(own));
            collectScopeNames(c->members, inner, symbols, out, namespaces, types, c);
          }
          break;
        }
        case NodeKind::EnumDecl:
        {
          auto* e = static_cast<EnumDecl*>(d);
          if (!e->name.empty() && e->name.last().symbol != UINT32_MAX)
            declare(symbols.name(e->name.last().symbol), true);
          if (!e->isClass)
            for (Decl* v : e->enumerators)
              declare(symbols.name(static_cast<EnumeratorDecl*>(v)->name));
          break;
        }
        case NodeKind::UsingAliasDecl:
          declare(symbols.name(static_cast<UsingAliasDecl*>(d)->name), true);
          break;
        case NodeKind::VariableDecl:
        {
          auto* v = static_cast<VariableDecl*>(d);
          if (v->name.parts.size() == 1 && v->name.last().symbol != UINT32_MAX)
            declare(symbols.name(v->name.last().symbol), (v->flags & DF_Typedef) != 0);
          break;
        }
        case NodeKind::FunctionDecl:
        {
          auto* f = static_cast<FunctionDecl*>(d);
          if (!prefix.empty() && f->name.parts.size() == 1 && f->name.last().special == 0 && f->name.last().symbol != UINT32_MAX)
            declare(symbols.name(f->name.last().symbol));
          break;
        }
        default: break;
      }
    }
  }

  // The using-directives written in the program's namespaces, by the namespace's ScopeNames key, each as written
  // (`UE::Geometry::` -> {"UE::Math"}); resolveNamespaceDirectives makes them keys.
  void collectNamespaceDirectives(Span<Decl*> decls, const std::string& prefix, const SymbolTable& symbols,
                                  std::map<std::string, std::set<std::string>>& out)
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        collectNamespaceDirectives(n->decls, namespaceKey(prefix, name), symbols, out);
      }
      else if (d->kind == NodeKind::UsingDirectiveDecl && !prefix.empty())
        out[prefix].insert(nameText(static_cast<UsingDirectiveDecl*>(d)->name, symbols));
  }

  // The namespaces of std's that kpp has under C++'s names, as a using-directive writes them without a leading `::`: the directive
  // stays. One of std itself goes, and one of std::chrono or of the literal operators': the conversion writes their names itself.
  bool keptNamespaceOfStd(std::string_view name) { return name == "std::filesystem" || name == "std::ranges"; }

  // The namespace aliases of the program's namespaces (`namespace OIIO = OpenImageIO;`), each by the key a namespace of its
  // name would have, with the namespace it stands for as written: a name looked up in it is looked up there, as one in a
  // namespace whose using-directive names it (resolveNamespaceDirectives). The parse reads one as a type's alias.
  void collectNamespaceAliases(Span<Decl*> decls, const std::string& prefix, const std::vector<Token>& tokens, const SymbolTable& symbols,
                               std::map<std::string, std::set<std::string>>& out)
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        collectNamespaceAliases(n->decls, name.empty() ? prefix : namespaceKey(prefix, name), tokens, symbols, out);
      }
      else if (d->kind == NodeKind::UsingAliasDecl && d->token < tokens.size() && tokens[d->token].is(Kw::namespace_))
        if (auto* a = static_cast<UsingAliasDecl*>(d); a->type && a->type->kind == NodeKind::NamedType)
          out[prefix + std::string(symbols.name(a->name)) + "::"].insert(nameText(static_cast<NamedType*>(a->type)->name, symbols));
  }

  // A header's `using namespace std;` and `using std::NAME;` outside functions and classes, one StdNamesFound per
  // namespace they are written in, and with passedOn its using-declarations of another namespace's `using std::NAME;` too
  // (passedOnStdNames); visible is prefix without its inline namespaces.
  void collectStdNamesFound(Span<Decl*> decls, const std::string& prefix, const SymbolTable& symbols, std::vector<StdNamesFound>& out,
                            const ScopeNames* passedOn = nullptr, const std::string& visible = "")
  {
    auto in = [&]() -> StdNamesFound&
    {
      for (StdNamesFound& found : out)
        if (found.key == prefix)
          return found;
      out.push_back({prefix, false, {}, visible});
      return out.back();
    };
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        collectStdNamesFound(n->decls, namespaceKey(prefix, name), symbols, out, passedOn, n->isInline ? visible : namespaceKey(visible, name));
      }
      else if (d->kind == NodeKind::UsingDirectiveDecl)
      {
        std::string named = nameText(static_cast<UsingDirectiveDecl*>(d)->name, symbols);
        if (named == "std" || named == "::std")
          in().all = true;
      }
      else if (d->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(d)->isEnum)
      {
        const QualifiedName& name = static_cast<UsingNameDecl*>(d)->name;
        size_t first = !name.parts.empty() && name.parts[0].symbol == UINT32_MAX ? 1 : 0; // (after a leading `::`)
        if (name.parts.size() == first + 2 && name.parts[first].symbol != UINT32_MAX && symbols.name(name.parts[first].symbol) == "std" &&
            name.parts[first + 1].symbol != UINT32_MAX && name.parts[first + 1].special == 0)
          in().names.insert(std::string(symbols.name(name.parts[first + 1].symbol)));
        else if ((name.global || first == 1) && name.parts.size() == first + 1 && name.last().symbol != UINT32_MAX &&
                 isNumberNameOfC(symbols.name(name.last().symbol)))
          in().names.insert(std::string(symbols.name(name.last().symbol)));
        else if (passedOn && !name.parts.empty() && name.last().special == 0 && name.last().symbol != UINT32_MAX)
          if (auto here = passedOn->find(prefix.empty() ? "(global)" : prefix); here != passedOn->end())
            if (std::string last(symbols.name(name.last().symbol)); here->second.count(last))
              in().names.insert(std::move(last));
      }
  }

  // The namespace around both of two ScopeNames keys ("a::b::" and "a::c::": "a::"), "" for the global one.
  std::string namespaceAroundBoth(const std::string& a, const std::string& b)
  {
    size_t same = 0;
    for (size_t i = 0; i + 1 < a.size() && i + 1 < b.size() && a[i] == b[i]; ++i)
      if (a[i] == ':' && a[i + 1] == ':' && b[i + 1] == ':')
        same = ++i + 1;
    return a.substr(0, same);
  }

  // The files that have a block of each of the program's namespaces, or an alias of one, by its ScopeNames key.
  using NamespaceFiles = std::unordered_map<std::string, std::vector<uint32_t>>;

  // The ScopeNames key of the scope around the one of a key ("a::b::" -> "a::" -> "").
  inline std::string keyAround(const std::string& key)
  {
    size_t cut = key.size() < 3 ? std::string::npos : key.rfind("::", key.size() - 3);
    return cut == std::string::npos ? std::string() : key.substr(0, cut + 2);
  }

  // Whether every namespace of key below scope (ScopeNames keys) is an inline one.
  inline bool onlyInlineBetween(const std::string& scope, const std::string& key, const std::set<std::string>& inlineNamespaces)
  {
    for (size_t at = key.find("::", scope.size()); at != std::string::npos; at = key.find("::", at + 2))
      if (!inlineNamespaces.count(key.substr(0, at + 2)))
        return false;
    return true;
  }

  // The ScopeNames key of the namespace that a using-directive's `name`, as it is written in the namespace of the key scope,
  // names, as C++ looks it up ([basic.lookup.udir] 1, [namespace.udir] 2 and 4): from there outwards, `::NAME` in the global
  // namespace alone, at each level among that namespace's own namespaces and those of the namespaces whose names
  // using-directives make found there: `directives`, each as the namespace it is written in and the one it names, those of
  // the namespaces around (nominated: collected by namespace), and in turn those of the namespaces they name. A name's later
  // parts are looked up in the namespace before them, its inline namespaces and those its directives name ([namespace.qual]
  // 2). An inline namespace's names are its enclosing one's, those of an unnamed one at the top ("::") the file's. Empty where
  // isNamespace, asked with a key, knows none.
  template <typename IsNamespace>
  std::string namespaceNominated(const std::string& name, const std::string& scope, std::vector<std::pair<std::string, std::string>> directives,
                                 const std::vector<const NamespaceDirectives*>& nominated, const std::set<std::string>& inlineNamespaces,
                                 const IsNamespace& isNamespace)
  {
    std::vector<std::string> parts;
    const bool global = name.compare(0, 2, "::") == 0;
    for (size_t start = global ? 2 : 0; start <= name.size();)
    {
      size_t end = std::min(name.find("::", start), name.size());
      parts.push_back(name.substr(start, end - start));
      start = end + 2;
    }
    auto own = [&](const std::string& key, const std::string& part) -> std::string
    {
      if (isNamespace(key + part + "::"))
        return key + part + "::";
      if (key.empty() && isNamespace("::" + part + "::"))
        return "::" + part + "::";
      for (auto it = inlineNamespaces.upper_bound(key); it != inlineNamespaces.end() && it->compare(0, key.size(), key) == 0; ++it)
        if (onlyInlineBetween(key, *it, inlineNamespaces) && isNamespace(*it + part + "::"))
          return *it + part + "::";
      return std::string();
    };
    auto rest = [&](std::string key) // (from the first part's namespace)
    {
      for (size_t i = 1; i < parts.size() && !key.empty(); ++i)
      {
        std::vector<std::string> spaces{key};
        std::string found;
        for (size_t at = 0; at < spaces.size() && found.empty(); ++at)
        {
          found = own(spaces[at], parts[i]);
          for (const NamespaceDirectives* directivesOf : nominated)
            if (auto further = directivesOf->find(spaces[at]); further != directivesOf->end())
              for (const std::string& next : further->second)
                if (std::find(spaces.begin(), spaces.end(), next) == spaces.end())
                  spaces.push_back(next);
        }
        key = found;
      }
      return key;
    };
    if (global)
      return rest(own(std::string(), parts[0]));
    for (std::string around = scope; !around.empty(); around = keyAround(around))
      for (const NamespaceDirectives* directivesOf : nominated)
        if (auto its = directivesOf->find(around); its != directivesOf->end())
          for (const std::string& key : its->second)
            directives.push_back({around, key});
    std::set<std::pair<std::string, std::string>> seen(directives.begin(), directives.end());
    for (size_t at = 0; at < directives.size(); ++at)
      for (const NamespaceDirectives* directivesOf : nominated)
        if (auto further = directivesOf->find(directives[at].second); further != directivesOf->end())
          for (const std::string& key : further->second)
            if (std::pair<std::string, std::string> next{directives[at].first, key}; seen.insert(next).second)
              directives.push_back(std::move(next));
    for (std::string around = scope;; around = keyAround(around))
    {
      if (std::string key = rest(own(around, parts[0])); !key.empty())
        return key;
      for (const auto& [from, to] : directives)
        if (namespaceAroundBoth(from, to) == around)
          if (std::string key = rest(own(to, parts[0])); !key.empty())
            return key;
      if (around.empty())
        return std::string();
    }
  }

  // Each directive collectNamespaceDirectives found as the ScopeNames key of the namespace it names (namespaceNominated:
  // `using namespace Math;` in UE::Geometry names UE::Math where UE has a Math), through the others too, whatever their order,
  // and those of `before`. One naming a namespace the program has no block of (std, a library's) is left out.
  NamespaceDirectives resolveNamespaceDirectives(const std::map<std::string, std::set<std::string>>& written, const NamespaceFiles& namespaceFiles,
                                                 const std::set<std::string>& inlineNamespaces, const NamespaceDirectives* before = nullptr)
  {
    NamespaceDirectives out;
    for (int round = 0; round < 8; ++round) // (`using namespace outer; using namespace inner;`: outer::inner through the first)
    {
      std::vector<const NamespaceDirectives*> known{&out};
      if (before)
        known.push_back(before);
      NamespaceDirectives found;
      for (const auto& [scope, names] : written)
        for (const std::string& name : names)
          if (std::string key = namespaceNominated(name, scope, {}, known, inlineNamespaces, [&](const std::string& k) { return namespaceFiles.count(k) != 0; });
              !key.empty() && key != scope)
            found[scope].insert(key);
      if (found == out)
        break;
      out = std::move(found);
    }
    return out;
  }

  // The names that using-declarations outside functions and classes declare (`using math::AxisSigned;` in namespace
  // blender::eevee), by the ScopeNames key of the namespace each is written in ("(global)": the global one's), and one
  // in an inline namespace by the key of the namespace around it too, whose names its are (TBB's `using
  // detail::d1::spin_mutex;` in tbb::v1, as tbb's); not `using enum`.
  void collectUsingDeclarationNames(Span<Decl*> decls, const std::string& prefix, const SymbolTable& symbols, ScopeNames& out,
                                    const std::string& visible = "")
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        collectUsingDeclarationNames(n->decls, namespaceKey(prefix, name), symbols, out, n->isInline ? visible : namespaceKey(visible, name));
      }
      else if (d->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(d)->isEnum)
      {
        const QualifiedName& name = static_cast<UsingNameDecl*>(d)->name;
        if (name.parts.empty() || name.last().special != 0 || name.last().symbol == UINT32_MAX)
          continue;
        out[prefix.empty() ? "(global)" : prefix].insert(std::string(symbols.name(name.last().symbol)));
        if (visible != prefix)
          out[visible.empty() ? "(global)" : visible].insert(std::string(symbols.name(name.last().symbol)));
      }
  }

  // A using-declaration outside functions and classes (`using index_mask::IndexMaskSegment;` in namespace blender): the
  // names of the qualifier it is written with ("" first for a leading `::`), the ScopeNames key of the namespace it is
  // written in, where the qualifier is looked up from, and the input it is in, with the offset of its first token.
  struct UsingDeclarationTarget
  {
    std::vector<std::string> qualifier;
    std::string scope;
    uint32_t file = UINT32_MAX;
    uint32_t offset = 0;
  };
  // The program's, by the ScopeNames key of the namespace each declares its name in, as collectUsingDeclarationNames
  // has them, and the name.
  using UsingDeclarationTargets = std::map<std::string, std::multimap<std::string, UsingDeclarationTarget>>;
  // Whether the conversion writes the two into one file: a header and the source file of its name beside it.
  inline bool sameOutputFile(const ParsedFile* a, const ParsedFile* b)
  {
    if (a == b)
      return true;
    if (!a || !b)
      return false;
    std::filesystem::path pa(a->path), pb(b->path);
    return pa.parent_path() == pb.parent_path() && pa.stem() == pb.stem();
  }
  // The names that source files declare in a namespace and the conversion writes private (collectPrivateNames), by the namespace's
  // ScopeNames key and the name: the files, by their index among the inputs.
  using PrivateNames = std::unordered_map<std::string, std::map<uint32_t, const ParsedFile*>>;
  // The using-declarations of another namespace's name that is std's there, by a header's `using std::NAME;` (found: every
  // header's) or by such a declaration in turn, by the ScopeNames key of the namespace each is written in: C++'s name is the
  // library's through them ([namespace.udecl] 1). acl's bit_cast.impl.h has `using rtm::rtm_impl::bit_cast;` in
  // acl::acl_impl, rtm's bit_cast.impl.h `using std::bit_cast;` in rtm::rtm_impl: until 2026-12-22 `acl_impl::bit_cast<T>(p)`
  // and the bare name in acl stayed as C++ wrote them, "not declared" (33 errors of kpp's check of Unreal). Not one of a
  // namespace that declares the name itself (scopeNames): its functions come with std's.
  ScopeNames passedOnStdNames(const UsingDeclarationTargets& targets, const std::vector<StdNamesFound>& found, const ScopeNames& scopeNames)
  {
    ScopeNames known, out;
    for (const StdNamesFound& f : found)
    {
      known[f.key].insert(f.names.begin(), f.names.end());
      known[f.visible].insert(f.names.begin(), f.names.end());
    }
    for (bool more = !known.empty(); more;)
    {
      more = false;
      for (const auto& [scope, names] : targets)
        for (const auto& [name, target] : names)
        {
          if (target.qualifier[0] == "std" || (target.qualifier[0].empty() && target.qualifier.size() > 1 && target.qualifier[1] == "std"))
            continue;
          std::string key = scope == "(global)" ? std::string() : scope;
          if (auto here = known.find(key); here != known.end() && here->second.count(name))
            continue;
          std::string qualifier;
          for (const std::string& part : target.qualifier)
            if (!part.empty())
              qualifier += part + "::";
          for (std::string around = target.qualifier[0].empty() || target.scope == "(global)" ? std::string() : target.scope;;)
          {
            if (auto there = known.find(around + qualifier); there != known.end() && there->second.count(name))
            {
              auto own = scopeNames.find((around + qualifier).empty() ? "(global)" : around + qualifier);
              if (own == scopeNames.end() || !own->second.count(name))
              {
                known[key].insert(name);
                out[scope].insert(name);
                more = true;
              }
              break;
            }
            if (around.empty())
              break;
            size_t cut = around.size() < 3 ? std::string::npos : around.rfind("::", around.size() - 3);
            around = cut == std::string::npos ? std::string() : around.substr(0, cut + 2);
          }
        }
    }
    return out;
  }
  void collectUsingDeclarationTargets(Span<Decl*> decls, const std::string& prefix, const SymbolTable& symbols, const std::vector<Token>& toks,
                                      uint32_t file, UsingDeclarationTargets& out, const std::string& visible = "")
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        collectUsingDeclarationTargets(n->decls, namespaceKey(prefix, name), symbols, toks, file, out,
                                       n->isInline ? visible : namespaceKey(visible, name));
      }
      else if (d->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(d)->isEnum && d->token < toks.size())
      {
        const QualifiedName& name = static_cast<UsingNameDecl*>(d)->name;
        if (name.parts.size() < 2 || name.last().special != 0 || name.last().symbol == UINT32_MAX)
          continue;
        UsingDeclarationTarget target;
        size_t first = 0;
        if (name.global || (name.parts[0].symbol == UINT32_MAX && name.parts[0].special == 0))
        {
          target.qualifier.push_back("");
          first = name.parts[0].symbol == UINT32_MAX ? 1 : 0;
        }
        bool plain = true; // (a qualifier of namespaces' names: no template's arguments)
        for (size_t i = first; i + 1 < name.parts.size() && plain; ++i)
        {
          plain = name.parts[i].symbol != UINT32_MAX && name.parts[i].special == 0 && !name.parts[i].hasTemplateArgs;
          if (plain)
            target.qualifier.push_back(std::string(symbols.name(name.parts[i].symbol)));
        }
        if (!plain || target.qualifier.empty())
          continue;
        target.scope = prefix.empty() ? "(global)" : prefix;
        target.file = file;
        target.offset = toks[d->token].offset;
        std::string declared(symbols.name(name.last().symbol));
        out[target.scope].emplace(declared, target);
        if (visible != prefix)
          out[visible.empty() ? "(global)" : visible].emplace(declared, target);
      }
  }

  // The ScopeNames key of the namespace a using-declaration's qualifier names (UsingDeclarationTarget): its first name
  // looked up from the namespace the declaration is written in outwards, or the global namespace's ("(global)") after a
  // leading `::`, and each next name in the one before. "" where the program declares no such namespace (`std`, a
  // library's that is not converted), and where the namespace is std, which a program opens for its specializations, and the
  // name the library's. Until 2026-12-23 it was the program's then: `unordered_map` in Blender's namespace ccl, which has `using
  // std::unordered_map;`, was written `OIIO::unordered_map` after a `using namespace OIIO;`, whose namespace has the same.
  std::string usingDeclarationSpace(const UsingDeclarationTarget& target, const std::string& name, const ScopeNames& scopeNames)
  {
    std::string space;
    size_t next = 1;
    if (!target.qualifier[0].empty())
      for (std::string at = target.scope == "(global)" ? std::string() : target.scope;;)
      {
        if (scopeNames.count(at + target.qualifier[0] + "::"))
        {
          space = at + target.qualifier[0] + "::";
          break;
        }
        if (at.empty())
          return std::string();
        size_t cut = at.size() < 3 ? std::string::npos : at.rfind("::", at.size() - 3); // ("a::b::" -> "a::" -> "")
        at = cut == std::string::npos ? std::string() : at.substr(0, cut + 2);
      }
    for (; next < target.qualifier.size(); ++next)
    {
      space += target.qualifier[next] + "::";
      if (!scopeNames.count(space))
        return std::string();
    }
    if (space.compare(0, 5, "std::") == 0 && (stdNames.count(name) || cStandardLibraryName(name) || !scopeNames.at(space).count(name)))
      return std::string();
    return space.empty() ? std::string("(global)") : space;
  }

  // The inputs that a translation unit of the input `file` reads (FileConverter::unitDeclares), a flag each: the file,
  // those that every translation unit reading it reads in full before it (readBefore: a header's), and those these
  // include, directly or not (includedInputs).
  std::vector<char> unitFilesOf(size_t file, const std::vector<std::vector<size_t>>& includedInputs,
                                const std::vector<std::vector<uint32_t>>* readBefore)
  {
    std::vector<char> unit(includedInputs.size(), 0);
    if (file >= unit.size())
      return unit;
    std::vector<size_t> reached{file};
    unit[file] = 1;
    if (readBefore && file < readBefore->size())
      for (uint32_t before : (*readBefore)[file])
        if (before < unit.size() && !unit[before])
        {
          unit[before] = 1;
          reached.push_back(before);
        }
    for (size_t at = 0; at < reached.size(); ++at)
      for (size_t header : includedInputs[reached[at]])
        if (!unit[header])
        {
          unit[header] = 1;
          reached.push_back(header);
        }
    return unit;
  }

  // The bases of the classes, as written (`ControllerProperties`, `agui::Widget`), by the class's
  // ScopeNames key, with the scope the class is declared in (where a base's name is looked up).
  struct ClassBases
  {
    struct Base
    {
      std::string name;
      bool dependent = false; // the arguments of a template around the class decide it (GlobalScope::dependentBase)
      bool around = false;    // it is the template itself around the class
    };
    std::string enclosing;
    std::vector<Base> bases;
    std::map<std::string, bool> usings; // what its using-declarations name, true for one written as a type (`using typename Base<T>::Item;`)
  };
  void collectClassBases(Span<Decl*> decls, const std::string& prefix, const SymbolTable& symbols, GlobalScope& global, std::map<std::string, ClassBases>& out)
  {
    for (Decl* d : decls)
    {
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        collectClassBases(n->decls, namespaceKey(prefix, name), symbols, global, out);
      }
      else if (d->kind == NodeKind::ClassDecl)
      {
        auto* c = static_cast<ClassDecl*>(d);
        if (c->name.empty() || c->name.last().symbol == UINT32_MAX || !c->isDefinition)
          continue;
        std::string key = prefix + nameText(c->name, symbols) + "::";
        ClassBases& entry = out[key];
        entry.enclosing = prefix;
        for (const ClassDecl::Base& b : c->bases)
          if (b.type && b.type->kind == NodeKind::NamedType && !static_cast<NamedType*>(b.type)->name.empty())
          {
            const Ty* type = global.typeOfAst(b.type, c);
            const bool dependent = type && global.dependentBase(c, b.type);
            entry.bases.push_back({nameText(static_cast<NamedType*>(b.type)->name, symbols), dependent, type && !dependent && global.types().isDependent(type)});
          }
        for (Decl* m : c->members)
          if (auto* u = static_cast<UsingNameDecl*>(m); m->kind == NodeKind::UsingNameDecl && !u->isEnum && !u->name.empty() && u->name.last().special == 0 &&
                                                        u->name.last().symbol != UINT32_MAX && !inheritsConstructors(u, c))
          {
            const std::vector<Token>* tokens = u->file ? u->file->tokens : nullptr;
            entry.usings[std::string(symbols.name(u->name.last().symbol))] |= tokens && u->token + 1 < tokens->size() && (*tokens)[u->token + 1].is(Kw::typename_);
          }
        collectClassBases(c->members, key, symbols, global, out);
      }
      else if (d->kind == NodeKind::UsingAliasDecl)
      {
        // An alias of a class (`template<class T> using IntrusiveListHook = typename
        // IntrusiveListImplementation<T, ...>::Hook;`) is an entry whose one base is that class, so
        // a class deriving from the alias sees the class's names (UpdatableEntity's `next`).
        auto* a = static_cast<UsingAliasDecl*>(d);
        if (a->type && a->type->kind == NodeKind::NamedType && !static_cast<NamedType*>(a->type)->name.empty())
        {
          ClassBases& entry = out[prefix + std::string(symbols.name(a->name)) + "::"];
          entry.enclosing = prefix;
          entry.bases.push_back({nameText(static_cast<NamedType*>(a->type)->name, symbols)});
        }
      }
    }
  }
  // Adds to every class's names the names its bases declare (transitively), which an unqualified
  // name in the class finds before a global one: a class deriving from ControllerProperties sees
  // its `TimePoint`, a `struct Box : Base<T>` those of Base's that a using-declaration of its own brings, a
  // `struct Row : Box<int>` all of both. types: names are those of types alone.
  // declaredToo: the ones that the class declares itself too, each behind the class's key.
  void addInheritedNames(ScopeNames& names, const std::map<std::string, ClassBases>& bases, bool types, std::unordered_set<std::string>* declaredToo = nullptr)
  {
    // The base's key: looked up from the class's enclosing scope outwards, as C++ finds it. (The one of the class or the
    // alias itself is none: `using Handle = Handle;`'s is the Handle further out.)
    auto keyOf = [&](const std::string& base, std::string scope, const std::string& self) -> std::string
    {
      std::string written = base.rfind("::", 0) == 0 ? base.substr(2) : base;
      while (true)
      {
        std::string key = scope + written + "::";
        if (key != self && (names.count(key) || bases.count(key)))
          return key;
        if (scope.empty())
          return "";
        // "A::B::" -> "A::", "A::" (or an anonymous namespace's "::") -> "".
        size_t cut = scope.size() > 2 ? scope.rfind("::", scope.size() - 3) : std::string::npos;
        scope = cut == std::string::npos ? std::string() : scope.substr(0, cut + 2);
      }
    };
    std::map<std::string, std::set<std::string>> inherited;
    // The names found so far, and the classes looked in for them: the instance of one (false), or the class itself and a template around it
    // (true), whose dependent bases are not looked in.
    struct Found
    {
      std::set<std::string> names;
      std::set<std::pair<std::string, bool>> visited;
    };
    std::function<void(const std::string&, bool, Found&)> gather = [&](const std::string& key, bool own, Found& into)
    {
      auto it = bases.find(key);
      if (it == bases.end() || !into.visited.insert({key, own}).second)
        return;
      Found ofDependent;
      for (const ClassBases::Base& base : it->second.bases)
      {
        const std::string baseKey = keyOf(base.name, it->second.enclosing, key);
        if (baseKey.empty())
          continue;
        Found& to = own && base.dependent ? ofDependent : into;
        auto declared = names.find(baseKey);
        if (declared != names.end())
          to.names.insert(declared->second.begin(), declared->second.end());
        gather(baseKey, own && base.around, to);
      }
      for (const auto& [name, type] : it->second.usings)
        if (!types || type || ofDependent.names.count(name))
          into.names.insert(name);
    };
    for (const auto& [key, entry] : bases)
    {
      Found found;
      gather(key, true, found);
      inherited[key] = std::move(found.names);
    }
    for (auto& [key, extra] : inherited)
    {
      auto& own = names[key];
      for (const std::string& name : extra)
        if (!own.insert(name).second && declaredToo)
          declaredToo->insert(key + name);
    }
  }

  // A file's namespaces and classes (and the class scope of out-of-line member definitions), by text range: where a name
  // would find something before the global library name (FileConverter's, and an anonymous variant's: anonymousVariantKey).
  struct ScopeRange
  {
    uint32_t begin, end;
    std::string key; // as ScopeNames has it
    bool classBody = false; // a class's definition (not a namespace, not an out-of-line member's scope)
    bool namespaceBlock = false; // a namespace's block
    uint32_t body = 0; // of a class, its `{`: what stands before it, its bases, is looked up around the class
  };
  // The `>` (or `>>`) closing the template arguments opened at the `<` token open; UINT32_MAX when none does.
  uint32_t closingAngle(const std::vector<Token>& toks, uint32_t open)
  {
    int angle = 0, nested = 0;
    for (uint32_t k = open; k < toks.size(); ++k)
    {
      const Token& t = toks[k];
      if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
        ++nested;
      else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
      {
        if (--nested < 0)
          return UINT32_MAX;
      }
      else if (nested == 0 && t.is(P::Less))
        ++angle;
      else if (nested == 0 && t.is(P::Greater) && --angle == 0)
        return k;
      else if (nested == 0 && t.is(P::Shr) && (angle -= 2) <= 0)
        return angle < 0 ? UINT32_MAX : k; // (one that closes an enclosing list too is not this one's alone)
      else if (nested == 0 && t.is(P::Semi))
        return UINT32_MAX;
    }
    return UINT32_MAX;
  }
  // The token of the qualified name that the function or variable d is declared with that follows its qualifier: its own name,
  // the `~` of a destructor, `operator` (`Collapse` in `EMeshResult UE::Geometry::FMesh::Collapse(int V) const`, not the
  // `FMesh::FInfo` of `FMesh::FInfo FMesh::GetInfo()`); UINT32_MAX where it is not found.
  uint32_t declaratorOwnName(const std::vector<Token>& toks, const Decl* d, const QualifiedName& name)
  {
    const NamePart& own = name.last();
    uint32_t end = std::min<uint32_t>(d->endToken, uint32_t(toks.size()));
    for (uint32_t k = d->token; k < end; ++k)
    {
      if (toks[k].is(P::LBrace))
        break;
      uint32_t at = k;
      bool match = true;
      for (size_t i = 0; match && i + 1 < name.parts.size(); ++i)
      {
        if (name.parts[i].symbol == UINT32_MAX) // the leading `::`
        {
          match = at < end && toks[at].is(P::ColonColon);
          ++at;
          continue;
        }
        match = at < end && toks[at].getKind() == TokenKind::Identifier && toks[at].id == name.parts[i].symbol;
        if (!match)
          break;
        ++at;
        if (at < end && toks[at].is(P::Less))
        {
          uint32_t close = closingAngle(toks, at);
          match = close != UINT32_MAX;
          at = close + 1;
        }
        match = match && at < end && toks[at].is(P::ColonColon);
        ++at;
      }
      if (!match || at >= end)
        continue;
      bool ownThere = own.special == 1                     ? toks[at].is(P::Tilde)
                      : own.special == 2 || own.special == 3 ? toks[at].is(Kw::operator_)
                                                             : toks[at].getKind() == TokenKind::Identifier && toks[at].id == own.symbol;
      if (ownThere)
        return at;
    }
    return UINT32_MAX;
  }
  // The scopes that d is declared in and whose block it is not written in, by their ScopeNames keys, the outermost first:
  // namespace lib and class Shelf of `struct lib::Shelf::Row {...}` outside them, whose names its code sees before those of the
  // scopes around it ([class.nest] 1, [basic.lookup.unqual]). prefix: the key of the scope it is written in.
  std::vector<std::string> scopesDefinedOutOf(const Decl* d, const std::string& prefix, const SymbolTable& symbols)
  {
    std::vector<const Decl*> scopes;
    for (const Decl* p = d->parent; p; p = p->parent)
      if (p->kind == NodeKind::NamespaceDecl || p->kind == NodeKind::ClassDecl)
        scopes.push_back(p);
    std::vector<std::string> out;
    std::string key;
    for (auto p = scopes.rbegin(); p != scopes.rend(); ++p)
    {
      std::string name;
      if ((*p)->kind == NodeKind::ClassDecl)
        name = nameText(static_cast<const ClassDecl*>(*p)->name, symbols);
      else if (auto* n = static_cast<const NamespaceDecl*>(*p); !n->nested.empty() || n->name != UINT32_MAX)
        name = !n->nested.empty() ? nameText(n->nested, symbols) : std::string(symbols.name(n->name));
      for (size_t start = 0; start < name.size();)
      {
        size_t colon = std::min(name.find("::", start), name.size());
        key += name.substr(start, colon - start) + "::";
        if (prefix.compare(0, key.size(), key) != 0)
          out.push_back(key);
        start = colon + 2;
      }
    }
    return out;
  }
  // decls' scopes (a file's, toks its tokens), the outer ones before those inside them.
  void collectScopeRanges(Span<Decl*> decls, const std::string& prefix, const std::vector<Token>& toks, const SymbolTable& symbols,
                          std::vector<ScopeRange>& out)
  {
    for (Decl* d : decls)
    {
      if (d->endToken <= d->token || d->endToken > toks.size())
        continue;
      uint32_t begin = toks[d->token].offset, end = toks[d->endToken - 1].offset + toks[d->endToken - 1].length;
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        // (An unnamed namespace inside a named one is that one's scope, as ScopeNames has it: collectScopeNames.)
        if (name.empty() && !prefix.empty())
        {
          collectScopeRanges(n->decls, prefix, toks, symbols, out);
          continue;
        }
        // (`namespace blender::compositor {` is blender's block too, whose names its code sees: the outer ones first,
        // with the same bounds. Until 2026-12-12 only the innermost: COM_result.hh's variant alternative `Object *`
        // of blender::Object was written `::Object *`, and a name of blender that a removed using-directive's
        // namespace declares in another file was written as that one's, without a word: declaredCloser.)
        if (!n->nested.empty())
          for (size_t colon = name.find("::"); colon != std::string::npos; colon = name.find("::", colon + 2))
            out.push_back({begin, end, prefix + name.substr(0, colon) + "::", false, true});
        out.push_back({begin, end, prefix + name + "::", false, true});
        collectScopeRanges(n->decls, prefix + name + "::", toks, symbols, out);
        continue;
      }
      if (d->kind == NodeKind::ClassDecl && (!static_cast<ClassDecl*>(d)->isDefinition || static_cast<ClassDecl*>(d)->name.empty()))
        continue;
      const QualifiedName* name = d->kind == NodeKind::FunctionDecl   ? &static_cast<FunctionDecl*>(d)->name
                                  : d->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(d)->name
                                  : d->kind == NodeKind::ClassDecl    ? &static_cast<ClassDecl*>(d)->name
                                                                      : nullptr;
      if (!name || name->parts.empty())
        continue;
      const NamePart& own = name->last();
      // `Buf Algo::scaled(const Buf& a) {...}`, `struct Algo::Row {...}` or `int Algo::limit = count(3);` outside namespace Algo,
      // whose names the code after its own name sees before those of the namespaces around it. (Until 2026-12-22 a removed
      // using-directive's was written for one, silently.)
      std::vector<std::string> outside = name->parts.size() == 1 ? scopesDefinedOutOf(d, prefix, symbols) : std::vector<std::string>();
      if (!outside.empty())
        for (uint32_t k = d->token; k + 1 < d->endToken && !toks[k].is(P::LBrace); ++k)
          if (toks[k].is(P::ColonColon) && (own.special ? toks[k + 1].is(Kw::operator_)
                                                        : toks[k + 1].getKind() == TokenKind::Identifier && toks[k + 1].id == own.symbol))
          {
            begin = toks[k + 1].offset;
            break;
          }
      for (const std::string& key : outside)
        out.push_back({begin, end, key});
      if (d->kind == NodeKind::ClassDecl)
      {
        // (as ScopeNames names it: a nested class defined outside its class by its own name, one outside its namespace by both)
        const bool nested = d->parent && d->parent->kind == NodeKind::ClassDecl;
        std::string key = (outside.empty() || nested ? prefix : outside.back()) + nameText(*name, symbols) + "::";
        // (its body's `{` the last outside any other, after those of a requires clause)
        uint32_t body = begin;
        int depth = 0;
        for (uint32_t k = d->token; k < d->endToken; ++k)
          if (toks[k].is(P::LBrace) && depth++ == 0)
            body = toks[k].offset;
          else if (toks[k].is(P::RBrace))
            --depth;
        out.push_back({begin, end, key, true, false, body});
        collectScopeRanges(static_cast<ClassDecl*>(d)->members, key, toks, symbols, out);
      }
      else if (name->parts.size() > 1)
      {
        // `void NoiseExpressions::String::f(...) {...}`: the parameters and body see the class, from the function's
        // own name on; its return type before it does not ([basic.lookup.unqual] 8: `EMeshResult
        // UE::Geometry::FDynamicMesh3::MergeEdges(...)`, Unreal's GeometryCore, after `using namespace UE::Geometry;`). So does a
        // static member's initializer (`int Shelf::count = limit + 1;`).
        if (uint32_t at = declaratorOwnName(toks, d, *name); at != UINT32_MAX)
          begin = toks[at].offset;
        QualifiedName qualifier = *name;
        qualifier.parts.count -= 1;
        std::string scope = prefix;
        for (size_t i = 0; i < qualifier.parts.size(); ++i)
        {
          if (qualifier.parts[i].symbol == UINT32_MAX)
            continue; // the leading `::`
          scope += std::string(symbols.name(qualifier.parts[i].symbol)) + "::";
          out.push_back({begin, end, scope});
        }
      }
    }
  }

  // --- std::variant: typed unions (`union enum`, design.md 8.5) ---

