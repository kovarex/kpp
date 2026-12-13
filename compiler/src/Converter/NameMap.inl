// NameMap.inl: the game's class renames, std names, aliases and scope names.
// Part of convert.cpp, included where it stood in its anonymous namespace (a file of its own since 2026-11-05, moved without a change).

  // Text of the game's C++ carried into the output by hand (a default argument a declaration that
  // goes had, a type written again): std:: names mapped as the token pass maps them
  // (`std::atomic<bool>` is std::Atomic<bool>).
  std::string mapStdText(std::string value)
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
    if (bare == "std::source_location::current()")
      return "caller";
    for (size_t at = value.find("std::"); at != std::string::npos; at = value.find("std::", at))
    {
      size_t nameEnd = at + 5;
      while (nameEnd < value.size() && (isalnum((unsigned char)value[nameEnd]) || value[nameEnd] == '_'))
        ++nameEnd;
      std::string name = value.substr(at + 5, nameEnd - at - 5);
      auto it = stdNames.find(name);
      std::string to = it == stdNames.end() ? name : it->second;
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
  // enumerations, aliases, typedefs), what a name before `::` finds ([basic.lookup.qual] 1).
  void collectScopeNames(Span<Decl*> decls, const std::string& prefix, const SymbolTable& symbols, ScopeNames& out,
                         std::set<std::string>* namespaces = nullptr, ScopeNames* types = nullptr)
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
          collectScopeNames(n->decls, namespaceKey(prefix, name), symbols, out, namespaces, types);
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
            collectScopeNames(c->members, inner, symbols, out, namespaces, types);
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

  // A header's `using namespace std;` and `using std::NAME;` outside functions and classes, one StdNamesFound per
  // namespace they are written in; visible is prefix without its inline namespaces.
  void collectStdNamesFound(Span<Decl*> decls, const std::string& prefix, const SymbolTable& symbols, std::vector<StdNamesFound>& out,
                            const std::string& visible = "")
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
        collectStdNamesFound(n->decls, namespaceKey(prefix, name), symbols, out, n->isInline ? visible : namespaceKey(visible, name));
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
      }
  }

  // The namespaces decls declare, by their ScopeNames keys (`namespace a::b {` declares "a::" and "a::b::"); none in an
  // anonymous one, whose names are its file's.
  void collectNamespacePaths(Span<Decl*> decls, const std::string& prefix, const SymbolTable& symbols, std::set<std::string>& out)
  {
    for (Decl* d : decls)
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        if (name.empty() || name.compare(0, 2, "::") == 0)
          continue;
        for (size_t end = name.find("::"); end != std::string::npos; end = name.find("::", end + 2))
          out.insert(prefix + name.substr(0, end) + "::");
        out.insert(prefix + name + "::");
        collectNamespacePaths(n->decls, prefix + name + "::", symbols, out);
      }
  }

  // Each directive collectNamespaceDirectives found as the ScopeNames key of the namespace it names, looked up as C++
  // does, from the namespace it is written in outwards (`using namespace Math;` in UE::Geometry names UE::Math where UE
  // has a Math), `::UE::Math` in the global namespace alone. One naming a namespace the program declares nothing in
  // (std, a library's) is left out.
  NamespaceDirectives resolveNamespaceDirectives(const std::map<std::string, std::set<std::string>>& written, const ScopeNames& scopeNames)
  {
    NamespaceDirectives out;
    for (const auto& [scope, names] : written)
      for (const std::string& name : names)
      {
        std::string key;
        if (name.compare(0, 2, "::") == 0)
          key = name.substr(2) + "::";
        else
          for (std::string around = scope;;)
          {
            if (scopeNames.count(around + name + "::"))
            {
              key = around + name + "::";
              break;
            }
            if (around.size() < 3)
              break;
            size_t cut = around.rfind("::", around.size() - 3); // ("UE::Geometry::" -> "UE::" -> "")
            around = cut == std::string::npos ? std::string() : around.substr(0, cut + 2);
          }
        if (!key.empty() && key != scope && scopeNames.count(key))
          out[scope].insert(key);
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

  // The bases of the classes, as written (`ControllerProperties`, `agui::Widget`), by the class's
  // ScopeNames key, with the scope the class is declared in (where a base's name is looked up).
  struct ClassBases
  {
    std::string enclosing;
    std::vector<std::string> bases;
  };
  void collectClassBases(Span<Decl*> decls, const std::string& prefix, const SymbolTable& symbols, std::map<std::string, ClassBases>& out)
  {
    for (Decl* d : decls)
    {
      if (d->kind == NodeKind::NamespaceDecl)
      {
        auto* n = static_cast<NamespaceDecl*>(d);
        std::string name = !n->nested.empty() ? nameText(n->nested, symbols) : n->name == UINT32_MAX ? std::string() : std::string(symbols.name(n->name));
        collectClassBases(n->decls, namespaceKey(prefix, name), symbols, out);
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
            entry.bases.push_back(nameText(static_cast<NamedType*>(b.type)->name, symbols));
        collectClassBases(c->members, key, symbols, out);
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
          entry.bases.push_back(nameText(static_cast<NamedType*>(a->type)->name, symbols));
        }
      }
    }
  }
  // Adds to every class's names the names its bases declare (transitively), which an unqualified
  // name in the class finds before a global one: a class deriving from ControllerProperties sees
  // its `TimePoint`.
  void addInheritedNames(ScopeNames& names, const std::map<std::string, ClassBases>& bases)
  {
    // The base's key: looked up from the class's enclosing scope outwards, as C++ finds it.
    auto keyOf = [&](const std::string& base, std::string scope) -> std::string
    {
      std::string written = base.rfind("::", 0) == 0 ? base.substr(2) : base;
      while (true)
      {
        std::string key = scope + written + "::";
        if (names.count(key) || bases.count(key))
          return key;
        if (scope.empty())
          return "";
        // "A::B::" -> "A::", "A::" (or an anonymous namespace's "::") -> "".
        size_t cut = scope.size() > 2 ? scope.rfind("::", scope.size() - 3) : std::string::npos;
        scope = cut == std::string::npos ? std::string() : scope.substr(0, cut + 2);
      }
    };
    std::map<std::string, std::set<std::string>> inherited;
    std::set<std::string> visited;
    std::function<void(const std::string&, std::set<std::string>&)> gather = [&](const std::string& key, std::set<std::string>& into)
    {
      auto it = bases.find(key);
      if (it == bases.end() || !visited.insert(key).second)
        return;
      for (const std::string& base : it->second.bases)
      {
        std::string baseKey = keyOf(base, it->second.enclosing);
        if (baseKey.empty())
          continue;
        auto own = names.find(baseKey);
        if (own != names.end())
          into.insert(own->second.begin(), own->second.end());
        gather(baseKey, into);
      }
    };
    for (const auto& [key, entry] : bases)
    {
      visited.clear();
      gather(key, inherited[key]);
    }
    for (auto& [key, extra] : inherited)
      names[key].insert(extra.begin(), extra.end());
  }

  // --- std::variant: typed unions (`union enum`, design.md 8.5) ---

