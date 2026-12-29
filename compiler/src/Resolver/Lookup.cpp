// GlobalScope::Impl, phase 2, lookup (its declarations in Lookup.hpp, part of GlobalScopeImpl.hpp): a translation unit
// of its own since 2026-11-05 (resolver.cpp split, stage 2), moved without a change.
#include "GlobalScopeImpl.hpp"

auto GlobalScope::Impl::declaredBefore(const Decl* a, const Decl* b) -> bool
{
  uint32_t fa = a && a->file ? a->file->index : 0, fb = b && b->file ? b->file->index : 0;
  if (fa != fb)
    return fa < fb;
  return (a ? a->token : 0) < (b ? b->token : 0);
}

auto GlobalScope::Impl::constantSpelling(const Decl* d) -> std::vector<std::string>
{
  std::vector<std::string> out;
  if (d->kind != NodeKind::VariableDecl || (d->flags & DF_Typedef) || !d->file->tokens || static_cast<const VariableDecl*>(d)->name.parts.size() != 1)
    return std::vector<std::string>{};
  const std::vector<Token>& tokens = *d->file->tokens;
  uint32_t own = static_cast<const VariableDecl*>(d)->name.last().symbol;
  bool constant = false;
  int depth = 0;
  std::string buffer;
  for (uint32_t t = d->token; t < tokens.size(); ++t)
  {
    const Token& token = tokens[t];
    if (token.getKind() == TokenKind::End || (token.getKind() == TokenKind::Identifier && token.id != own) || (depth == 0 && token.is(P::Comma)))
      return std::vector<std::string>{};
    constant = constant || token.is(Kw::const_) || token.is(Kw::constexpr_);
    depth += token.is(P::LParen) || token.is(P::LBracket) || token.is(P::LBrace);
    depth -= token.is(P::RParen) || token.is(P::RBracket) || token.is(P::RBrace);
    if (depth == 0 && token.is(P::Semi))
    {
      // (an imported header's macro constant of an int's value, `const int TRUE = 1;` from windef.h, is spelled as
      // a program's `const auto TRUE = 1;` would be, which is its type: the converted AllowWindowsPlatformTypes.h's)
      if (constant && d->file->isImported && out.size() >= 5 && out[0] == "const" && out[1] == "int" && out[3] == "=")
      {
        bool intLiteral = true;
        for (size_t k = 4; k < out.size(); ++k)
          intLiteral = intLiteral && (out[k] == "(" || out[k] == ")" || out[k] == "-" ||
                                      (!out[k].empty() && isdigit((unsigned char)out[k][0]) && out[k].find_first_not_of("0123456789") == std::string::npos));
        if (intLiteral)
          out[1] = "auto";
      }
      return constant ? out : std::vector<std::string>{};
    }
    out.push_back(std::string(tokenSpelling(d->file->text, token, buffer)));
  }
  return std::vector<std::string>{};
}

auto GlobalScope::Impl::programScopes() -> std::vector<Scope*>
{
  std::vector<Scope*> scopes{&root};
  scopes.insert(scopes.end(), namespaces.begin(), namespaces.end());
  for (const auto& [file, own] : privateScopes)
    scopes.push_back(own);
  for (const auto& [file, own] : namespacePrivateScopes)
    scopes.push_back(own);
  for (const auto& [audience, own] : audienceScopes)
    scopes.push_back(own);
  return scopes;
}

auto GlobalScope::Impl::namePieces(const std::vector<Scope*>& scopes) -> std::vector<NamePiece>
{
  std::vector<NamePiece> pieces;
  for (Scope* s : scopes)
  {
    size_t names = 0;
    for (uint32_t i = 0; i < s->shardCount; ++i)
      names += s->shards[i].map.size();
    // (about 128 names each: a thread takes hundreds of pieces, and none is long)
    const uint32_t step = uint32_t(std::clamp<size_t>(size_t(s->shardCount) * 128 / std::max<size_t>(names, 1), 1, s->shardCount));
    for (uint32_t i = 0; i < s->shardCount; i += step)
      pieces.push_back({s, i, std::min(i + step, s->shardCount)});
  }
  return pieces;
}

auto GlobalScope::Impl::putInOrder(std::vector<Entry>& entries) -> void
{
  if (entries.size() > 1)
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b)
    {
      const bool last = isClassSpecialization(b.decl);
      return isClassSpecialization(a.decl) != last ? last : declaredBefore(a.decl, b.decl);
    });
}

auto GlobalScope::Impl::linkName(NameLinks& links, Scope* scope, uint32_t symbol, const std::vector<Entry>& entries) -> void
{
  if (entries.size() > 1 && scope->kind == ScopeKind::Namespace)
  {
    // `extern T name;` and `T name;` in one namespace are one variable: the declaration's
    // definition is the other (definitionOf), so that both name one global and the
    // declaration is not taken for a C library's variable. So is one written `extern T name =
    // value;`, a definition as in C++ (OpenTTD's `extern const TileTypeProcs _tile_type_water_procs
    // = {...};`: until 2026-12-05 the declaration beside it was a C library's variable, and
    // clang refused a module that had both).
    VariableDecl* definition = nullptr;
    for (const Entry& e : entries)
      if (!definition && e.decl && e.decl->kind == NodeKind::VariableDecl &&
          (!(e.decl->flags & DF_Extern) || static_cast<VariableDecl*>(e.decl)->init))
        definition = static_cast<VariableDecl*>(e.decl);
    if (definition)
      for (const Entry& e : entries)
      {
        if (!e.decl || e.decl == definition || e.decl->kind != NodeKind::VariableDecl)
          continue;
        // One constant written alike in two files (`const auto M_PI_F = 3.1415927f;` of two libraries' macros) is one
        // variable too, the first's (topLevelClashes: a second one that is not alike is an error). Until 2026-12-22 a module
        // whose code read both defined it twice, which LLVM refused.
        bool same = (e.decl->flags & DF_Extern) && !static_cast<VariableDecl*>(e.decl)->init;
        if (std::vector<std::string> written; !same && !(written = constantSpelling(e.decl)).empty())
          same = written == constantSpelling(definition);
        if (same)
          links.definitions.push_back({e.decl, definition});
      }
    // `extern "C" TValue* index2addr(lua_State*, int);` then `TValue* index2addr(...) {...}`:
    // a later declaration of a function declared extern "C" with the same parameter types
    // (finishIndex compares them) is that function, with its C linkage (as C++ has it). So is
    // an earlier one: `double trio_nan();` then `extern "C" double trio_nan() {...}` (trio
    // converted as C, where nothing has a linkage) is one function, C's, where C++ calls two
    // linkages of one function ill-formed ([dcl.link]/5); calls to the prototype named a
    // mangled function nothing defined.
    for (const Entry& c : entries)
      if (c.decl && c.decl->kind == NodeKind::FunctionDecl && (c.decl->flags & DF_ExternC))
        for (const Entry& e : entries)
          if (e.decl && e.decl != c.decl && e.decl->kind == NodeKind::FunctionDecl && !(e.decl->flags & DF_ExternC) &&
              e.decl->templateParams.empty() &&
              static_cast<FunctionDecl*>(e.decl)->params.size() == static_cast<FunctionDecl*>(c.decl)->params.size())
            links.redeclarations.push_back({static_cast<FunctionDecl*>(c.decl), static_cast<FunctionDecl*>(e.decl)});
  }
  if (scope->kind == ScopeKind::Namespace)
    for (const Entry& e : entries)
      if (e.decl && e.decl->kind == NodeKind::FunctionDecl && e.decl->templateParams.empty() && isCFunction(static_cast<FunctionDecl*>(e.decl)))
        links.cFunctions.push_back({symbol, static_cast<FunctionDecl*>(e.decl)});
  if (scope->kind == ScopeKind::Namespace && std::any_of(entries.begin(), entries.end(), [](const Entry& e)
      { return e.decl && e.decl->kind == NodeKind::VariableDecl && (e.decl->flags & DF_ExternC) && !(e.decl->flags & DF_Typedef); }))
    for (const Entry& e : entries)
      if (e.decl && e.decl->kind == NodeKind::VariableDecl)
        links.cVariables.push_back({symbol, static_cast<VariableDecl*>(e.decl)});
  // A class template's specialisations among them: its instances may be one (resolveSpecialization).
  if (std::any_of(entries.begin(), entries.end(), [](const Entry& e)
                  { return e.decl && e.decl->kind == NodeKind::ClassDecl && (e.decl->flags & DF_Specialization); }))
    for (const Entry& e : entries)
      if (e.decl && e.decl->kind == NodeKind::ClassDecl && !(e.decl->flags & DF_Specialization))
        std::atomic_ref(e.decl->attributes).fetch_or(ATTR_Specialized, std::memory_order_relaxed);
}

auto GlobalScope::Impl::takeLinks(const NameLinks& links) -> void
{
  for (auto [declaration, definition] : links.definitions)
    variableDefinitions[declaration] = definition;
  externCRedeclarations.insert(externCRedeclarations.end(), links.redeclarations.begin(), links.redeclarations.end());
}

auto GlobalScope::Impl::takeCNames(const std::vector<const NameLinks*>& parts) -> void
{
  // (Only the names with several declarations: the C headers that a program imports have tens of thousands of functions, nearly each
  // declared once.)
  auto take = [&](auto list, auto& table)
  {
    std::vector<uint8_t> declared(symbols.size()); // each name's declarations, 2 for more
    for (const NameLinks* links : parts)
      for (const auto& [symbol, d] : links->*list)
        declared[symbol] = std::min(declared[symbol] + 1, 2);
    for (const NameLinks* links : parts)
      for (const auto& [symbol, d] : links->*list)
        if (declared[symbol] > 1)
          table[symbol].push_back(d);
    for (auto& [symbol, declarations] : table)
      std::sort(declarations.begin(), declarations.end(), declaredBefore);
  };
  take(&NameLinks::cFunctions, cFunctions);
  take(&NameLinks::cVariables, cVariables);
}

auto GlobalScope::Impl::linkCVariables() -> void
{
  std::vector<std::pair<VariableDecl*, VariableDecl*>> twice; // a second definition and the first one
  for (auto& [symbol, declarations] : cVariables)
  {
    auto declares = [](const VariableDecl* v) { return (v->flags & DF_Extern) && !v->init; };
    VariableDecl* definition = nullptr;
    for (VariableDecl* v : declarations)
    {
      // (a C header's constant, a macro's or a `static const int limit = 8;`, is each C file's own and no symbol)
      if (declares(v) || (v->flags & (DF_Static | DF_Typedef)) || (v->file && v->file->isImported))
        continue;
      if (!definition)
        definition = v;
      else if (lexicalScopeOf(v) == lexicalScopeOf(definition))
        ; // (topLevelClashes')
      else if (std::vector<std::string> written = constantSpelling(v); !written.empty() && written == constantSpelling(definition))
        variableDefinitions[v] = definition; // one constant written alike in two places (as linkName links)
      else if (!v->when && !definition->when)
        twice.push_back({v, definition});
    }
    if (definition)
      for (VariableDecl* v : declarations)
        if (declares(v) && !(v->flags & DF_Typedef))
          variableDefinitions.emplace(v, definition);
  }
  cVariables.clear();
  std::sort(twice.begin(), twice.end(), [](const auto& a, const auto& b) { return declaredBefore(a.first, b.first); });
  for (auto& [v, first] : twice)
    reportCheckerError(v->file, v->token, "the C variable " + std::string(symbols.name(v->name.last().symbol)) + " is defined twice (first at " +
                                              placeFrom(v->file, first->file, first->token) + ")");
}

auto GlobalScope::Impl::redeclaresC(FunctionDecl* c, FunctionDecl* e) -> bool
{
  const Ty* ct = declaredTypeOf(c, nullptr, 0);
  const Ty* et = declaredTypeOf(e, nullptr, 0);
  if (!ct || !et || !ct->isKnown() || ct->kind != TyKind::Function || et->kind != TyKind::Function || ct->args.size() != et->args.size())
    return false;
  for (size_t i = 0; i < ct->args.size(); ++i)
    if (types.unqualified(ct->args[i]) != types.unqualified(et->args[i]))
      return false;
  return true;
}

auto GlobalScope::Impl::redeclaredC() -> bool
{
  bool any = false;
  for (auto& [c, e] : externCRedeclarations)
    any = any || redeclaresC(c, e);
  externCRedeclarations.clear();
  return any;
}

auto GlobalScope::Impl::linkCFunctions() -> void
{
  // (with those that a declaration beside them gives C's linkage)
  for (auto& [c, e] : externCRedeclarations)
    if (auto it = cFunctions.find(functionSymbol(e->name)); it != cFunctions.end() && (e->flags & DF_ExternC))
      it->second.push_back(e);
  std::vector<std::pair<FunctionDecl*, FunctionDecl*>> twice; // a second definition and the first one
  for (auto& [symbol, declarations] : cFunctions)
  {
    std::vector<FunctionDecl*> definitions;
    for (FunctionDecl* f : declarations)
      if (f->body && !(f->file && f->file->isImported)) // (a C header's inline function is each C file's own)
        definitions.push_back(f);
    if (definitions.empty())
      continue;
    std::sort(definitions.begin(), definitions.end(), declaredBefore);
    FunctionDecl* first = definitions.front();
    for (FunctionDecl* f : definitions)
      if (homeScope(f) != homeScope(first) && !f->when && !first->when && !f->weak) // (in one scope: topLevelClashes')
        twice.push_back({f, first});
    for (FunctionDecl* f : declarations)
      if (!f->body && outer->definitionOf(f) == f)
        cDefinitions.emplace(f, first);
  }
  std::sort(twice.begin(), twice.end(), [](const auto& a, const auto& b) { return declaredBefore(a.first, b.first); });
  twice.erase(std::unique(twice.begin(), twice.end()), twice.end());
  for (auto& [f, first] : twice)
    reportCheckerError(f->file, f->token, "the C function " + std::string(symbols.name(functionSymbol(f->name))) + " is defined twice (first at " +
                                              placeFrom(f->file, first->file, first->token) + ")");
}

auto GlobalScope::Impl::sortRelations(Scope* scope) -> void
{
  std::stable_sort(scope->usingDirectives.begin(), scope->usingDirectives.end(), declaredBefore);
  std::stable_sort(scope->usingEnums.begin(), scope->usingEnums.end(), declaredBefore);
  std::stable_sort(scope->outOfLineMembers.begin(), scope->outOfLineMembers.end(), declaredBefore);
  // A namespace's inline namespaces in the order of their names, which no two share (one reopened in several files is one
  // scope, owned by whichever of its declarations the index reached first): the order a lookup merges what they declare
  // in (withInlineNamespaces), the overload set's and the declaration an ambiguity names. Until 2026-12-13 they were in
  // the order the index's threads reached them, and the error named another declaration from one run to the next
  // (Blender's sculpt brushes, each file's `LocalData` in an inline namespace of its own: 87 errors;
  // kpp/inline_namespaces_ambiguity_names_the_same_declarations_at_every_run).
  std::sort(scope->inlineScopes.begin(), scope->inlineScopes.end(),
            [&](const Scope* a, const Scope* b) { return symbols.name(a->name) < symbols.name(b->name); });
}

auto GlobalScope::Impl::sortEntries(const std::vector<Scope*>& scopes) -> void
{
  auto ofName = [&](NameLinks& links, Scope* scope, uint32_t symbol, std::vector<Entry>& entries)
  {
    putInOrder(entries);
    linkName(links, scope, symbol, entries);
  };
  for (const NameLinks& links : walkScopes<NameLinks>(scopes, 1, false, ofName, [&](NameLinks&, Scope* scope) { sortRelations(scope); }))
    takeLinks(links);
}

auto GlobalScope::Impl::sortAdded(const std::vector<std::pair<Scope*, uint32_t>>& added, const std::vector<FunctionDecl*>& attached) -> void
{
  std::vector<std::pair<Scope*, uint32_t>> names = added;
  std::sort(names.begin(), names.end()); // (each name once: what sorting one does, no other's order changes)
  names.erase(std::unique(names.begin(), names.end()), names.end());
  std::vector<Scope*> scopes;
  NameLinks links;
  for (auto [scope, symbol] : names)
  {
    Scope::Shard& shard = scope->shardFor(symbol);
    if (auto it = shard.map.find(symbol); it != shard.map.end())
    {
      putInOrder(it->second);
      linkName(links, scope, symbol, it->second);
      noteNameEdited(symbol);
    }
    scopes.push_back(scope);
  }
  takeLinks(links);
  for (FunctionDecl* f : attached)
    if (auto it = outOfLineScope.find(f); it != outOfLineScope.end())
      scopes.push_back(it->second);
  std::sort(scopes.begin(), scopes.end());
  scopes.erase(std::unique(scopes.begin(), scopes.end()), scopes.end());
  for (Scope* scope : scopes)
    sortRelations(scope);
}

auto GlobalScope::Impl::pick(const std::vector<Entry>& entries) -> Entry
{
  for (const Entry& e : entries)
    if (e.scope)
      return e; // (a class template's before its specializations': isClassSpecialization)
  return entries[0];
}

auto GlobalScope::Impl::namesNumberType(const QualifiedName& name, Scope* context, const LocalStack* locals) -> bool
{
  if (converting || !name.alone() || name.parts[0].hasTemplateArgs || name.parts[0].special != 0 || !isKppNumberName(name.parts[0].symbol))
    return false;
  const ParsedFile* file = privateFileFor(context, locals);
  return !file || !file->isImported;
}

auto GlobalScope::Impl::privateFileFor(Scope* context, const LocalStack* locals) -> const ParsedFile*
{
  if (locals && locals->writtenIn)
    return locals->writtenIn;
  const ParsedFile* file = nullptr;
  for (Scope* s = context; !file && s; s = s->parent)
    if (s->privateTo)
      file = s->privateTo;
    else if (s->owner && s->owner->kind != NodeKind::NamespaceDecl)
      file = s->owner->file;
  return file;
}

auto GlobalScope::Impl::privateScopeFor(Scope* context, const LocalStack* locals) -> Scope*
{
  const ParsedFile* file = privateFileFor(context, locals);
  return file ? file->privateScope : nullptr;
}

auto GlobalScope::Impl::filePrivateScopeIn(const ParsedFile* file, Scope* s) -> Scope*
{
  if (!file || !s)
    return nullptr;
  if (file->privateScope && file->privateScope->parent == s)
    return file->privateScope;
  for (auto& [ns, own] : file->namespacePrivateScopes)
    if (ns == s)
      return own;
  return nullptr;
}

auto GlobalScope::Impl::viewOf(const ParsedFile& file, Scope* s) -> Scope*
{
  if (file.privateScope && file.privateScope->parent == s)
    return file.privateScope;
  for (auto& [ns, view] : file.namespaceViews)
    if (ns == s)
      return view;
  return nullptr;
}

auto GlobalScope::Impl::namespaceViewMade(ParsedFile& file, Scope* s) -> Scope*
{
  if (Scope* made = viewOf(file, s))
    return made;
  Scope* view = new Scope(ScopeKind::Namespace, s, nullptr, 1); // (no owner, as the file's view of the global scope)
  view->privateTo = &file;
  file.namespaceViews.push_back({s, view});
  return view;
}

auto GlobalScope::Impl::declaredIn(Decl* d, Scope* s) -> void
{
  if (!s->owner)
    return;
  d->parent = s->owner;
  if (s->kind == ScopeKind::Namespace && d->file)
    namespaceViewMade(*d->file, s);
}

auto GlobalScope::Impl::namespacePrivateScopeMade(ParsedFile& file, Scope* s) -> Scope*
{
  if (Scope* own = filePrivateScopeIn(&file, s))
    return own;
  Scope* own = namespaceViewMade(file, s);
  file.namespacePrivateScopes.push_back({s, own});
  anyNamespacePrivate.store(true, std::memory_order_relaxed);
  {
    std::lock_guard lock(deferredMutex);
    namespacePrivateScopes.push_back({&file, own});
  }
  linkInlinePrivate(file, own);
  return own;
}

auto GlobalScope::Impl::joinOwnNames() -> void
{
  auto isTag = [](const Entry& e) { return e.decl && (e.decl->kind == NodeKind::ClassDecl || e.decl->kind == NodeKind::EnumDecl); };
  // (what a tag is beside: a function, a variable or an enumerator, or a using-declaration of one)
  auto isOther = [](const Entry& e)
  {
    return e.decl && (e.decl->kind == NodeKind::FunctionDecl || e.decl->kind == NodeKind::UsingNameDecl || e.decl->kind == NodeKind::EnumeratorDecl ||
                      (e.decl->kind == NodeKind::VariableDecl && !(e.decl->flags & DF_Typedef)));
  };
  auto isFunction = [](const Entry& e) { return e.decl && (e.decl->kind == NodeKind::FunctionDecl || e.decl->kind == NodeKind::UsingNameDecl); };
  for (const auto* scopes : {&privateScopes, &namespacePrivateScopes})
    for (const auto& [file, own] : *scopes)
      for (uint32_t i = 0; i < own->shardCount; ++i)
        for (auto& [symbol, entries] : own->shards[i].map)
        {
          const std::vector<Entry>* around = own->parent->find(symbol);
          if (std::any_of(entries.begin(), entries.end(), isFunction))
          {
            std::vector<Entry>& all = ownFunctions[{own->parent, symbol}];
            if (all.empty() && around)
              std::copy_if(around->begin(), around->end(), std::back_inserter(all), isFunction);
            std::copy_if(entries.begin(), entries.end(), std::back_inserter(all), isFunction);
          }
          if (!around)
            continue;
          const bool tag = std::any_of(entries.begin(), entries.end(), isTag), other = std::any_of(entries.begin(), entries.end(), isOther);
          if (tag != other)
            for (const Entry& e : *around)
              if (tag ? isOther(e) : isTag(e))
                addEntry(entries, e);
        }
}

auto GlobalScope::Impl::linkInlinePrivate(ParsedFile& file, Scope* own) -> void
{
  // A named inline namespace's names are the enclosing namespace's too (Scope::inlineScopes), and so are a file's private
  // ones there for that file: its private scope is an inline scope of the file's private scope in the enclosing
  // namespace (made for it, empty or not). Blender keeps a source file's statics in `inline namespace clay_cc { ... }`
  // inside blender::ed::sculpt_paint::brushes, whose do_clay_brush, outside it, calls them. (Not one in the global
  // namespace's or a scoped library's inline namespace: the file's top-level private scope is indexFile's.)
  Scope* s = own->parent;
  Scope* around = s ? s->parent : nullptr;
  if (!around || around == &root || around->library || around->kind != ScopeKind::Namespace || around->privateTo)
    return;
  {
    std::lock_guard lock(around->shards[0].mutex); // (the indexer's lock of inlineScopes)
    if (std::find(around->inlineScopes.begin(), around->inlineScopes.end(), s) == around->inlineScopes.end())
      return;
  }
  Scope* aroundOwn = namespacePrivateScopeMade(file, around);
  if (std::find(aroundOwn->inlineScopes.begin(), aroundOwn->inlineScopes.end(), own) == aroundOwn->inlineScopes.end())
    aroundOwn->inlineScopes.push_back(own);
}

auto GlobalScope::Impl::audienceOf(const ParsedFile& file) -> const Audience*
{
  // A library's files are one audience, the program's another; a file's package is its directory, in those around it
  // up to its root's, each its root's name and the path under it (`src`, `src/entity`, `src/entity/inserter`), each of one
  // library and one root's directory: a library's root and the program's of one name are two packages.
  std::string library = libraryOfFile(&file);
  std::lock_guard lock(audienceMutex);
  std::unique_ptr<Audience>& made = libraryAudiences[library];
  if (!made)
  {
    made = std::make_unique<Audience>();
    made->library = true;
    made->name = library;
  }
  const Audience* wider = made.get();
  if (file.package.empty())
    return wider;
  for (size_t from = 0;;)
  {
    size_t slash = file.package.find('/', from);
    std::string path = file.package.substr(0, slash);
    std::unique_ptr<Audience>& package = packageAudiences[{library, file.packageRoot, path}];
    if (!package)
    {
      package = std::make_unique<Audience>();
      package->name = path;
      package->root = file.packageRoot;
      package->wider = wider;
    }
    wider = package.get();
    if (slash == std::string::npos)
      return wider;
    from = slash + 1;
  }
}

auto GlobalScope::Impl::audienceScopeMade(const Audience* a, Scope* s) -> Scope*
{
  std::lock_guard lock(audienceMutex);
  if (Scope* own = a->scopeIn(s))
    return own;
  Scope* own = new Scope(ScopeKind::Namespace, s, nullptr, 8); // (no owner, as a file's private scope)
  own->audience = a;
  const_cast<Audience*>(a)->scopes.push_back({s, own});
  audienceScopes.push_back({a, own});
  anyAudience.store(true, std::memory_order_relaxed);
  return own;
}

auto GlobalScope::Impl::linkInlineAudience(const Audience* a, Scope* own) -> void
{
  // A named inline namespace's names are the enclosing namespace's too (Scope::inlineScopes), and so are an audience's
  // there for its files, as a file's private ones are (linkInlinePrivate).
  Scope* s = own->parent;
  Scope* around = s ? s->parent : nullptr;
  if (a->listIn || !around || around->kind != ScopeKind::Namespace || around->privateTo || around->audience)
    return;
  {
    std::lock_guard lock(around->shards[0].mutex); // (the indexer's lock of inlineScopes)
    if (std::find(around->inlineScopes.begin(), around->inlineScopes.end(), s) == around->inlineScopes.end())
      return;
  }
  Scope* aroundOwn = audienceScopeMade(a, around);
  std::lock_guard lock(audienceMutex);
  if (std::find(aroundOwn->inlineScopes.begin(), aroundOwn->inlineScopes.end(), own) == aroundOwn->inlineScopes.end())
    aroundOwn->inlineScopes.push_back(own);
}

auto GlobalScope::Impl::audienceOfDecl(const Decl* d) -> const Audience*
{
  if (!d || !d->audience || !d->file || !d->file->audience)
    return nullptr;
  if (d->audience == AUDIENCE_List)
    return d->audienceList && d->audienceList <= d->file->audienceLists.size() ? d->file->audienceLists[d->audienceList - 1].audience : nullptr;
  const Audience* a = d->file->audience;
  if (d->audience == AUDIENCE_Library)
    while (a->wider)
      a = a->wider;
  return a;
}

auto GlobalScope::Impl::audienceHiding(uint32_t symbol, const ParsedFile* from, Scope* s, const EntriesTest& only) -> const Audience*
{
  if (!anyAudience.load(std::memory_order_relaxed) || !s)
    return nullptr;
  const Audience* found = nullptr;
  for (auto& [a, own] : audienceScopes)
    if (const std::vector<Entry>* names = own->parent == s ? own->find(symbol) : nullptr;
        names && !(from && a->holds(from->audience)) && (!found || a->shown() < found->shown()) && (!only || only(*names)))
      found = a;
  return found;
}

auto GlobalScope::Impl::hiddenBy(uint32_t symbol, const ParsedFile* file, Scope* scope, Scope* in, const EntriesTest& only) -> std::string
{
  if (converting)
    return {}; // (a conversion shows no error, and nearly every source file has private names: markOwnNames)
  std::vector<Scope*> namespaces;
  if (in)
    namespaces.push_back(in);
  for (Scope* s = in ? nullptr : scope; s; s = s->parent)
    if (s->kind == ScopeKind::Namespace && !s->privateTo && !s->audience)
      namespaces.push_back(s);
  if (namespaces.empty())
    namespaces.push_back(&root);
  for (Scope* s : namespaces)
    if (const ParsedFile* owner = filePrivateTo(symbol, file, s, only))
      return owner->path;
  for (Scope* s : namespaces)
    if (const Audience* theirs = audienceHiding(symbol, file, s, only))
      return theirs->shown();
  return {};
}

auto GlobalScope::Impl::filePrivateTo(uint32_t symbol, const ParsedFile* from, Scope* s, const EntriesTest& only) -> const ParsedFile*
{
  const auto declares = [&](Scope* own) {
    const std::vector<Entry>* names = own->find(symbol);
    return names && (!only || only(*names));
  };
  if (s && s != &root && !s->library)
  {
    for (auto& [file, own] : namespacePrivateScopes)
      if (file != from && own->parent == s && declares(own))
        return file;
    return nullptr;
  }
  for (auto& [file, own] : privateScopes)
    if (file != from && declares(own))
      return file;
  return nullptr;
}

// The implicit `super` of a class that is no template and in none: in a template the class's scope is where its parameters
// are, which the base clause names too, and the walker reports a name there that the class's own scope finds otherwise
// (Walker::checkSuperNamesItsBase). A full specialization (`template<> class TVector<FReal, 3> : public Math::TVector<FReal>`)
// has no parameters: it is a class as any other, and its base clause's `FReal` is the one around it, never the base's member.
auto GlobalScope::Impl::implicitSuperOutsideTemplates(const Decl* d) -> bool
{
  if (!d || d->kind != NodeKind::UsingAliasDecl || !(d->flags & DF_Implicit) || static_cast<const UsingAliasDecl*>(d)->name != symSuper || !d->parent ||
      d->parent->kind != NodeKind::ClassDecl)
    return false;
  for (const Decl* p = d->parent; p; p = p->parent)
    if (!p->templateParams.empty() || (p->kind == NodeKind::ClassDecl && !static_cast<const ClassDecl*>(p)->instanceParams.empty()))
      return false;
  return true;
}

auto GlobalScope::Impl::lexicalScopeOf(Decl* d) -> Scope*
{
  // A class's implicit `super` (the parser's `using super = FirstBase;`) names its first base as the base clause does, from
  // where the class is ([class.derived] 2: never one of the class's own members, nor of its bases): its type is the base
  // clause's own node. Seen from the class's scope, `struct D : B { struct B {}; }` had super D::B, silently, and a base
  // named like a member of another base (abseil's `struct minute_tag : second_tag, cctz::detail::minute_tag`) was
  // "ambiguous" in its super alone. (In a template, implicitSuperOutsideTemplates.)
  if (implicitSuperOutsideTemplates(d))
    return lexicalScopeOf(d->parent);
  // A declaration in a namespace's block is in its file's view of the namespace, a top-level one in its file's view of the
  // global scope (a scoped library's file: of the library's namespace, design.md 16): the file's private names first (design.md
  // 15), whichever file's code asks, also where the file has none, and another file, which asks first, has.
  Decl* inside = d;
  for (Decl* p = d ? d->parent : nullptr; p; inside = p, p = p->parent)
    // What a member function defined outside its class declares, its parameters too, is in the class ([basic.lookup.unqual]
    // 7): `using Cell = Inner;` in `i32 Holder::size() {...}` is of Holder's Inner. Its template parameters are written before
    // the class's name. Until 2026-12-22 it was in the namespace the definition is written in: a using-declaration in such a
    // body brought the namespace's functions of the name, silently, where the class declares its own.
    if (p->kind == NodeKind::FunctionDecl && inside->kind != NodeKind::TemplateParamDecl)
    {
      if (Scope* cls = classAroundCode(static_cast<FunctionDecl*>(p)))
        return cls;
    }
    // (as is what a lambda in a static member's initializer outside the class declares, `i32 Holder::size = [] {...}();`)
    else if (p->kind == NodeKind::VariableDecl && inside->kind != NodeKind::TemplateParamDecl)
    {
      if (Scope* cls = classAroundInitializer(static_cast<VariableDecl*>(p)))
        return cls;
    }
    else if (p->ownScope)
    {
      auto* ns = p->kind == NodeKind::NamespaceDecl ? static_cast<NamespaceDecl*>(p) : nullptr;
      if (!ns || !ns->view)
        return p->ownScope;
      // One defined outside its namespace (`template <> struct std::Hash<Item> {...}`, `i32 geometry::area() {...}`) has the
      // namespace's first block for its parent, which another file may have written (declaredIn).
      Scope* view = d->file && d->file != p->file ? viewOf(*d->file, p->ownScope) : nullptr;
      return view ? view : ns->view;
    }
  return d && d->file && d->file->privateScope ? d->file->privateScope : &root;
}

auto GlobalScope::Impl::lookupAt(Scope* lexical, uint32_t symbol, Lookup& out, int depth, bool withUsing) -> bool
{
  if (!lexical)
    return false;
  if (lookupInScope(lexical, symbol, out, depth, withUsing))
    return true;
  if (!lexical->privateTo || !lexical->parent)
    return false;
  out = Lookup();
  return lookupInScope(lexical->parent, symbol, out, depth, withUsing);
}

auto GlobalScope::Impl::audienceHome(const Decl* d) -> Scope*
{
  const Audience* a = audienceOfDecl(d);
  if (!a)
    return nullptr;
  Scope* ns = d->parent && d->parent->kind == NodeKind::NamespaceDecl && d->parent->ownScope ? d->parent->ownScope : &root;
  return a->scopeIn(ns);
}

auto GlobalScope::Impl::lookupAtDeclaration(Decl* d, uint32_t symbol, Lookup& out, int depth, bool withUsing) -> bool
{
  if (Scope* home = audienceHome(d))
  {
    if (lookupInScope(home, symbol, out, depth, withUsing))
      return true;
    out = Lookup();
  }
  return lookupAt(lexicalScopeOf(d), symbol, out, depth, withUsing);
}

auto GlobalScope::Impl::specializationsToTheirAudience() -> void
{
  auto specialization = [](const Decl* d)
  {
    if (!d || d->filePrivate || d->audience)
      return false;
    if (d->kind == NodeKind::DeductionGuideDecl || (d->flags & DF_Specialization))
      return true;
    return (d->kind == NodeKind::FunctionDecl && !static_cast<const FunctionDecl*>(d)->name.empty() &&
            static_cast<const FunctionDecl*>(d)->name.last().hasTemplateArgs) ||
           (d->kind == NodeKind::VariableDecl && !static_cast<const VariableDecl*>(d)->name.empty() &&
            static_cast<const VariableDecl*>(d)->name.last().hasTemplateArgs);
  };
  auto primary = [&](const Entry& e) { return e.decl && !e.decl->templateParams.empty() && !specialization(e.decl) && !(e.decl->flags & DF_Specialization); };
  // (what to move, collected first: a scope's map is not changed while it is read)
  struct Move
  {
    Scope* from;
    Scope* to;
    uint32_t symbol;
    Entry entry;
  };
  std::vector<Move> moves;
  for (auto& [audience, own] : audienceScopes)
  {
    Scope* ns = own->parent;
    for (uint32_t i = 0; ns && i < own->shardCount; ++i)
      for (const auto& [symbol, entries] : own->shards[i].map)
      {
        if (std::none_of(entries.begin(), entries.end(), primary))
          continue;
        const std::vector<Entry>* around = ns->find(symbol);
        if (!around)
          continue;
        for (const Entry& e : *around)
        {
          if (!specialization(e.decl) || !e.decl->file || !audience->holds(e.decl->file->audience))
            continue;
          // (the template its file sees of the name: one of a narrower audience than this one's, or its file's own, is its)
          bool nearer = false;
          for (const Audience* a = e.decl->file->audience; a && a != audience; a = a->wider)
            if (Scope* theirs = a->scopeIn(ns); theirs && theirs->find(symbol))
              nearer = true;
          if (Scope* mine = filePrivateScopeIn(e.decl->file, ns); mine && mine->find(symbol))
            nearer = true;
          if (nearer)
            continue;
          if (!audience->library && e.decl->file->audience != audience)
            reportCheckerError(e.decl->file, e.decl->token,
                               "'" + std::string(symbols.name(symbol)) + "' is a template of " + audience->shown() +
                                   ": a specialization of it is written in that package's files, not in a package under it (design.md 15)");
          // (moved all the same: its template is found, and this is its one error)
          moves.push_back({ns, own, symbol, e});
        }
      }
  }
  for (const Move& m : moves)
  {
    Scope::Shard& shard = m.from->shardFor(m.symbol);
    std::vector<Entry>& entries = shard.map[m.symbol];
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const Entry& e) { return e.decl == m.entry.decl && e.scope == m.entry.scope; }),
                  entries.end());
    if (entries.empty())
      shard.map.erase(m.symbol);
    m.to->add(m.symbol, m.entry.decl, m.entry.scope);
    // (named in the IR by its audience, as its template's are: filePrivatePrefix)
    m.entry.decl->audience = m.to->audience->library ? AUDIENCE_Library : AUDIENCE_Package;
  }
}

auto GlobalScope::Impl::specializes(ClassDecl* c, Decl* primary) -> bool
{
  if (!c || c->name.empty() || !primary || primary->kind != NodeKind::ClassDecl || static_cast<ClassDecl*>(primary)->name.empty())
    return false;
  uint32_t symbol = c->name.last().symbol;
  if (static_cast<ClassDecl*>(primary)->name.last().symbol != symbol)
    return false;
  // (one namespace, or a file's view of it: two files' that have no private name of c's are one)
  auto home = [&](Decl* d)
  {
    Scope* s = lexicalScopeOf(d);
    return s->privateTo && !s->find(symbol) ? s->parent : s;
  };
  if (home(c) == home(primary) && !audienceHome(c) && !audienceHome(primary)) // (a package's or a library's names: those, wherever their files look from)
    return true;
  // (beyond c's file's private names only where they declare none of the name, lookupAt: a file's private template hides the
  // global one its specializations there would otherwise be of)
  Lookup l;
  if (!lookupAtDeclaration(c, symbol, l, 0, false))
    return false;
  if (!l.overloads)
    return l.decl == primary;
  return std::any_of(l.overloads->begin(), l.overloads->end(), [&](const Entry& e) { return e.decl == primary; });
}

auto GlobalScope::Impl::operandScopeOf(Decl* d) -> Scope*
{
  // (until 2026-12-01 the file's private scope for any class of it, so that another file's `item == 3` called that
  // file's private operator==, silently: kpp/private_operators_of_two_files)
  Scope* s = lexicalScopeOf(d);
  return s && s->privateTo && d && !d->filePrivate && s->parent ? s->parent : s;
}

auto GlobalScope::Impl::hideGlobalsRedeclared(std::vector<Entry>& all, Scope* own) -> void
{
  if (!own || !own->parent || all.size() < 2)
    return;
  std::vector<FunctionDecl*> privates;
  for (const Entry& e : all)
    if (e.decl && e.decl->kind == NodeKind::FunctionDecl && e.decl->filePrivate && e.decl->file == own->privateTo)
      privates.push_back(static_cast<FunctionDecl*>(e.decl));
  if (privates.empty())
    return;
  all.erase(std::remove_if(all.begin(), all.end(), [&](const Entry& e) {
              if (!e.decl || e.decl->kind != NodeKind::FunctionDecl || e.decl->filePrivate)
                return false;
              auto* f = static_cast<FunctionDecl*>(e.decl);
              return homeScope(f) == own->parent &&
                     std::any_of(privates.begin(), privates.end(), [&](FunctionDecl* p) { return hidesOfItsParameters(p, f); });
            }),
            all.end());
}

auto GlobalScope::Impl::hidesOfItsParameters(FunctionDecl* narrower, FunctionDecl* wider) -> bool
{
  // (sameFunction takes two definitions of a template for two functions. Until 2026-12-22 nothing hid the wider template, so
  // that each call in the narrower one's file was "ambiguous".)
  return sameFunction(narrower, wider, true) || (!narrower->templateParams.empty() && definesAgain(narrower, wider, nullptr));
}

auto GlobalScope::Impl::withinAudienceOf(const Decl* d, const Decl* g) -> bool
{
  if (d->filePrivate)
    return g->file == d->file;
  const Audience* a = audienceOfDecl(d);
  return !a || a->listIn || (g->file && a->holds(g->file->audience));
}

auto GlobalScope::Impl::audienceLevel(const Scope* s) -> uint8_t
{
  constexpr uint8_t widest = noLevel - 1;
  if (s->privateTo)
    return 0;
  if (!s->audience)
    return widest;
  uint8_t level = widest;
  for (const Audience* a = s->audience; a && level > 1; a = a->wider)
    --level;
  return s->audience->listIn ? noLevel : level;
}

auto GlobalScope::Impl::privateBesideGlobals(const Lookup& l, uint32_t symbol, int depth) -> Lookup
{
  auto onlyFunctions = [](const Lookup& look)
  {
    if (!look.decl || look.decl->kind != NodeKind::FunctionDecl || !look.overloads)
      return false;
    for (const Entry& e : *look.overloads)
      if (!e.decl || e.decl->kind != NodeKind::FunctionDecl)
        return false;
    return true;
  };
  Scope* own = l.foundIn;
  if (!besideWider(l) || !onlyFunctions(l))
    return l;
  // The audiences wider than own's, narrowest first (design.md 15): a file's packages and library, a package's packages
  // around it and its library, in own's namespace; then the namespace's own functions. Each one's functions join those
  // narrower than it, up to one that declares anything else of the name. So do those of each nominated namespace, the
  // narrowest first.
  std::vector<Scope*> levels;
  if ((own->privateTo || own->audience) && own->parent)
  {
    if (anyAudience.load(std::memory_order_relaxed))
      for (const Audience* a = own->privateTo ? own->privateTo->audience : own->audience->wider; a; a = a->wider)
        if (Scope* wider = a->scopeIn(own->parent))
          levels.push_back(wider);
    levels.push_back(own->parent);
  }
  std::vector<Scope*> nominated;
  if (l.nominated)
  {
    std::lock_guard lock(nominatedViewsMutex);
    nominated = *nominatedViews[l.nominated - 1];
  }
  levels.insert(levels.end(), nominated.begin(), nominated.end());
  std::vector<const void*> key{l.overloads};
  std::vector<const std::vector<Entry>*> sets;
  std::vector<Scope*> setLevels; // (sets[i]'s scope)
  bool passed = false;           // the rest of a namespace's levels
  for (Scope* level : levels)
  {
    const bool last = !level->privateTo && !level->audience; // (the namespace itself)
    if (std::exchange(passed, passed && !last))
      continue;
    Lookup look;
    if (!lookupInScope(level, symbol, look, depth + 1, false))
      continue;
    // (a scoped library's `using other::scale;`, a package's `private(package) using other::scale;`: the functions it names.
    // Until 2026-12-22 a package's or a library's joined nothing, so that a file's private function took each call it could,
    // silently)
    look = withNamespaceUsings(look, depth + 1);
    if (!look.decl)
      continue; // (`private(package) using ::scale;` alone, asked for what it names)
    if (!onlyFunctions(look))
    {
      passed = !last;
      continue;
    }
    key.push_back(look.overloads);
    sets.push_back(look.overloads);
    setLevels.push_back(level);
  }
  if (sets.empty())
    return l;
  // (a set made before: its functions, or null where the private ones hide every global one)
  auto with = [&](const std::vector<Entry>* set)
  {
    Lookup out = l;
    if (set)
      out.overloads = set;
    return out;
  };
  {
    std::lock_guard lock(privateBesideGlobalsMutex);
    if (auto it = privateBesideGlobalsSets.find(key); it != privateBesideGlobalsSets.end())
      return with(it->second.get());
  }
  // (outside the lock: it types the functions) All of them, each with the narrowest level that it is found at: one function by two
  // ways, a private using-declaration of the global one, `private using ::price;`, is one candidate.
  std::vector<Entry> all;
  std::vector<AudienceLevel> level;
  std::vector<bool> declared; // whether it is declared at its level, not named there by a using-declaration
  auto add = [&](const Entry& e, const Scope* at)
  {
    const AudienceLevel found{e.decl->audience == AUDIENCE_List ? noLevel : audienceLevel(at), e.decl->filePrivate ? e.decl->file : at->privateTo};
    const size_t i = size_t(std::find_if(all.begin(), all.end(), [&](const Entry& n) { return n.decl == e.decl; }) - all.begin());
    if (i == all.size())
      all.push_back(e), level.push_back(found), declared.push_back(false);
    else if (found.of < level[i].of)
      level[i] = found;
    declared[i] = declared[i] || homeScope(static_cast<FunctionDecl*>(e.decl)) == at;
  };
  // (what the directives alone find is of the levels of its own scopes)
  const bool nominatedAlone = std::find(nominated.begin(), nominated.end(), own) != nominated.end();
  if (!nominatedAlone)
    for (const Entry& e : *l.overloads)
      add(e, own);
  for (size_t i = 0; i < sets.size(); ++i)
    for (const Entry& e : *sets[i])
      add(e, setLevels[i]);
  if (nominatedAlone)
    for (const Entry& e : *l.overloads) // (a list's)
      if (std::none_of(all.begin(), all.end(), [&](const Entry& n) { return n.decl == e.decl; }))
        add(e, own);
  // Each level's functions less those a narrower level declares again with their parameters, as hideGlobalsRedeclared has it for a
  // file's: what a file's private function hides, a package's hides too.
  auto hidden = [&](size_t i)
  {
    if (!declared[i] || level[i].of == noLevel)
      return false;
    for (size_t k = 0; k < all.size(); ++k)
      if (const Decl* n = all[k].decl; level[k].of < level[i].of && (n->filePrivate || n->audience) &&
                                       hidesOfItsParameters(static_cast<FunctionDecl*>(all[k].decl), static_cast<FunctionDecl*>(all[i].decl)))
        return true;
    return false;
  };
  std::vector<bool> out(all.size());
  for (size_t i = 0; i < all.size(); ++i)
    out[i] = hidden(i);
  for (size_t i = all.size(); i-- > 0;)
    if (out[i])
      all.erase(all.begin() + ptrdiff_t(i)), level.erase(level.begin() + ptrdiff_t(i));
  // (l's functions alone, of one audience: null)
  auto sameAs = [](const Entry& a, const Entry& b) { return a.decl == b.decl; };
  const bool alone = std::equal(all.begin(), all.end(), l.overloads->begin(), l.overloads->end(), sameAs) &&
                     std::all_of(level.begin(), level.end(), [&](const AudienceLevel& one) { return one.of == level[0].of || one.of == noLevel; });
  std::lock_guard lock(privateBesideGlobalsMutex);
  std::unique_ptr<std::vector<Entry>>& kept = privateBesideGlobalsSets[key];
  if (!kept && !alone)
  {
    kept = std::make_unique<std::vector<Entry>>(std::move(all));
    privateBesideGlobalsLevels[kept.get()] = std::move(level);
  }
  return with(kept.get());
}

auto GlobalScope::Impl::narrowerThan(const std::vector<Entry>* joined, const Decl* f) -> std::vector<Entry>
{
  std::vector<Entry> narrower;
  if (!joined || !f || f->audience == AUDIENCE_List)
    return narrower;
  std::lock_guard lock(privateBesideGlobalsMutex);
  auto it = privateBesideGlobalsLevels.find(joined);
  if (it == privateBesideGlobalsLevels.end() || it->second.size() != joined->size() || joined->empty())
    return narrower;
  const std::vector<AudienceLevel>& level = it->second;
  // (one not among them, argument-dependent lookup's: as the widest, the namespace's)
  uint8_t of = 0;
  for (const AudienceLevel& one : level)
    if (one.of != noLevel)
      of = std::max(of, one.of);
  bool among = false;
  for (size_t i = 0; i < joined->size(); ++i)
    if ((*joined)[i].decl == f)
    {
      of = among ? std::min(of, level[i].of) : level[i].of; // (one that two using-declarations name)
      among = true;
    }
  if (of == noLevel)
    return narrower; // (a namespace's own beside those its using-declaration names)
  for (size_t i = 0; i < joined->size(); ++i)
  {
    // (a file's private function, or one that its private using-declaration names, beside a global one that the same file declares: the
    // file's own two, of which the better is called, as C++ overloads them; Blender's interface_region_color_picker.cc has both. So are
    // two that one file declares, the narrower named by such a using-declaration: code that sees the one sees the other)
    const Decl* one = (*joined)[i].decl;
    if (level[i].of < of && (one->audience || f->audience || (one->file != f->file && level[i].file != f->file)))
      narrower.push_back((*joined)[i]);
  }
  return narrower;
}

auto GlobalScope::Impl::ofSeveralAudiences(const std::vector<Entry>* functions) -> const std::vector<Entry>*
{
  // (asked for each call: the lock only where two of them are of different audiences)
  auto sameAsFirst = [&](const Entry& e)
  {
    const Decl* first = functions->front().decl;
    return e.decl && first && e.decl->filePrivate == first->filePrivate && e.decl->audience == first->audience;
  };
  if (!functions || functions->empty() || std::all_of(functions->begin(), functions->end(), sameAsFirst))
    return nullptr;
  std::lock_guard lock(privateBesideGlobalsMutex);
  return privateBesideGlobalsLevels.count(functions) ? functions : nullptr;
}

auto GlobalScope::Impl::joinedAudiences(const Lookup& l, uint32_t symbol, int depth) -> const std::vector<Entry>*
{
  if (l.found != Found::Global)
    return nullptr;
  const Lookup named = withNamespaceUsings(l, depth);
  if (besideWider(named))
    if (const Lookup both = privateBesideGlobals(named, symbol, depth); both.overloads != named.overloads)
      return both.overloads;
  return ofSeveralAudiences(named.overloads);
}

auto GlobalScope::Impl::audienceLevels(const std::vector<Entry>* functions) -> std::vector<AudienceLevel>
{
  if (ofSeveralAudiences(functions))
  {
    std::lock_guard lock(privateBesideGlobalsMutex);
    if (auto it = privateBesideGlobalsLevels.find(functions); it != privateBesideGlobalsLevels.end() && it->second.size() == functions->size())
      return it->second;
  }
  return std::vector<AudienceLevel>(functions->size(), AudienceLevel{noLevel});
}

// The type a plain alias stands for, `using X = T;` or `typedef T X;` (none for an alias template): the two are one
// alias as a qualifier, whichever way it is written.
static Type* plainAliasType(Decl* d)
{
  if (d && d->kind == NodeKind::UsingAliasDecl && d->templateParams.empty())
    return static_cast<UsingAliasDecl*>(d)->type;
  if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
    return static_cast<VariableDecl*>(d)->type;
  return nullptr;
}

auto GlobalScope::Impl::parameterOfAlias(Decl* alias, int depth) -> Lookup
{
  if (depth > maxNestedLevels)
    return {};
  for (int hops = 0; alias && hops < 16; ++hops)
  {
    Type* aliased = plainAliasType(alias);
    if (!aliased || aliased->kind != NodeKind::NamedType)
      break;
    const LocalStack ofAlias = namesAround(alias);
    Lookup target = lookupQualified(static_cast<NamedType*>(aliased)->name, lexicalScopeOf(alias), &ofAlias, depth + 1);
    if (target.found == Found::Dependent)
      return target.decl && target.decl->kind == NodeKind::TemplateParamDecl ? target : Lookup{};
    alias = (target.found == Found::Local || target.found == Found::Member) && target.decl != alias ? target.decl : nullptr;
  }
  return {};
}

auto GlobalScope::Impl::isNamespaceAlias(const Decl* d) -> bool
{
  // (the parser makes one a UsingAliasDecl whose first token is its `namespace`)
  return d && d->kind == NodeKind::UsingAliasDecl && d->file && d->file->tokens && d->token < d->file->tokens->size() &&
         (*d->file->tokens)[d->token].is(Kw::namespace_);
}

auto GlobalScope::Impl::scopeOfType(Type* type, Scope* context, const LocalStack* locals, int depth) -> Scope*
{
  if (!type || depth > 16)
    return nullptr;
  switch (type->kind)
  {
    case NodeKind::ConstType: return scopeOfType(static_cast<ConstType*>(type)->inner, context, locals, depth + 1);
    // A pack of bases (`struct Many : Leaf<A>...`): the class template its elements are instances of.
    case NodeKind::PackType: return scopeOfType(static_cast<PackType*>(type)->pattern, context, locals, depth + 1);
    case NodeKind::NamedType:
    {
      const QualifiedName& name = static_cast<NamedType*>(type)->name;
      Lookup l = lookupQualified(name, context, locals, depth + 1);
      // An alias that a function's body declares, which its lookup gives without a scope: that of what it stands for, as one of a
      // class has. (Until 2026-12-23 none, so that nothing was found through `using Base = Mine;` in the function's class.)
      if (l.found == Found::Local && !l.scope && plainAliasType(l.decl))
        return scopeOfEntry(Entry{l.decl, nullptr}, depth + 1);
      // An alias of a class template, or a using-declaration of one, through an instance (`struct Belt : Container<Item>::Policy`),
      // and an alias template with its arguments (`struct Belt : SelectT<Item>`): what the arguments make of it, which the static
      // lookup does not say (lookupWritten). Until 2026-12-27 Belt had the members of the class that the primary templates name,
      // silently.
      const bool alias = l.decl && (l.decl->kind == NodeKind::UsingAliasDecl || l.decl->kind == NodeKind::UsingNameDecl || plainAliasType(l.decl));
      if (alias && (l.found == Found::Member || l.found == Found::Global) &&
          ((!l.decl->templateParams.empty() && name.last().hasTemplateArgs) || !outsideTemplates(l.decl)))
        if (const Ty* t = types.unqualified(convertType(type, TypeContext{context, locals, nullptr}, depth + 1));
            t && t->isKnown() && !(t->decl && (t->decl->attributes & ATTR_Draft)) && !types.isDependent(t) && !mentionsUnknown(t))
          return t->kind == TyKind::Class ? classScopeOf(resolveSpecialization(t, depth + 1)) : t->kind == TyKind::Enum && t->decl ? t->decl->ownScope : nullptr;
      // `struct S : IntegralConstant<bool, true>`: arguments that pick a specialisation name
      // its scope, not the primary template's.
      if (l.decl && l.decl->kind == NodeKind::ClassDecl && !name.empty() && name.last().hasTemplateArgs && l.overloads)
        for (const Entry& e : *l.overloads)
          if (e.decl && e.decl->kind == NodeKind::ClassDecl && (e.decl->flags & DF_Specialization))
          {
            const Ty* t = typeOfTypeDecl(l.decl, l, name.last(), TypeContext{context, locals, nullptr}, depth + 1);
            if (t && t->kind == TyKind::Class && t->decl && t->decl->ownScope && !types.isDependent(t))
              return t->decl->ownScope;
            // Arguments that pick no class yet (a template's parameters) or none of its specializations: the primary's scope,
            // none when the primary is only declared, never the specialization the name's entry took (pick). Until 2026-11-30
            // `struct Derived<T> : Info<T>`, Info's primary only declared, had the first partial specialization's members:
            // `Derived<f64 (*)(i32)>::count` was Info<A*>'s, silently, the more specialized Info<R (*)(A)> being the one.
            return (l.decl->flags & DF_Specialization) ? nullptr : l.scope;
          }
      return l.scope;
    }
    default:
      return nullptr;
  }
}

auto GlobalScope::Impl::scopeOfEntry(const Entry& e, int depth) -> Scope*
{
  if (e.scope)
    return e.scope;
  Decl* d = e.decl;
  // (while its target is looked up, an alias or a using-declaration names no scope: `using BaseType::TFutureBase;` in a
  // class whose `using BaseType = TFutureBase<ResultType>;`, Unreal's Future.h, inheriting the base's constructors, found
  // itself through BaseType's TFutureBase, whose name the using-declaration declares in the class, down to a stack overflow)
  using LookedUp = std::vector<std::pair<const Decl*, int>>; // (each with its level, cachedLevels)
  static thread_local LookedUp targetsLookedUp;
  bool alias = d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef));
  if (alias || d->kind == NodeKind::UsingNameDecl)
    for (const auto& [target, level] : targetsLookedUp)
      if (target == d)
        return cutLookup(level), nullptr;
  struct LookingUp
  {
    LookedUp* list;
    ~LookingUp() { if (list) list->pop_back(); }
  } lookingUp{nullptr};
  if (alias || d->kind == NodeKind::UsingNameDecl)
  {
    targetsLookedUp.push_back({d, cachedLevels});
    lookingUp.list = &targetsLookedUp;
  }
  if (alias)
  {
    // (one in a function's body: what the body declares before it; `super` of a class defined outside the class around it, in
    // another file: lexicalScopeOf)
    LocalStack ofAlias = namesAround(d);
    // (an alias template's own parameters hide the program's names: the `E` of std's `template<typename... E> using TupleCatType`
    // is no `struct E` of the program's)
    for (Decl* p : d->templateParams)
      if (p->kind == NodeKind::TemplateParamDecl)
        ofAlias.push(static_cast<TemplateParamDecl*>(p)->name, p);
    Type* type = d->kind == NodeKind::UsingAliasDecl ? static_cast<UsingAliasDecl*>(d)->type : static_cast<VariableDecl*>(d)->type;
    return scopeOfType(type, lexicalScopeOf(d), &ofAlias, depth + 1);
  }
  if (d->kind == NodeKind::UsingNameDecl)
  {
    Lookup l = usingTarget(static_cast<UsingNameDecl*>(d), depth + 1);
    return l.scope;
  }
  if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
  {
    // Forward declaration: find the definition through the lexical scope, and in a file with private names beyond them,
    // where a class not private itself is (forEachDeclarationAt; until 2026-12-01 the private names' alone: none).
    uint32_t symbol = d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d)->name.parts[0].symbol
                                                     : static_cast<EnumDecl*>(d)->name.parts[0].symbol;
    Scope* lexical = lexicalScopeOf(d);
    // (a package's or a library's class is defined in its audience's names, design.md 15)
    for (Scope* s : {audienceHome(d), lexical, lexical->privateTo ? lexical->parent : nullptr})
      if (const std::vector<Entry>* entries = s ? s->find(symbol) : nullptr)
      {
        Entry best = pick(*entries);
        // (a class template's declaration names the primary: its definition's scope, never a specialization's, another
        // class; until 2026-11-30 `Id<f32>::value` with Id's primary only declared was Id<i16>'s, silently, where C++ has
        // Id<f32> incomplete)
        if (best.scope && !(d->kind == NodeKind::ClassDecl && !(d->flags & DF_Specialization) && best.decl && (best.decl->flags & DF_Specialization)))
          return best.scope;
      }
  }
  return nullptr;
}

auto GlobalScope::Impl::noteRelations(Scope* s) -> void
{
  std::lock_guard lock(relationScopesMutex);
  relationScopes.push_back(s);
}

auto GlobalScope::Impl::isDependentBase(const Ty* base, Type* written, Scope* scope, const LocalStack& clause) -> bool
{
  if (!base || types.isDependent(base))
    return base != nullptr;
  // (`struct Own : Base` in a function template that declares Base: until 2026-12-28 Base's enumerators and types hid the
  // function's own and the program's of the same names in Own's code, silently)
  Decl* d = types.unqualified(base)->decl;
  if (d && d->kind == NodeKind::ClassDecl && declaredInFunction(d) && holdsTemplateParams(namesAround(d)))
    return true;
  // (What the parameters compute, `N + 1`, `sizeof(T)`, is an unknown part of the type: until 2026-12-30 such a base was no dependent one,
  // and its types and enumerators hid the program's of the same names, silently. An alias that drops its argument leaves none.)
  return mentionsUnknown(base, false) && decidedByArguments(written, scope, &clause);
}

auto GlobalScope::Impl::ensureBases(Scope* cls, int depth) -> void
{
  recordUse(USE_ScopeRelations, cls);
  int state = cls->baseState.load(std::memory_order_acquire);
  if (state == 2)
    return;
  // A class inside a function is linked by who asks first, which its own clause may do (`struct Own : Num<(HasValue<Own> ? 2 : 1)>`): the
  // clause is read first, so that what it asks of Own is asked in its reading, as in that of a class which the end of the index links.
  // (one of a function template: its instance's, not the template's own)
  if (state == 0 && cls->owner && declaredInFunction(cls->owner) && (instanceSubstOf(cls->owner) || !holdsTemplateParams(baseClauseLocals(cls))))
    if (const Ty* t = types.classType(cls->owner, {}); decidesBases(t) && !readingBasesOf(t) && writtenBases(t, cls, depth, whetherBasesEnd).leftOut)
      return cutLookup(0);
  if (state == 0 && cls->baseState.compare_exchange_strong(state, 1))
  {
    cls->baseLevel = cachedLevels;
    RecordInto into(&cls->relationDeps);
    noteRelations(cls);
    cls->baseResolver = std::this_thread::get_id();
    std::vector<Scope*> bases;
    std::vector<uint8_t> dependent;
    const LocalStack params = baseClauseLocals(cls);
    const bool inTemplate = holdsTemplateParams(params);
    const uint64_t cuts = lookupCuts;
    for (Type* t : cls->baseTypes)
      if (Scope* s = scopeOfType(t, cls->parent, &params, depth + 1))
        if (s != cls)
        {
          const Ty* bt = inTemplate ? convertType(t, TypeContext{cls->parent, &params, nullptr}, depth + 1) : nullptr;
          // A member of a class whose arguments are not known yet (`IsPtr<A>::Type`, convertType's dependentMember): no scope, as
          // a parameter has none (`: T`), so that each instance's lookup finds the name in its own base (lookupInBaseInstances).
          // The scope the lookup found is the primary's (FalseType, the base of IsPtr's primary), which lookupThroughBaseInstances
          // kept as no specialization: until 2026-12-02 `ViaType<i32*>::Value` was FalseType's false, silently, where i32* picks
          // IsPtr<T*> and its TrueType.
          if (const Ty* u = bt ? types.unqualified(bt) : nullptr; u && u->kind == TyKind::DependentMember && !u->isDependentTrait())
            continue;
          bases.push_back(s);
          dependent.push_back(isDependentBase(bt, t, cls->parent, params));
        }
    cls->baseScopes = std::move(bases);
    cls->baseScopeDependent = std::move(dependent);
    cls->linkedWhileAsked = lookupCuts != cuts;
    markBuilt(cls->baseState);
    return;
  }
  // Another thread is resolving; if it is us (a cycle through aliases), or it waits for us, give up on bases.
  // (No level: a template's one scope stands for all of its instances, so this tells no cycle.)
  if (!waitBuilt(cls->baseState, cls->baseResolver, nullptr))
    cutLookup(cls->baseResolver.load() == std::this_thread::get_id() ? cls->baseLevel : 0);
}

auto GlobalScope::Impl::breakBaseCycles(std::vector<Scope*> classes) -> void
{
  std::erase_if(classes, [](const Scope* s) { return !s->owner || s->owner->kind != NodeKind::ClassDecl || (s->owner->file && s->owner->file->isImported); });
  std::sort(classes.begin(), classes.end(), [](Scope* a, Scope* b) { return declaredBefore(a->owner, b->owner); });
  // A template's instances can end the cycle where one of them is a specialization of its own.
  auto hasSpecialization = [&](Scope* c)
  {
    if (c->templateParams.empty() && !(c->owner->flags & DF_Specialization))
      return false;
    const QualifiedName& name = static_cast<ClassDecl*>(c->owner)->name;
    const std::vector<Entry>* entries = !name.empty() && c->parent ? c->parent->find(name.last().symbol) : nullptr;
    return !entries || (c->owner->flags & DF_Specialization) ||
           std::any_of(entries->begin(), entries->end(), [](const Entry& e) { return e.decl && e.decl->kind == NodeKind::ClassDecl && (e.decl->flags & DF_Specialization); });
  };
  auto nameOf = [&](Scope* c) { return std::string(symbols.name(static_cast<ClassDecl*>(c->owner)->name.last().symbol)); };
  // A template's base written through a member of another instance (`Rest<T...>::Type`, which a specialization of
  // Rest ends) is decided per instance: only a base that names the class itself says anything of every instance.
  auto namesTheClass = [&](Scope* at, Scope* to)
  {
    if (at->templateParams.empty())
      return true;
    LocalStack params = baseClauseLocals(at);
    for (const ClassDecl::Base& b : static_cast<ClassDecl*>(at->owner)->bases)
      if (b.type && b.type->kind == NodeKind::NamedType)
        if (Lookup l = lookupQualified(static_cast<NamedType*>(b.type)->name, at->parent, &params, 0); l.decl && l.decl->kind == NodeKind::ClassDecl && l.scope == to)
          return true;
    return false;
  };
  // The written bases of `at` that are `to`, gone: what follows bases by the types written reaches an end too.
  auto dropWrittenBases = [&](Scope* at, Scope* to)
  {
    auto* def = static_cast<ClassDecl*>(at->owner);
    LocalStack params = baseClauseLocals(at);
    size_t kept = 0;
    for (size_t i = 0; i < def->bases.size(); ++i)
      if (scopeOfType(def->bases[i].type, at->parent, &params, 0) == to)
        at->baseTypes.erase(std::remove(at->baseTypes.begin(), at->baseTypes.end(), def->bases[i].type), at->baseTypes.end());
      else
        def->bases.data[kept++] = def->bases[i];
    def->bases.count = kept;
  };
  std::unordered_set<Scope*> reported;
  auto report = [&](Scope* c, const std::string& chain)
  {
    if (reported.insert(c).second)
      reportCheckerError(c->owner->file, c->owner->token, nameOf(c) + " derives from itself (" + chain + nameOf(c) + "): a class is not complete where it is its own base");
  };
  auto plain = [](Scope* c) { return c->templateParams.empty() && !(c->owner->flags & DF_Specialization); };
  // Directly: ensureBases leaves a class's own name out of its bases (a template's `Count<N - 1>`, instances of which end).
  for (Scope* c : classes)
  {
    ensureBases(c, 0);
    if (c->baseScopes.size() == c->baseTypes.size() || !plain(c))
      continue;
    size_t before = c->baseTypes.size();
    dropWrittenBases(c, c);
    if (c->baseTypes.size() != before)
      report(c, nameOf(c) + " : ");
  }
  std::unordered_map<Scope*, uint8_t> state; // 1 on the path, 2 finished
  std::vector<std::pair<Scope*, size_t>> path;
  for (Scope* start : classes)
  {
    if (state[start])
      continue;
    state[start] = 1;
    path.push_back({start, 0});
    while (!path.empty())
    {
      Scope* at = path.back().first;
      ensureBases(at, 0);
      if (path.back().second >= at->baseScopes.size())
      {
        auto each = [&](bool (*holds)(const Scope*))
        {
          return std::all_of(at->baseScopes.begin(), at->baseScopes.end(), [&](Scope* b) { return state[b] == 2 && holds(b); });
        };
        at->basesAcyclic = each([](const Scope* b) { return b->basesAcyclic; });
        at->basesLinked = at->baseScopes.size() == at->baseTypes.size() &&
                          each([](const Scope* b) { return b->basesLinked && !replaceableBySpecialisation(b->owner); });
        state[at] = 2;
        path.pop_back();
        continue;
      }
      Scope* next = at->baseScopes[path.back().second];
      if (state[next] == 1)
      {
        size_t first = path.size() - 1;
        while (path[first].first != next)
          --first;
        // (Templates alone: instances, if any is made, directBases' limit says so.)
        bool canEnd = true;
        for (size_t i = first; i < path.size(); ++i)
          canEnd = canEnd && !plain(path[i].first);
        for (size_t i = first; i < path.size(); ++i)
          canEnd = canEnd || hasSpecialization(path[i].first) || !namesTheClass(path[i].first, i + 1 < path.size() ? path[i + 1].first : next);
        if (canEnd)
        {
          ++path.back().second;
          continue;
        }
        std::string chain;
        for (size_t i = first; i < path.size(); ++i)
          chain += nameOf(path[i].first) + " : ";
        report(next, chain);
        // The cycle ends here, so that what follows bases reaches an end: the base as resolved and as written.
        size_t index = path.back().second;
        at->baseScopes.erase(at->baseScopes.begin() + index);
        at->baseScopeDependent.erase(at->baseScopeDependent.begin() + index);
        dropWrittenBases(at, next);
        continue;
      }
      ++path.back().second;
      if (state[next] == 0)
      {
        state[next] = 1;
        path.push_back({next, 0});
      }
    }
  }
}

auto GlobalScope::Impl::ensureUsing(Scope* ns, int depth) -> void
{
  recordUse(USE_ScopeRelations, ns);
  int state = ns->usingState.load(std::memory_order_acquire);
  if (state == 2)
    return;
  if (state == 0 && ns->usingState.compare_exchange_strong(state, 1))
  {
    RecordInto into(&ns->relationDeps);
    noteRelations(ns);
    std::vector<Scope*> scopes;
    for (UsingDirectiveDecl* u : ns->usingDirectives)
    {
      const LocalStack ofDirective(u);
      Scope* named = namespaceNamed(u->name, lexicalScopeOf(u), &ofDirective, depth + 1);
      if (named && named != ns && std::find(scopes.begin(), scopes.end(), named) == scopes.end())
        scopes.push_back(named);
    }
    ns->usingScopes = std::move(scopes);
    ns->usingState.store(2, std::memory_order_release);
    return;
  }
  // Being resolved elsewhere: proceed without using-directives rather than risk a deadlock.
  cutLookup(0);
}

auto GlobalScope::Impl::resolveUsingDirectives(const std::vector<Scope*>& scopes) -> void
{
  std::vector<Scope*> namespaces;
  std::vector<std::pair<UsingDirectiveDecl*, Scope*>> left;
  for (Scope* s : scopes)
    if (s->usingState.load(std::memory_order_relaxed) == 0)
      for (UsingDirectiveDecl* u : s->usingDirectives)
        left.push_back({u, s});
  std::sort(left.begin(), left.end(), [](const auto& a, const auto& b) { return declaredBefore(a.first, b.first); });
  for (auto& [u, s] : left)
    if (s->usingState.exchange(3, std::memory_order_relaxed) == 0)
    {
      noteRelations(s);
      namespaces.push_back(s);
    }
  for (bool more = true; more && !left.empty();)
  {
    more = false;
    std::vector<std::pair<UsingDirectiveDecl*, Scope*>> none;
    for (auto& [u, s] : left)
    {
      RecordInto into(&s->relationDeps);
      const LocalStack ofDirective(u);
      Scope* named = namespaceNamed(u->name, lexicalScopeOf(u), &ofDirective, 0);
      if (!named)
      {
        none.push_back({u, s});
        continue;
      }
      more = true;
      // Each namespace once, where its first directive puts it: a namespace reopened in many headers, each writing
      // `using namespace UE::Math;` in it (Unreal's GeometryCore, UE::Geometry), was searched once per directive by
      // every lookup that reached it (converting Unreal's Core with GeometryCore: 331 s, of it 314 s resolving; 24 s).
      if (named != s && std::find(s->usingScopes.begin(), s->usingScopes.end(), named) == s->usingScopes.end())
        s->usingScopes.push_back(named);
    }
    left = std::move(none);
  }
  for (Scope* s : namespaces)
    s->usingState.store(2, std::memory_order_release);
}

auto GlobalScope::Impl::nominatedBy(Scope* s, int depth) -> const std::vector<Scope*>&
{
  static const std::vector<Scope*> none;
  if (s->usingDirectives.empty())
    return none;
  if (s->usingState.load(std::memory_order_acquire) == 3) // (resolveUsingDirectives, on this thread alone)
    return cutLookup(0), s->usingScopes;
  ensureUsing(s, depth);
  return s->usingState.load(std::memory_order_acquire) == 2 ? s->usingScopes : none;
}

auto GlobalScope::Impl::namespaceNamed(const QualifiedName& name, Scope* context, const LocalStack* locals, int depth, Lookup* two) -> Scope*
{
  Scope* in = name.global ? &root : nullptr;
  if (name.empty() || name.typeQualifier || depth > maxNestedLevels)
    return nullptr;
  for (const NamePart& part : name.parts)
  {
    if (part.special != 0 || part.symbol == UINT32_MAX || part.hasTemplateArgs)
      return nullptr;
    Lookup l;
    if (!in)
      l = lookupUnqualified(part.symbol, context, locals, depth, true, true);
    else
      lookupInScopeOrPrivate(in, context, part.symbol, l, depth, locals, true);
    if (two && l.ambiguousWith && !two->ambiguousWith)
    {
      *two = l;
      two->twoAt = uint32_t(&part - name.parts.data);
    }
    if (!l.scope || l.scope->kind != ScopeKind::Namespace)
      return nullptr;
    in = l.scope;
  }
  return in;
}

auto GlobalScope::Impl::ensureUsingEnums(Scope* cls, int depth) -> void
{
  recordUse(USE_ScopeRelations, cls);
  int state = cls->usingEnumState.load(std::memory_order_acquire);
  if (state == 2)
    return;
  if (state == 0 && cls->usingEnumState.compare_exchange_strong(state, 1))
  {
    RecordInto into(&cls->relationDeps);
    noteRelations(cls);
    std::vector<Scope*> scopes;
    for (UsingNameDecl* u : cls->usingEnums)
    {
      if (Lookup l = namedByUsing(u, depth + 1); l.scope)
        scopes.push_back(l.scope);
    }
    cls->usingEnumScopes = std::move(scopes);
    cls->usingEnumState.store(2, std::memory_order_release);
    return;
  }
  // Otherwise being resolved: finishIndex resolves them all before any lookup that runs in
  // parallel, so only a lookup made while resolving them (the enum's name, in this scope) gets
  // here, and goes on without them.
  cutLookup(0);
}

auto GlobalScope::Impl::sharedByInstances(const Scope* s) -> bool
{
  if (s && s->kind == ScopeKind::Enum) // (one of a class template: each instance has its own)
    s = s->parent;
  for (; s && s->kind == ScopeKind::Class; s = s->parent)
    if (!s->templateParams.empty())
      return true;
  return false;
}

auto GlobalScope::Impl::isInstanceMember(const Decl* d) -> bool
{
  if (!d || (d->flags & DF_Static))
    return false;
  return d->kind == NodeKind::FunctionDecl || (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef));
}

auto GlobalScope::Impl::mayNameScope(Decl* d) -> bool
{
  bool dependent = false; // (from depth 0: throughUsing goes no further than some levels, and gives the using-declaration there)
  return d && (namesScope(throughUsing(d, 0, &dependent)) || dependent);
}

auto GlobalScope::Impl::foundNoScope(const Lookup& l) -> bool
{
  if (l.found == Found::Dependent)
    return false;
  if (l.found == Found::No)
    return l.absent && !mayNameScope(l.absent);
  return !mayNameScope(l.decl) || (l.ambiguousWith && !mayNameScope(l.ambiguousWith));
}

auto GlobalScope::Impl::membersNamed(const Lookup& l, int depth) -> Lookup
{
  Lookup named = l;
  for (int hops = 0; hops < 8 && named.decl && named.decl->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(named.decl)->isEnum &&
                     (!named.overloads || named.overloads->size() == 1); ++hops)
  {
    const Lookup target = usingTarget(static_cast<UsingNameDecl*>(named.decl), depth + 1);
    if (target.found != Found::Member || !target.decl)
      break;
    named = target;
  }
  return named;
}

auto GlobalScope::Impl::withNextBase(Lookup& out, const Lookup& r, uint32_t symbol, Scope* cls, int depth) -> void
{
  // (operator=: every class declares a copy assignment of its own, implicitly if not
  // written, which hides the bases' ([class.copy.assign] 1): never ambiguous)
  if (out.ambiguousWith || r.found == Found::Dependent || out.found == Found::Dependent || symbol == opSymbols[size_t(P::Assign)])
    return;
  // (the injected class names of two classes of one template, a specialization's among them: the template, written
  // with arguments; bare, two classes, which lookupWritten and the type's walk report)
  if (r.decl == out.decl && r.decl && r.decl->kind == NodeKind::ClassDecl && r.injectedOf != out.injectedOf)
  {
    if (!out.injectedAlso)
      out.injectedAlso = r.injectedOf ? r.injectedOf : r.foundIn;
    return;
  }
  if (r.injectedAlso && !out.injectedAlso)
    out.injectedAlso = r.injectedAlso;
  // (Until 2026-12-29 a static member that both bases name by a using-declaration was ambiguous where it was reached through an
  // object, and one that a base declares beside another's using-declaration of it.)
  const Lookup one = membersNamed(out, depth + 1);
  const Lookup other = membersNamed(r, depth + 1);
  const bool ofObjects = isInstanceMember(one.decl) || // (of a set of functions one that is not static is enough: two objects have it)
                         (one.overloads && std::any_of(one.overloads->begin(), one.overloads->end(), [](const Entry& e) { return isInstanceMember(e.decl); }));
  if (other.foundIn != one.foundIn || other.decl != one.decl || ofObjects)
  {
    out.ambiguousWith = r.decl;
    out.ambiguousIn = r.foundIn;
    return;
  }
  // (in a scope that the instances of a class template share, two bases may reach two of its instances, Box<i8>
  // and Box<i16>, whose members are two: whoever knows the bases' arguments asks, ofTwoBases)
  if (sharedByInstances(one.foundIn))
  {
    out.twiceIn = cls;
    out.twiceOf = one.foundIn->kind == ScopeKind::Enum ? one.foundIn->parent : one.foundIn;
  }
}

auto GlobalScope::Impl::lookupInScope(Scope* s, uint32_t symbol, Lookup& out, int depth, bool withUsing, bool skipDependentBases,
                                      bool withTemplateParams, bool pastOwn, bool scopesOnly, BaseAnswers* answers) -> bool
{
  if (depth > maxNestedLevels)
    return false;
  const std::vector<Entry>* entries = pastOwn ? nullptr : s->find(symbol);
  Entry e = entries ? pick(*entries) : Entry{};
  if (entries && scopesOnly && !mayNameScope(e.decl))
  {
    const auto named = std::find_if(entries->begin(), entries->end(), [&](const Entry& o) { return mayNameScope(o.decl); });
    e = named != entries->end() ? *named : Entry{};
    entries = e.decl ? entries : nullptr;
  }
  if (entries)
  {
    out.decl = e.decl;
    out.scope = e.scope ? e.scope : scopeOfEntry(e, depth + 1);
    out.found = s->kind == ScopeKind::Namespace ? Found::Global : Found::Member;
    out.overloads = entries;
    out.foundIn = s;
    if (!s->inlineScopes.empty())
      withInlineNamespaces(s, symbol, out, true, depth, scopesOnly);
    return true;
  }
  if (Decl* a = pastOwn ? nullptr : s->findAbsent(symbol); a && (!scopesOnly || mayNameScope(a)))
  {
    out.absent = a; // (the name is a false `when`'s here: no base's, no using's)
    out.foundIn = s;
    return false;
  }
  if (s->kind == ScopeKind::Class)
  {
    // The injected class name: in a class, and in the classes derived from it, its own name
    // names it (`ToolTip::defaultLabelStyle` in a member of a class deriving agui::ToolTip).
    if (s->owner && s->owner->kind == NodeKind::ClassDecl && !(s->owner->flags & DF_Specialization))
      if (const QualifiedName& cn = static_cast<ClassDecl*>(s->owner)->name; !cn.empty() && cn.last().symbol == symbol)
      {
        out.decl = s->owner;
        out.scope = s;
        out.found = Found::Member;
        out.overloads = nullptr;
        out.foundIn = s;
        return true;
      }
    // A specialization's own name, before any base's ([temp.local] 1): the template it specializes, as found where the
    // specialization is declared (with arguments, that template's instance; bare, the specialization, which injectedOf
    // tells typeOfTypeDecl and lookupWritten: in its own code, and in a class derived from it, where the lookup comes here
    // through the class's bases). Until 2026-12-02 its scope had no name of its own, and a base's of the same name was
    // found first: `Box<i8>::id()` in `template<> struct Box<i32> : A::Box<i32>` called A::Box<i8>'s, silently, and
    // Unreal's `TVector<FRealSingle, 3>` in Chaos's `template<> class TVector<FRealSingle, 3> : public
    // UE::Math::TVector<FRealSingle>` was UE::Math::TVector's ("takes 1 template argument, 2 given"). Until 2026-12-12 a
    // specialization without bases had none either, and in a class derived from it `Traits::range` was the primary's.
    if (s->owner && s->owner->kind == NodeKind::ClassDecl && (s->owner->flags & DF_Specialization))
      if (const QualifiedName& cn = static_cast<ClassDecl*>(s->owner)->name; !cn.empty() && cn.last().symbol == symbol)
        if (Lookup home; lookupAtDeclaration(s->owner, symbol, home, depth + 1, false) && home.decl && home.decl->kind == NodeKind::ClassDecl)
        {
          out = home;
          out.injectedOf = s;
          return true;
        }
    if (!s->usingEnums.empty() && !scopesOnly)
    {
      ensureUsingEnums(s, depth);
      if (s->usingEnumState.load(std::memory_order_acquire) == 2) // not while another thread fills them
        for (Scope* e : s->usingEnumScopes)
          if (usingEnumFinds(e, symbol, out, depth + 1))
            return true;
    }
    if (!s->baseTypes.empty())
    {
      // Every base is searched ([class.member.lookup]): one member reached through two bases is
      // one name for a static member, a type or an enumerator; anything else two bases have is
      // ambiguous (ambiguousIn, reported where the name is used), never the first base's. (No
      // base is virtual, so two bases are two subobjects and neither's members dominate the
      // other's; hiding happens inside each base's own lookup.)
      ensureBases(s, depth);
      std::optional<BaseAnswers> asked;
      if (!answers && s->mayBeItsOwnBase())
        answers = &asked.emplace();
      bool any = false;
      Lookup absentInBase;
      for (size_t i = 0; i < s->baseScopes.size(); ++i)
      {
        Scope* b = s->baseScopes[i];
        if (skipDependentBases && i < s->baseScopeDependent.size() && s->baseScopeDependent[i])
          continue; // (an unqualified name: never a dependent base's member, [temp.dep] 3)
        Lookup r;
        bool found;
        if (!answers || !b->mayBeItsOwnBase())
          found = lookupMember(b, symbol, r, depth + 1, scopesOnly); // (a base's template parameters are no members of it, nor of this class)
        else
        {
          // (one asked again on the way down has none of its own, and what its bases have is being looked for)
          auto [at, first] = answers->try_emplace(b);
          std::pair<bool, Lookup>& answer = at->second;
          if (first)
          {
            found = lookupInScope(b, symbol, r, depth + 1, true, false, false, false, scopesOnly, answers);
            answer = {found, r};
          }
          else
            std::tie(found, r) = answer;
        }
        if (!found)
        {
          if (r.absent && !absentInBase.absent)
            absentInBase = r;
          continue;
        }
        if (any)
          withNextBase(out, r, symbol, s, depth);
        else
          out = r;
        any = true;
      }
      if (any)
        return true;
      if (absentInBase.absent)
      {
        out.absent = absentInBase.absent;
        out.foundIn = absentInBase.foundIn;
        return false;
      }
    }
    // The class template's parameters, after its members and its bases': a member of a base that does not depend on them
    // hides a parameter of its name ([temp.local] 9: `B b;` in `template<typename B> struct X : A` is A::B, where B was
    // taken, silently). A lookup of a member (lookupMember) never finds them.
    if (withTemplateParams)
      for (Decl* p : s->templateParams)
        if (static_cast<TemplateParamDecl*>(p)->name == symbol)
        {
          out.decl = p;
          out.found = Found::Dependent;
          return true;
        }
  }
  else if (s->kind == ScopeKind::Namespace)
  {
    // `Geo::version()` of `namespace Geo { inline namespace V2 { int version(); } }` ([namespace.def] 7;
    // until 2026-11-05 it did not resolve).
    if (!s->inlineScopes.empty() && withInlineNamespaces(s, symbol, out, false, depth, scopesOnly))
      return true;
    // `namespace TileRenderLayer { enum class Enum {...}; using enum Enum; }`, then
    // `TileRenderLayer::GROUND_NATURAL`: the enumerators are the namespace's names.
    if (!s->usingEnums.empty() && !scopesOnly)
    {
      ensureUsingEnums(s, depth);
      if (s->usingEnumState.load(std::memory_order_acquire) == 2)
        for (Scope* e : s->usingEnumScopes)
          if (usingEnumFinds(e, symbol, out, depth + 1))
            return true;
    }
    // (what its using-directives' namespaces declare, all of it: `C::f(2.5)` of `namespace C { using namespace A; using
    // namespace B; }`, A::f(i32) and B::f(f64), is B's; until 2026-12-08 A's alone was found, and called silently, and
    // `D::f` of a namespace D nominating C was not declared)
    if (withUsing && !s->usingDirectives.empty())
    {
      std::vector<Scope*> seen = {s};
      return lookupThroughUsings(s, symbol, out, depth, seen, scopesOnly);
    }
  }
  return false;
}

auto GlobalScope::Impl::basesVaryByInstance(Scope* s, int depth) -> bool
{
  auto varies = [&](Scope* b)
  {
    if (b->baseTypes.empty() || b->templateParams.empty())
      return false;
    ensureBases(b, depth);
    // (a parameter, or a member that a parameter decides, has no scope there: ensureBases)
    return b->baseScopes.size() < b->baseTypes.size() ||
           std::any_of(b->baseScopeDependent.begin(), b->baseScopeDependent.end(), [](uint8_t d) { return d != 0; });
  };
  return anyBaseScope(s, depth, varies, false);
}

auto GlobalScope::Impl::lookupInClassAround(Scope* s, uint32_t symbol, Lookup& out, int depth, bool withTemplateParams, const Ty* instance,
                                            bool scopesOnly, bool pastOwn) -> bool
{
  const bool found = lookupInScope(s, symbol, out, depth, true, true, withTemplateParams, pastOwn, scopesOnly);
  if (s->kind != ScopeKind::Class || !s->owner || s->owner->kind != NodeKind::ClassDecl || out.absent ||
      (found && (!out.foundIn || out.foundIn == s || out.foundIn->kind != ScopeKind::Class)))
    return found;
  // (`template<> u64 Format<f64>::at(i64 power) { return limits[power]; }`: the member of the base Tables<f64>, which until
  // 2026-12-22 a global `limits` was taken for, silently: fast_float's binary_format. s may also be a class around the
  // instance's, `template<> i32 Outer<f32>::Inner::kind() const {...}`, whose bases the same arguments decide)
  if (const Ty* here = !instance || (out.decl && out.decl->kind == NodeKind::TemplateParamDecl) ? nullptr
                       : classScopeOf(instance) == s ? instance : substitute(selfType(s->owner), substFor(instance));
      here && here->kind == TyKind::Class && !types.isDependent(here))
  {
    out = Lookup{};
    lookupThroughBaseInstances(here, symbol, out, depth + 1, scopesOnly);
    return out.found != Found::No;
  }
  if (out.found == Found::Dependent || !basesVaryByInstance(s, depth))
    return found;
  // Until 2026-12-22 the scopes' answer was taken, silently: in `struct Row : Via<char>` with `template<typename T> struct
  // Via : Traits<T>` and a specialization Traits<char>, `type` was the primary Traits's, and in `struct Cell :
  // Padded<Plain>` with `template<typename T> struct Padded : T`, a type of Plain's was the global one of its name, or
  // not declared (tbb's mail_outbox, whose atomic_proxy_ptr is of the class that its base padded<...> derives from).
  const Ty* self = selfType(s->owner);
  if (!types.isDependent(self))
    lookupThroughBaseInstances(self, symbol, out, depth + 1, scopesOnly);
  else if (Lookup inBases; lookupInBaseInstances(self, s, symbol, inBases, depth + 1, scopesOnly)) // (a template's bases that are the same in each instance)
    out = inBases;
  return out.found != Found::No;
}

auto GlobalScope::Impl::lookupThroughUsings(Scope* s, uint32_t symbol, Lookup& out, int depth, std::vector<Scope*>& seen, bool scopesOnly) -> bool
{
  if (depth > maxNestedLevels)
    return false;
  bool any = false;
  Lookup absent; // (a namespace where the name is a false `when`'s: no using's there, and what the lookup says if none finds it)
  for (Scope* u : nominatedBy(s, depth))
  {
    if (std::find(seen.begin(), seen.end(), u) != seen.end())
      continue;
    seen.push_back(u);
    Lookup one;
    if (!lookupInScope(u, symbol, one, depth + 1, false, false, true, false, scopesOnly))
    {
      if (one.absent)
      {
        if (!absent.absent)
          absent = one;
        continue;
      }
      if (u->usingDirectives.empty() || !lookupThroughUsings(u, symbol, one, depth + 1, seen, scopesOnly))
      {
        if (one.absent && !absent.absent)
          absent = one;
        continue;
      }
    }
    out = any ? sameNameTogether(out, one, depth) : one;
    any = true;
  }
  if (!any && absent.absent)
  {
    out.absent = absent.absent;
    out.foundIn = absent.foundIn;
  }
  return any;
}

auto GlobalScope::Impl::usingEnumFinds(Scope* e, uint32_t symbol, Lookup& out, int depth) -> bool
{
  // `using enum E;` brings E's enumerators in ([enum.udecl] 2), not its members: a kpp enum's generated str(), count
  // and values (every enum class since 2026-11-21) stay E's, or `using enum Enum;` in class SoundPriority gave the
  // class a str() of its enumeration's, which the test runner's value printer called.
  Lookup found;
  if (!lookupInScope(e, symbol, found, depth) || !found.decl || found.decl->kind != NodeKind::EnumeratorDecl)
    return false;
  out = found;
  return true;
}

auto GlobalScope::Impl::withInlineNamespaces(Scope* s, uint32_t symbol, Lookup& out, bool found, int depth, bool scopesOnly) -> bool
{
  for (Scope* in : s->inlineScopes)
  {
    Lookup r;
    if (depth > 16 || !lookupInScope(in, symbol, r, depth + 1, false, false, true, false, scopesOnly))
      continue;
    out = found ? sameNameTogether(out, r, depth + 1) : r;
    found = true;
  }
  return found;
}

// The name that an alias, a typedef or a variable declares.
static uint32_t aliasName(const Decl* alias)
{
  return alias->kind == NodeKind::UsingAliasDecl ? static_cast<const UsingAliasDecl*>(alias)->name : static_cast<const VariableDecl*>(alias)->name.last().symbol;
}

// What the type of self names by self's own name, of the declarations that its scope has of the name: another declaration of the
// variable that self is, or else a class or an enumeration (C's `typedef struct Handle Handle;`). nullptr: none.
static const Entry* besideOwn(const std::vector<Entry>* entries, const Decl* self)
{
  const bool ofVariable = !LocalStack::aliasOf(self);
  const Entry* tag = nullptr;
  if (entries)
    for (const Entry& e : *entries)
    {
      if (ofVariable && e.decl != self && e.decl->kind == NodeKind::VariableDecl && !(e.decl->flags & DF_Typedef))
        return &e;
      if (!tag && (e.decl->kind == NodeKind::ClassDecl || e.decl->kind == NodeKind::EnumDecl))
        tag = &e;
    }
  return tag;
}

auto GlobalScope::Impl::namesScope(const Decl* d) -> bool
{
  if (!d)
    return false;
  switch (d->kind)
  {
    case NodeKind::NamespaceDecl: case NodeKind::ClassDecl: case NodeKind::EnumDecl: case NodeKind::UsingAliasDecl:
    case NodeKind::TemplateParamDecl:
      return true;
    case NodeKind::VariableDecl: return (d->flags & DF_Typedef) != 0;
    default: return false;
  }
}

auto GlobalScope::Impl::absentStop(const Lookup& l) -> Lookup
{
  Lookup out;
  out.absent = l.absent;
  out.foundIn = l.foundIn;
  return out;
}

auto GlobalScope::Impl::lookupTypeName(const NamedType* t, Scope* context, const LocalStack* locals, int depth, const Subst* subst,
                                       const std::vector<Decl*>* elementPacks, uint32_t elementIndex) -> Lookup
{
  if (t->elaborated && t->name.parts.size() == 1 && !t->name.global && !t->name.parts[0].hasTemplateArgs)
    return lookupUnqualified(t->name.parts[0].symbol, context, locals, depth, true);
  // `This` in a class's own base clause (`class Widget : public Counter<This>`), which the indexer marked with the
  // class (markThisInBaseClause): the class, as the lookup inside it would have it (a class template's current
  // instance), and never what the lookup around the class finds. Around a nested class that is the outer class, which
  // the walk, member lookup through the bases and the evaluator took, and codegen's layout (which looks in the class)
  // did not: `Outer::Inner`'s `Pick<This>` was two types (until 2026-11-09, a silent wrong answer). Elsewhere `resolved`
  // is the class the walk found the same way.
  if (t->resolved && t->resolved->kind == NodeKind::ClassDecl && t->name.parts.size() == 1 && !t->name.global && t->name.parts[0].symbol == symThisType &&
      !t->name.parts[0].hasTemplateArgs)
    if (auto* c = static_cast<ClassDecl*>(t->resolved); c->ownScope && !(c->file && c->file->isImported))
    {
      Lookup l;
      l.decl = c;
      l.scope = c->ownScope;
      l.found = Found::Member;
      l.foundIn = l.scope;
      return l;
    }
  Lookup l = lookupQualified(t->name, context, locals, depth, subst, elementPacks, elementIndex); // (`typename IsRef<Ts>::Type` in a pattern)
  // A data member named like its type (`OnUpdateFunc* OnUpdateFunc = nullptr;`, `Box<Value> Value;`): its own type names
  // what is around its class, as a local's does (C++'s point of declaration, after the declarator, [basic.scope.pdecl] 1,
  // as clang and MSVC read it; gcc refuses it, -Wchanges-meaning). Anywhere else in the class the name is the member.
  // Until 2026-11-29 "'OnUpdateFunc' is a variable, not a type" (Unreal's TraceLog; language/member_named_like_its_type).
  if (ownMemberOfItsType(l, t))
    return lookupQualified(t->name, lexicalScopeOf(l.decl->parent), locals, depth + 1, subst, elementPacks, elementIndex);
  if (Decl* own = typedUnionAround(l, t))
    if (Lookup around = lookupQualified(t->name, lexicalScopeOf(own), locals, depth + 1, subst, elementPacks, elementIndex); namesScope(around.decl))
      return around;
  return l;
}

// An alternative of a typed union named like its type or like another's, `{ {Circle, Circle}, {Both, Pair<Circle, Square>} }`:
// the union's tags and creators name no type, so in an alternative's type such a name is the type around the union. Until
// 2026-12-24 it was the tag: "the member __alt_Circle has an unknown type".
auto GlobalScope::Impl::typedUnionAround(const Lookup& l, const NamedType* t) -> Decl*
{
  if (!l.decl || !l.decl->parent || t->name.parts.size() != 1 || t->name.global)
    return nullptr;
  const bool tag = l.decl->kind == NodeKind::EnumeratorDecl;
  Decl* in = tag ? l.decl->parent->parent : l.decl->kind == NodeKind::FunctionDecl ? l.decl->parent : nullptr;
  auto* c = in && in->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(in) : nullptr;
  if (!c || !c->tagEnum || (tag && c->tagEnum != l.decl->parent))
    return nullptr;
  for (const Decl* alternative : c->alternatives)
    if (typeHolds(static_cast<const VariableDecl*>(alternative)->type, t, 0))
      return c;
  return nullptr;
}

auto GlobalScope::Impl::ownMemberOfItsType(const Lookup& l, const NamedType* t) -> bool
{
  return l.found == Found::Member && l.decl && l.decl->kind == NodeKind::VariableDecl && !(l.decl->flags & DF_Typedef) && t->name.parts.size() == 1 &&
         !t->name.global && l.decl->parent && l.decl->parent->kind == NodeKind::ClassDecl && l.decl->parent->ownScope &&
         typeHolds(static_cast<const VariableDecl*>(l.decl)->type, t, 0);
}

// Whether type, as written, holds the node t: itself, or within it (a template's argument, a pointer's pointee, ...).
auto GlobalScope::Impl::typeHolds(const Node* type, const Node* t, int depth) -> bool
{
  if (!type || depth > 64)
    return false;
  if (type == t)
    return true;
  switch (type->kind)
  {
    case NodeKind::NamedType:
      for (const NamePart& part : static_cast<const NamedType*>(type)->name.parts)
        for (const Node* arg : part.templateArgs)
          if (typeHolds(arg, t, depth + 1))
            return true;
      return false;
    case NodeKind::PointerType: return typeHolds(static_cast<const PointerType*>(type)->pointee, t, depth + 1);
    case NodeKind::LRefType: return typeHolds(static_cast<const LRefType*>(type)->referenced, t, depth + 1);
    case NodeKind::RRefType: return typeHolds(static_cast<const RRefType*>(type)->referenced, t, depth + 1);
    case NodeKind::ConstType: return typeHolds(static_cast<const ConstType*>(type)->inner, t, depth + 1);
    case NodeKind::ArrayType: return typeHolds(static_cast<const ArrayType*>(type)->element, t, depth + 1);
    case NodeKind::PackType: return typeHolds(static_cast<const PackType*>(type)->pattern, t, depth + 1);
    case NodeKind::MemberPointerType:
      return typeHolds(static_cast<const MemberPointerType*>(type)->classType, t, depth + 1) || typeHolds(static_cast<const MemberPointerType*>(type)->pointee, t, depth + 1);
    case NodeKind::FunctionType:
    {
      auto* f = static_cast<const FunctionType*>(type);
      if (typeHolds(f->result, t, depth + 1))
        return true;
      for (const Decl* p : f->params)
        if (p && p->kind == NodeKind::ParamDecl && typeHolds(static_cast<const ParamDecl*>(p)->type, t, depth + 1))
          return true;
      return false;
    }
    default:
      return false;
  }
}

auto GlobalScope::Impl::lookupUnqualified(uint32_t symbol, Scope* context, const LocalStack* locals, int depth, bool qualifierOnly,
                                          bool namespaceOnly) -> Lookup
{
  const bool chainAsked = computingChain; // (keptChain computing the scope chain's answer: not looked up in it again)
  computingChain = false;
  if (locals && locals->befriending)
  {
    LocalStack ofFunction = *locals;
    ofFunction.befriending = nullptr;
    const Lookup own = lookupUnqualified(symbol, context, &ofFunction, depth, qualifierOnly, namespaceOnly);
    return own.found != Found::No ? own : lookupUnqualified(symbol, locals->befriending, &ofFunction, depth, qualifierOnly, namespaceOnly);
  }
  // An enumerator's value names none of the members that its enumeration has by itself, `count`, `values`, `str()`: a bare name is there
  // what is around the enumeration, as in C++, which has none of them (`constexpr i32 count = 5; enum class Kind { A = count, B };`).
  if (locals && locals->enumeratorValuesOf && context == locals->enumeratorValuesOf)
    if (const std::vector<Entry>* own = context->find(symbol);
        own && !own->empty() && std::all_of(own->begin(), own->end(), [](const Entry& e) { return e.decl && e.decl->builtin; }))
      context = context->parent;
  Lookup out;
  // The file the name is looked up for (design.md 15), whose private names the search sees: privateFileFor, once.
  const ParsedFile* fileOfName = nullptr;
  bool fileKnown = false;
  auto nameFile = [&]
  {
    if (!fileKnown)
      fileOfName = privateFileFor(context, locals), fileKnown = true;
    return fileOfName;
  };
  auto inImportedC = [&] { return nameFile() && nameFile()->isImported; };
  // The alias or the variable of the name in whose type the name is, and the scope that declares it (none for a block's, whose
  // type sees the locals before it). Until 2026-12-22 the types passed an alias over themselves, where it was the whole type: a
  // base class that depends on the class's parameters was looked into, silently, a using-directive of its namespace was not, and
  // `using Node = Node::Child;` compiled without end. Until 2026-12-28 a variable named itself, "a global of unknown type", where
  // its other declaration was in a later file.
  const Decl* self = locals && locals->typeOf && aliasName(locals->typeOf) == symbol ? locals->typeOf : nullptr;
  Scope* const selfIn = self && !(self->parent && self->parent->kind == NodeKind::FunctionDecl) ? lexicalScopeOf(const_cast<Decl*>(self)) : nullptr;
  // (whether that scope has nothing else of the name that its type could name)
  const bool pastOwn = selfIn && !besideOwn(selfIn->find(symbol), self);
  // `This` in kpp code (design.md 23c): the class lexically around the code, as its injected name would be (a
  // class template's current instance, a base's member its base), or the enum around an enum's method. Nothing
  // may be named `This` there (Walker::checkNotThis); imported C keeps it a name. An enumerator's value is in no
  // method: there the class around the enum (`enum { Value = sizeof(This::test((From*)nullptr)) - 1 }`, as the
  // converter writes a static member; until 2026-11-22 the enum, and Unreal's TPointerIsConvertibleFromTo was no constant).
  if (symbol == symThisType && !inImportedC())
  {
    for (Scope* s = context; s; s = s->parent)
      if ((s->kind == ScopeKind::Class || (s->kind == ScopeKind::Enum && !(locals && locals->enumeratorValuesOf == s))) && s->owner &&
          (s->owner->kind == NodeKind::ClassDecl || s->owner->kind == NodeKind::EnumDecl))
      {
        out.decl = s->owner;
        out.scope = s;
        out.found = Found::Member;
        out.foundIn = s;
        return out;
      }
    return out;
  }
  // kpp's number names (design.md 13) are its types in kpp code, whatever declares the name: only a data member, member
  // function or enumerator may there, which no bare name finds (Walker::checkNotNumberName), and no declaration replaces
  // the type (until 2026-12-01 a program's `typedef i64 i32;` made i32 eight bytes in every file, the library's too, and
  // `struct f32` was f32; a member u32 was a bare u32 in its class). Imported C keeps its
  // own (a header's `typedef uint8_t u8;`, kpp's u8 when the two agree: design.md, the imported typedefs), and so does
  // the C++ the converter reads (Monocypher's `size_t i16 = 0;`, which it renames).
  if (isKppNumberName(symbol) && !converting && !inImportedC())
    return out;
  // (qualifierOnly) A using-declaration of a scope's name stands for what it names ([namespace.udecl] 1): `using
  // Low::Priority;`, then `Priority::Normal` is Low::Priority's, through a using-declaration of that one's name too. Its
  // target is looked up once, where the using-declaration is, so only one that is the same in every instance: a
  // namespace's member or one of a class that is no template, no specialization and in none (a dependent base's member is
  // the instance's). Until 2026-11-30 nothing named a scope there: `Priority::Normal` was codegen's "an unresolved
  // name", the checker silent (Unreal's `using LowLevelTasks::ETaskPriority;` in UE::Tasks).
  auto sameEverywhere = [](const Scope* home)
  {
    if (!home)
      return false;
    if (home->kind == ScopeKind::Namespace)
      return true;
    for (const Decl* d = home->owner; d; d = d->parent)
      if (!d->templateParams.empty() || (d->flags & DF_Specialization) ||
          (d->kind == NodeKind::ClassDecl && !static_cast<const ClassDecl*>(d)->instanceParams.empty()))
        return false;
    return true;
  };
  auto usingScope = [&](const Decl* d, Lookup& l)
  {
    for (int hops = 0; d && d->kind == NodeKind::UsingNameDecl && !static_cast<const UsingNameDecl*>(d)->isEnum && hops < 8; ++hops)
    {
      Lookup target = usingTarget(static_cast<const UsingNameDecl*>(d), depth + 1);
      if (target.found == Found::No || target.found == Found::Dependent || target.ambiguousWith || !sameEverywhere(target.foundIn))
        return false;
      if (namesScope(target.decl) && target.decl->kind != NodeKind::TemplateParamDecl)
      {
        // (what another base has of the name stays beside it: B's Inner in `struct Two : A, B` with A's `using Z::Inner;`)
        target.ambiguousWith = l.ambiguousWith;
        target.ambiguousIn = l.ambiguousIn;
        target.twiceIn = l.twiceIn;
        target.twiceOf = l.twiceOf;
        l = target;
        return true;
      }
      d = target.decl;
    }
    return false;
  };
  // (qualifierOnly) A using-declaration of a type that differs from instance to instance: one that a class template declares,
  // `using Super::AllocatorType;` with `using Super = TCompactSetBase<...>;`, or a parameter's, `using typename T::Kind;`. The
  // declaration itself, so that lookupWritten takes the type under the arguments of the instance whose member the name is
  // (until 2026-12-01 none: Unreal's `AllocatorType::RequireRangeCheck` in TCompactSet::RangeCheck was no name; until 2026-12-23
  // an alias alone: "'Kind::two' is not declared" for `using Shape<i32>::Kind;` of an enumeration).
  auto usingOfInstances = [&](const Decl* d)
  {
    bool varies = false;
    for (int hops = 0; d && d->kind == NodeKind::UsingNameDecl && !static_cast<const UsingNameDecl*>(d)->isEnum && hops < 8; ++hops)
    {
      const Lookup target = usingTarget(static_cast<const UsingNameDecl*>(d), depth + 1);
      if (target.found == Found::Dependent)
        return d->parent && d->parent->kind == NodeKind::ClassDecl;
      if (target.found != Found::Member || target.ambiguousWith || !target.foundIn || target.foundIn->kind != ScopeKind::Class)
        return false;
      varies = varies || !sameEverywhere(target.foundIn);
      if (namesScope(target.decl) && target.decl->kind != NodeKind::TemplateParamDecl)
        return varies;
      d = target.decl;
    }
    return false;
  };
  // (namespaceOnly) Whether a declaration is a namespace, or an alias of one: l is it then.
  auto namesNamespace = [&](Decl* d, Scope* of, Lookup& l)
  {
    if (!d || (d->kind != NodeKind::NamespaceDecl && d->kind != NodeKind::UsingAliasDecl))
      return false;
    Scope* named = of ? of : d->ownScope ? d->ownScope : scopeOfEntry(Entry{d, nullptr}, depth + 1);
    if (!named || named->kind != ScopeKind::Namespace)
      return false;
    l.decl = d;
    l.scope = named;
    l.overloads = nullptr;
    return true;
  };
  // A scope's entry of the name, or (qualifierOnly) the one of them that names a scope, or (namespaceOnly) a namespace.
  auto found = [&](Lookup& l)
  {
    if (self && l.decl == self)
    {
      const Entry* beside = besideOwn(l.overloads, self);
      if (!beside)
      {
        l = Lookup{};
        return false;
      }
      l.decl = beside->decl;
      l.scope = beside->scope ? beside->scope : scopeOfEntry(*beside, depth + 1);
    }
    if (namespaceOnly)
    {
      if (namesNamespace(l.decl, l.scope, l))
        return true;
      if (l.overloads)
        for (const Entry& e : *l.overloads)
          if (namesNamespace(e.decl, e.scope, l))
            return true;
      l = Lookup{};
      return false;
    }
    if (!qualifierOnly || namesScope(l.decl) || usingScope(l.decl, l) || usingOfInstances(l.decl))
      return true;
    if (l.overloads)
      for (const Entry& e : *l.overloads)
      {
        if (namesScope(e.decl))
        {
          l.decl = e.decl;
          l.scope = e.scope ? e.scope : scopeOfEntry(e, depth + 1);
          return true;
        }
        if (e.decl != l.decl && usingScope(e.decl, l))
          return true;
      }
    l = Lookup{};
    return false;
  };
  // A parameter of a class template around the name, which the locals hold (declContextFor, a function's walk): a member
  // of the classes from the name's up to that template, or of their bases that do not depend on the parameters, hides
  // it, the parameters' scope being outside the class's ([temp.local] 9: `Element element;` in `template<typename
  // Element> struct Shadowed : Plain` is Plain::Element, where the parameter was taken, silently); so a parameter of an
  // out-of-line member definition that stands for its class's (outOfLineParamClass). A function template's own
  // parameters are inside its class, and no member hides them.
  auto hiddenByMember = [&](const Decl* param, Lookup& member)
  {
    // (most are functions' own: until 2026-12-29 each was looked for in every scope around it and in outOfLineParamClass, 2.4 % of
    // the processor time of Blender's clean debug build)
    if (param->kind == NodeKind::TemplateParamDecl)
      if (auto* p = static_cast<const TemplateParamDecl*>(param); p->of && p->of->kind != NodeKind::ClassDecl && !p->forItsClass)
        return false;
    Scope* owner = nullptr;
    for (Scope* s = context; s && !owner; s = s->parent)
      if (std::find(s->templateParams.begin(), s->templateParams.end(), param) != s->templateParams.end())
        owner = s; // (a class template's scope: no other holds parameters)
    // A parameter of an out-of-line member definition that stands for its class's: hidden where the name is in that
    // class, in the definition's parameters and body ([temp.local] 7: `B b;` in `template <typename B> usize A<B>::f()`
    // is A's member B), not in its return type, which is written before the class's name and not in it.
    if (!owner)
      if (auto it = outOfLineParamClass.find(param); it != outOfLineParamClass.end())
        for (Scope* s = context; s && !owner; s = s->parent)
          if (s == it->second)
            owner = s;
    for (Scope* s = context; owner && s; s = s->parent)
    {
      Lookup l;
      if (s->kind != ScopeKind::Namespace && lookupInClassAround(s, symbol, l, depth, false, nullptr, qualifierOnly) && found(l))
      {
        member = l;
        return true;
      }
      if (l.absent)
      {
        member = absentStop(l);
        return true;
      }
      if (s == owner)
        break;
    }
    return false;
  };
  // Whether param, a parameter of a class template around the name that is called so there, has another name or none where the
  // name is: in a member's definition outside the template, whose header names the parameters ([basic.scope.temp]). Until
  // 2026-12-23 both names found it: with `struct T { ... };` in the program, `T` in `template<typename U> i32 Box<U>::count
  // = i32(sizeof(T));` was the argument of `template<typename T> struct Box`, silently.
  // (Looked for once, and only where a parameter is found or the search comes to a class: most names are neither.)
  // Or the name is in the base clause of a member class defined so, or in its alignment, which are looked up from around the class
  // (pushHeaderNames: the names of its header are locals there): the class. Until 2026-12-29 the template's names were found there
  // too: `template<typename Head> struct Row<Head>::Inner : Number<sizeof(First)>` took the First of `template<typename First>
  // struct Row` before the program's, silently.
  const Decl* definitionAround = nullptr;
  bool definitionKnown = !locals || (renamedHeaders.empty() && !anyHeaderParams);
  auto renamedIn = [&]
  {
    if (!definitionKnown)
    {
      definitionKnown = true;
      const Scope* own = locals->code && locals->code->kind == NodeKind::ClassDecl ? locals->code->ownScope : nullptr;
      const Scope* inside = own && !own->headerParams.empty() ? context : nullptr;
      while (inside && inside != own)
        inside = inside->parent;
      if (own && !own->headerParams.empty() && !inside)
        return definitionAround = locals->code;
      definitionAround = outsideDefinitionAround(locals->code);
      if (definitionAround && !renamedHeaders.count(definitionAround->templateParams[0]))
        definitionAround = nullptr;
    }
    return definitionAround;
  };
  auto namedOtherwise = [&](const Decl* param)
  {
    if (!anyHeaderParams && !renamedIn())
      return false;
    if (const Decl* definition = renamedIn(); definition && definition->kind == NodeKind::ClassDecl)
    {
      const Span<Decl*> params = effectiveParams(const_cast<Decl*>(definition));
      return std::find(params.begin(), params.end(), param) != params.end() && parameterByHeader(definition->ownScope, symbol, nullptr) != param;
    }
    for (Scope* s = context; s; s = s->parent)
    {
      if (!s->headerParams.empty() && !renamedIn())
      {
        const Span<Decl*> params = effectiveParams(s->owner);
        return std::find(params.begin(), params.end(), param) != params.end() && parameterByHeader(s, symbol, nullptr) != param;
      }
      if (std::find(s->templateParams.begin(), s->templateParams.end(), param) != s->templateParams.end())
        return renamedIn() != nullptr;
    }
    return false;
  };
  // The locals below `from` down to `to`, the innermost first.
  auto inLocals = [&](size_t from, size_t to)
  {
    for (size_t i = from; i-- > to;)
    {
      const LocalStack::Item& item = locals->items[i];
      if (item.symbol != symbol)
        continue;
      if (item.decl && item.decl->kind == NodeKind::TemplateParamDecl && namedOtherwise(item.decl))
        continue;
      if (namespaceOnly)
      {
        Lookup alias; // (`namespace shorter = some::longer;` in a block)
        if (!namesNamespace(item.decl, nullptr, alias))
          continue;
        out = alias;
        out.found = Found::Local;
        return true;
      }
      if (qualifierOnly && !namesScope(item.decl))
      {
        // (a block's using-declaration whose target is itself one: Walker::declareLocal pushes what it names, which may be
        // another using-declaration's name)
        if (Lookup target; usingScope(item.decl, target))
        {
          out = target;
          return true;
        }
        continue;
      }
      Decl* d = item.decl;
      if (d->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(d)->isEnum)
      {
        // A block's using-declaration of functions (Walker::declareLocal): the overload set it
        // names, which hides the outer scopes' functions of the name in the block
        // ([namespace.udecl]; until 2026-11-05 the global function of the name was called),
        // together with what the block's other ones of the name before it bring.
        Lookup target = usingTarget(static_cast<UsingNameDecl*>(d), depth + 1);
        for (auto* u = static_cast<UsingNameDecl*>(d)->besideInBlock; u; u = u->besideInBlock)
          if (Lookup beside = usingTarget(u, depth + 1); beside.decl)
            target = target.decl ? sameNameTogether(beside, target, depth + 1) : beside;
        if (!target.decl)
          continue;
        out = target;
        return true;
      }
      out = Lookup{}; // (nothing of a scope searched before)
      if (d->kind == NodeKind::TemplateParamDecl && hiddenByMember(d, out))
        return true;
      out.decl = d;
      out.found = d->kind == NodeKind::TemplateParamDecl ? Found::Dependent : Found::Local;
      if (d->ownScope)
        out.scope = d->ownScope;
      return true;
    }
    return false;
  };
  // In a member function of a class declared in a function body, the function's locals come after
  // the class's scope, its members and bases ([basic.lookup.unqual]): `int value = 3; class Local {
  // int value = 7; int get() { return value; } };` is the member (until 2026-11-05 the local, which
  // codegen built as a global). The locals of each such class's function are searched once the
  // search has passed the class's scope (LocalStack::classFrames), the innermost that the context is in (a base clause of a
  // class is not in that class); where the search passes none (a lookup from another context), every local comes first.
  size_t frames = 0;
  if (locals && !locals->classFrames.empty())
    for (Scope* s = context; s && !frames; s = s->parent)
      for (size_t k = locals->classFrames.size(); k > 0 && !frames; --k) // (of an enumeration too: its functions name its enumerators)
        if (s == locals->classFrames[k - 1].classScope)
          frames = k;
  if (locals && inLocals(locals->items.size(), frames ? locals->classFrames[frames - 1].floor : 0))
    return out;
  // The declarations of the name at the namespace s that are private to lists of functions and classes the code is of
  // (design.md 15), joined to l, what the search finds there (nothing, where the name is absent): they hide nothing, and
  // nothing hides them.
  const bool listed = mayBeListed(symbol);
  auto withListed = [&](Scope* s, const Lookup& l)
  {
    Lookup theirs;
    if (!listed || !lookupListed(symbol, s->privateTo ? s->parent : s, context, locals, theirs, depth) || !found(theirs))
      return l;
    return l.decl ? sameNameTogether(l, theirs, depth) : theirs;
  };
  // Past the locals, the scope chain's answer, kept for the name, the context and the file (keptChain), unless the
  // locals take part in it: a local class's frames past whose scope the search comes, a block's using-directive; or the
  // code does, of whose function or class the answer is (a name private to a list), which is one instance's (an explicit
  // specialization of a class template's member), or which is the type of the name's own alias; a definition that names its
  // template's parameters otherwise has no other answer for a name that is none of theirs.
  const Decl* specialization = locals ? specializedMemberAround(locals->code) : nullptr;
  if (!chainAsked && !frames && !listed && !specialization && !self && answersKept.load(std::memory_order_relaxed) &&
      !(locals && std::any_of(locals->items.begin(), locals->items.end(), [](const LocalStack::Item& i) { return i.symbol == LocalStack::usingDirective; })))
    if (Lookup kept = keptChain(symbol, context, locals, qualifierOnly, namespaceOnly);
        !kept.decl || kept.decl->kind != NodeKind::TemplateParamDecl || !renamedIn())
      return kept;
  // A using-directive makes the nominated namespace's names visible as if declared in the nearest namespace enclosing
  // both the directive and that namespace ([namespace.udir] 2), and those of the namespaces its own directives nominate,
  // transitively, each in the nearest namespace enclosing both the directive and that one ([namespace.udir] 4): lexit's
  // names, which blender::gpu::shader's `using namespace shader::parser;` reaches through parser's `using namespace
  // lexit;`, are the global namespace's there, which blender's own hide (until 2026-12-08 they were found in
  // blender::gpu::shader, its Vector lexit's, and of a function both declare, lexit's was called silently). A function's
  // `using namespace Helpers;` is its namespace's, which the search reaches first: its names are visible from there on
  // the same way (until 2026-12-08 they were the function's namespace's, whatever namespace encloses Helpers).
  bool usingsTried = !locals;
  std::vector<std::pair<Scope*, Scope*>> nominated; // (the namespace their names are visible in, the nominated namespace)
  // (the namespaces scopes holds, nominated by directives of the namespace s, and those their directives nominate, each
  // once: where the innermost directive that reaches it puts it)
  auto nominate = [&](Scope* s, const std::vector<Scope*>& scopes)
  {
    std::vector<Scope*> queue(scopes.rbegin(), scopes.rend());
    while (!queue.empty())
    {
      Scope* v = queue.back();
      queue.pop_back();
      if (std::any_of(nominated.begin(), nominated.end(), [&](const std::pair<Scope*, Scope*>& n) { return n.second == v; }))
        continue;
      nominated.push_back({enclosingBoth(s, v), v});
      const std::vector<Scope*>& further = nominatedBy(v, depth + 1);
      queue.insert(queue.end(), further.rbegin(), further.rend());
    }
  };
  // (the namespaces the directives of the blocks around the name nominate, the innermost first)
  auto localUsingScopes = [&]()
  {
    std::vector<Scope*> scopes;
    for (size_t i = locals->items.size(); i-- > 0;)
      if (locals->items[i].symbol == LocalStack::usingDirective)
        scopes.push_back(locals->items[i].decl->ownScope);
    return scopes;
  };
  // What the directives nominate that say so at the namespace s, or in a block around the name where s is the first one.
  auto nominateAt = [&](Scope* s)
  {
    if (!usingsTried)
    {
      usingsTried = true;
      nominate(s, localUsingScopes());
    }
    // A namespace's using-directive makes the nominated namespace's names visible as if declared
    // in the nearest namespace enclosing both ([namespace.udir]): found there, beside its own
    // names (a name both declare is ambiguous, functions of it are one overload set: `twice(x)` with
    // ::twice(double) and Helpers::twice(int)), and hidden by what the namespaces in between declare.
    if (!s->usingDirectives.empty())
      nominate(s, nominatedBy(s, depth));
    // A file's private using-directive (`private using namespace tvg;`, design.md 15) is the namespace's it is written in
    // for that file alone: the names it finds are visible here, as the namespace's own directive's are, from the file's
    // code only (a converted C++ header's directive, which C++ has in the translation units that read the header).
    if (s == &root || anyNamespacePrivate.load(std::memory_order_relaxed))
      if (Scope* mine = filePrivateScopeIn(nameFile(), s); mine && !mine->usingDirectives.empty())
        nominate(s, nominatedBy(mine, depth));
  };
  // The scopes where the nominated namespace u has names for the file, the narrowest first, each given to each until one returns true
  // (then true): its file's private names there (as its own there: a function's `using namespace blender::ed::greasepencil;`
  // sees its file's private GREASE_PENCIL_OT_select_all there, design.md 15), its packages' and its library's, u's own.
  auto eachViewOf = [&](Scope* u, auto&& each)
  {
    if (u != &root && !u->library && anyNamespacePrivate.load(std::memory_order_relaxed))
      if (Scope* mine = filePrivateScopeIn(nameFile(), u); mine && each(mine))
        return true;
    if (u != &root && !u->library && eachAudienceScopeIn(nameFile(), u, each))
      return true;
    return each(u);
  };
  // l, what the search finds at the namespace s, a narrower audience's functions, there or in a namespace nominated there: with the
  // scopes where the directives find functions of the name, which a call has beside them (Lookup::nominated). Until 2026-12-28 a
  // file's private function hid those: `private using namespace O;` and a private pick(f64), and pick(1) called that one where O
  // has a pick(i32), silently.
  auto withNominated = [&](Scope* s, Lookup l)
  {
    if (!l.decl || l.ambiguousWith || (l.decl->kind != NodeKind::FunctionDecl && l.decl->kind != NodeKind::UsingNameDecl))
      return l;
    nominateAt(s);
    std::vector<Scope*> views;
    for (auto& [at, u] : nominated)
      if (at == s)
      {
        const size_t before = views.size();
        eachViewOf(u, [&](Scope* view)
        {
          if (Lookup one; lookupInScope(view, symbol, one, depth + 1, false) && found(one))
            views.push_back(view);
          return false;
        });
        if (views.size() > before && views.back() != u)
          views.push_back(u); // (the end of u's)
        if (Lookup theirs; listed && lookupListed(symbol, u, context, locals, theirs, depth + 1) && found(theirs))
          l = sameNameTogether(l, theirs, depth);
      }
    if (views.empty())
      return l;
    std::lock_guard lock(nominatedViewsMutex);
    const auto [kept, added] = nominatedViewNumbers.try_emplace(std::move(views), uint32_t(nominatedViews.size() + 1));
    if (added)
      nominatedViews.push_back(&kept->first);
    l.nominated = kept->second;
    return l;
  };
  const Scope* header = nullptr; // the member class around the name whose definition outside its template names the parameters
  for (Scope* s = context, *passed = nullptr; s; passed = s, s = s->parent)
  {
    if (!header && !s->headerParams.empty() && !renamedIn())
      header = s;
    // Past a local class's scope: the locals of the function it is declared in (down to the
    // floor of the class around that function, if it is a member function of a local class too).
    while (frames && passed == locals->classFrames[frames - 1].classScope)
    {
      size_t from = locals->classFrames[--frames].floor;
      if (inLocals(from, frames ? locals->classFrames[frames - 1].floor : 0))
        return out;
    }
    // A package's or a library's names (design.md 15), around its class or its function's code: searched at the namespace
    // they stand before, after the file's private names there, as all of the audience's code has them.
    if (s->audience)
      continue;
    // The file's private names (design.md 15) hide the global ones of the same spelling (in a
    // scoped library's file, the library's: design.md 16), and those it declares in a namespace the
    // namespace's; then its packages' and its library's names, the narrowest first.
    if (s == &root || s->library ||
        (s->kind == ScopeKind::Namespace && !s->privateTo &&
         (anyNamespacePrivate.load(std::memory_order_relaxed) || anyAudience.load(std::memory_order_relaxed))))
    {
      if (Scope* own = filePrivateScopeIn(nameFile(), s); own && own != passed)
      {
        if (lookupInScope(own, symbol, out, depth, false) && found(out))
          return withListed(s, withNominated(s, out));
        if (out.absent)
          return withListed(s, absentStop(out));
      }
      if (eachAudienceScopeIn(nameFile(), s, [&](Scope* own) { return (lookupInScope(own, symbol, out, depth, false) && found(out)) || out.absent; }))
        return withListed(s, found(out) ? withNominated(s, out) : absentStop(out));
    }
    if (s->kind != ScopeKind::Namespace)
    {
      if (namespaceOnly)
        continue; // (a class has no namespace)
      // A class around the name: its own members and its bases', but not those of a base that depends
      // on its template parameters, which C++ looks for where the template is written ([temp.dep] 3;
      // design.md 23c: `this->x` reaches them). (Until 2026-11-07 the primary template's member was
      // taken, ahead of the global C++ takes: J's silent wrong answer.)
      // (in an explicit specialization of a member the class template's parameters are no names: until 2026-12-23 `T` was the
      // instance's argument there, silently where the program has a type `T`)
      if (lookupInClassAround(s, symbol, out, depth, !specialization && !header && !renamedIn(),
                              specialization ? instanceOfMemberSpecialization(specialization) : nullptr, qualifierOnly, pastOwn && s == selfIn) &&
          found(out))
        return out;
      if (out.absent)
        return absentStop(out);
      // (a parameter by the name that the definition's header gives it, after the members of its template: [temp.local] 7)
      if (Decl* param = header && !specialization ? parameterByHeader(header, symbol, s) : nullptr)
      {
        out = Lookup{};
        out.decl = param;
        out.found = Found::Dependent;
        return out;
      }
      continue;
    }
    nominateAt(s);
    Lookup own;
    bool ownFound = lookupInScope(s, symbol, own, depth, false) && found(own);
    if (ownFound && s->privateTo) // (the file's private names, around their own code: the namespace's directives find names there too)
      return withListed(s, withNominated(s->parent, own));
    Lookup via;
    bool viaFound = false;
    bool narrower = false; // whether a narrower audience's names there hide wider ones
    for (auto& [at, u] : nominated)
    {
      if (at != s)
        continue;
      Lookup one;
      bool hit = eachViewOf(u, [&](Scope* view)
      {
        one = Lookup{};
        const bool here = lookupInScope(view, symbol, one, depth + 1, false) && found(one);
        narrower = narrower || (here && view != u);
        return here;
      });
      if (Lookup theirs; listed && lookupListed(symbol, u, context, locals, theirs, depth + 1) && found(theirs))
      {
        one = hit ? sameNameTogether(one, theirs, depth) : theirs;
        hit = true;
      }
      if (!hit)
        continue;
      via = viaFound ? sameNameTogether(via, one, depth) : one;
      viaFound = true;
    }
    // Converting C++, which compiles, what the level itself declares is what C++ finds: a directive that brings another entity of
    // the name is a source file's that C++ does not read here, as the conversion reads all of them at once. (Functions are one
    // overload set, C++ taking all of them where it reads the directive.)
    if (ownFound && viaFound && converting)
      if (const Decl* entity = throughUsing(own.decl, depth); entity && entity->kind != NodeKind::FunctionDecl)
        return withListed(s, own);
    if (viaFound)
    {
      const Lookup all = ownFound ? sameNameTogether(own, via, depth) : via;
      return withListed(s, narrower ? withNominated(s, all) : all);
    }
    if (ownFound)
      return withListed(s, own);
    if (own.absent)
      return withListed(s, absentStop(own));
    if (Lookup theirs = listed && !s->privateTo ? withListed(s, Lookup{}) : Lookup{}; theirs.decl)
      return theirs;
  }
  // (Classes the search never passed, which a scope chain without a namespace would leave: their
  // functions' locals all the same.)
  if (frames && inLocals(locals->classFrames[frames - 1].floor, 0))
    return out;
  if (!usingsTried && lookupInLocalUsings(symbol, *locals, out, depth) && found(out))
    return out;
  return out;
}

auto GlobalScope::Impl::parameterByHeader(const Scope* cls, uint32_t symbol, const Scope* of) -> Decl*
{
  const Span<Decl*> params = effectiveParams(cls->owner);
  for (size_t i = 0; i < cls->headerParams.size() && i < params.size(); ++i)
    if (static_cast<TemplateParamDecl*>(cls->headerParams[i])->name == symbol &&
        (!of || std::find(of->templateParams.begin(), of->templateParams.end(), params[i]) != of->templateParams.end()))
      return params[i];
  return nullptr;
}

auto GlobalScope::Impl::outsideDefinitionAround(const Decl* code) -> const Decl*
{
  for (const Decl* d = code; d && d->kind != NodeKind::NamespaceDecl; d = d->parent)
    if (!d->templateParams.empty() &&
        (d->kind == NodeKind::FunctionDecl ? static_cast<const FunctionDecl*>(d)->name.parts.size() > 1
                                           : d->kind == NodeKind::VariableDecl && static_cast<const VariableDecl*>(d)->name.parts.size() > 1))
      return d;
  return nullptr;
}

auto GlobalScope::Impl::keptChain(uint32_t symbol, Scope* context, const LocalStack* locals, bool qualifierOnly, bool namespaceOnly) -> Lookup
{
  ChainKey key{symbol, qualifierOnly, namespaceOnly, context, privateFileFor(context, locals)};
  if (context && context->privateTo && context->privateTo == key.file)
    key.context = context->parent; // (the file's private names there stand before the namespace's for it: one answer)
  size_t hash = ChainKeyHash()(key);
  KeptShard<ChainAnswer>& shard = chainShards[(hash >> 52) % std::size(chainShards)];
  auto same = [&key](const ChainAnswer& a) { return a.key == key; };
  if (const ChainAnswer* hit = shard.find(hash, same))
  {
    replayUses(hit->uses);
    if (!cachedNestingFits(hit->needed))
      return Lookup{};
    return hit->found;
  }
  CollectUses collected;
  CachedEvaluation evaluation;
  if (!evaluation.ok)
    return Lookup{};
  uint64_t cuts = lookupCuts;
  const LocalStack ofFile(key.file);
  computingChain = true;
  Lookup found = lookupUnqualified(symbol, key.context, &ofFile, 0, qualifierOnly, namespaceOnly);
  if (!evaluation.tripped() && !evaluation.cutFromOutside() && lookupCuts == cuts)
    shard.keep(std::make_unique<ChainAnswer>(ChainAnswer{key, hash, found, collected.uses, evaluation.needed()}), same);
  return found;
}

// Frees what shards of kept answers held: on a thread of its own where it is much, the whole program's after a build from scratch (0.05 s
// in a program of 4,600 files).
template<typename Held>
static void freeApart(std::vector<Held> held)
{
  size_t count = 0;
  for (const Held& h : held)
    count += h.answers.size();
  if (count >= 4096)
    std::thread([held = std::move(held)]() mutable { held.clear(); }).detach();
}

auto GlobalScope::Impl::forgetKeptAnswers() -> void
{
  std::vector<KeptShard<ChainAnswer>::Held> chains;
  for (KeptShard<ChainAnswer>& shard : chainShards)
    chains.push_back(shard.take());
  freeApart(std::move(chains));
  writtenShard.forget();
  forgetDeclaredAnswers();
}

// The answers of declared types go, which every edit forgets before its walks ask for any (beginRewalk). Those of the scope chains go
// where they are many, a whole program's after a build from scratch: an edit of a function's code forgets none, and the next one is as
// like as not of the same function, whose walk finds the few that this one's left (1 ms in a program of 4,600 files, 7 ms without them).
auto GlobalScope::Impl::releaseKeptAnswers() -> void
{
  size_t chains = 0;
  for (KeptShard<ChainAnswer>& shard : chainShards)
    chains += shard.size();
  if (chains >= 65536)
    forgetKeptAnswers();
  else
    forgetDeclaredAnswers();
}

auto GlobalScope::Impl::forgetDeclaredAnswers() -> void
{
  std::vector<KeptShard<UseAnswer>::Held> used;
  for (KeptShard<UseAnswer>& shard : useShards)
    used.push_back(shard.take());
  freeApart(std::move(used));
  std::vector<KeptShard<AskedAnswer>::Held> asked;
  for (KeptShard<AskedAnswer>& shard : askedShards)
    asked.push_back(shard.take());
  freeApart(std::move(asked));
  for (KeptShard<PatternsAnswer>& shard : patternShards) // (one for each partial specialization)
    shard.forget();
  std::vector<KeptShard<DeclaredAnswer>::Held> declared;
  for (KeptShard<DeclaredAnswer>& shard : declaredShards)
    declared.push_back(shard.take());
  freeApart(std::move(declared));
  std::vector<KeptShard<SpecialAnswer>::Held> special;
  for (KeptShard<SpecialAnswer>& shard : specialShards)
    special.push_back(shard.take());
  freeApart(std::move(special));
}

auto GlobalScope::Impl::enclosingBoth(Scope* a, Scope* b) -> Scope*
{
  for (Scope* x = a; x; x = x->parent)
    if (x->kind == ScopeKind::Namespace)
      for (Scope* y = b; y; y = y->parent)
        if (y == x)
          return x;
  Scope* root = a;
  while (root && root->parent)
    root = root->parent;
  return root;
}

auto GlobalScope::Impl::usingTarget(const UsingNameDecl* u, int depth) -> Lookup
{
  static thread_local std::vector<std::pair<const UsingNameDecl*, int>> underWay; // (each with its level, cachedLevels)
  for (const auto& [target, level] : underWay)
    if (target == u)
      return cutLookup(level), Lookup{};
  underWay.push_back({u, cachedLevels});
  Lookup target = namedByUsing(u, depth);
  if (target.found == Found::Global)
    target = withNamespaceUsings(target, depth + 1);
  // The functions private to the file it is written in, or to its package or library, beside the wider ones of the name, as a
  // call there has them (design.md 15). Until 2026-12-22 the narrowest audience's alone, so that `using ::count;` in a
  // namespace of a file with a private count(f64) named no global count(i32): count(3) there called the private one, silently
  // (kpp/using_declaration_names_private_and_global_functions).
  if (besideWider(target))
    target = privateBesideGlobals(target, functionSymbol(u->name), depth + 1);
  underWay.pop_back();
  return target;
}

auto GlobalScope::Impl::namedByUsing(const UsingNameDecl* u, int depth, Scope* scope) -> Lookup
{
  auto* d = const_cast<UsingNameDecl*>(u);
  const LocalStack ofDeclaration = namesAround(d);
  return lookupQualified(u->name, scope ? scope : lexicalScopeOf(d), &ofDeclaration, depth, instanceSubstOf(u));
}

auto GlobalScope::Impl::throughUsing(Decl* d, int depth, bool* dependent) -> Decl*
{
  if (!d || d->kind != NodeKind::UsingNameDecl || static_cast<UsingNameDecl*>(d)->isEnum || depth > 8)
    return d;
  Lookup target = usingTarget(static_cast<UsingNameDecl*>(d), depth + 1);
  if (dependent && target.found == Found::Dependent)
    *dependent = true;
  return target.decl ? throughUsing(target.decl, depth + 1, dependent) : d;
}

auto GlobalScope::Impl::sameNameTogether(const Lookup& a0, const Lookup& b0, int depth) -> Lookup
{
  const bool oneScope = a0.scope && a0.scope == b0.scope;
  if ((a0.decl == b0.decl && a0.overloads == b0.overloads) || (oneScope && !sharedByInstances(a0.scope)))
    return a0;
  Decl* entity = throughUsing(a0.decl, depth);
  Decl* const other = throughUsing(b0.decl, depth);
  const bool one = entity && entity == other;
  if (one && entity->kind != NodeKind::FunctionDecl)
    return a0;
  // Two names of one type are one ([namespace.udir] 6), and names of two instances of a class template, whose scope is one, are two.
  // (Until 2026-12-29 `Thing::V` of `using Thing = Box<i8>;` and `using Thing = Box<i16>;` in two namespaces that using-directives name
  // was the first one's, silently, and two aliases of i32 were ambiguous.)
  const auto aliased = [&](Decl* d) -> const Ty*
  {
    if (!d || !plainAliasType(d) || isNamespaceAlias(d))
      return nullptr;
    return outsideTemplates(d) ? declaredTypeOf(d, nullptr, depth + 1) : types.unknown();
  };
  const Ty *const type = aliased(entity), *const otherType = aliased(other);
  if (type && otherType && (type == otherType || (oneScope && (!type->isKnown() || !otherType->isKnown()))))
    return a0;
  // (a using-declaration of functions: the functions it names)
  Lookup a = withNamespaceUsings(a0, depth);
  Lookup b = withNamespaceUsings(b0, depth);
  auto onlyFunctions = [](const Lookup& l)
  {
    if (!l.decl || l.decl->kind != NodeKind::FunctionDecl)
      return false;
    if (l.overloads)
      for (const Entry& e : *l.overloads)
        if (!e.decl || e.decl->kind != NodeKind::FunctionDecl)
          return false;
    return true;
  };
  if (onlyFunctions(a) && onlyFunctions(b))
  {
    // (the one function first in both, and another beside it in one of them, `namespace relay { using one::pick; int
    // pick(char); }` and one: until 2026-12-22 the first of the two lookups was all that was found, and a call of a char
    // took one's pick(int) without a word where relay came second)
    auto inA = [&](const Entry& e) { return std::any_of(a.overloads->begin(), a.overloads->end(), [&](const Entry& o) { return o.decl == e.decl; }); };
    const bool noMore = one && (!a.overloads || !b.overloads || std::all_of(b.overloads->begin(), b.overloads->end(), inA));
    return noMore ? a0 : mergeOverloads(a, b);
  }
  if (one)
    return a0;
  Lookup out = a0;
  out.ambiguousWith = b0.decl;
  return out;
}

auto GlobalScope::Impl::lookupPastAlias(Decl* alias, uint32_t symbol, int depth) -> Lookup
{
  const LocalStack ofAlias = namesAround(alias);
  return depth > 24 ? Lookup{} : lookupUnqualified(symbol, lexicalScopeOf(alias), &ofAlias, depth + 1);
}

namespace
{
  // The unnamed namespace (not inline) d is a member of, or null: past inline namespaces, whose names argument-dependent
  // lookup finds through the namespace around them ([basic.lookup.argdep] 3), and past classes.
  const NamespaceDecl* unnamedNamespaceOf(const Decl* d)
  {
    for (const Decl* p = d ? d->parent : nullptr; p; p = p->parent)
      if (p->kind == NodeKind::NamespaceDecl && !static_cast<const NamespaceDecl*>(p)->isInline)
        return static_cast<const NamespaceDecl*>(p)->name == UINT32_MAX ? static_cast<const NamespaceDecl*>(p) : nullptr;
    return nullptr;
  }
}

auto GlobalScope::Impl::keepArgumentDependent(Lookup& l, const std::vector<const NamespaceDecl*>& unnamed) -> bool
{
  // (two unnamed namespaces of one file in one namespace are one namespace, [namespace.unnamed] 1)
  auto found = [&](const Decl* d) {
    const NamespaceDecl* u = d && d->kind == NodeKind::FunctionDecl ? unnamedNamespaceOf(d) : nullptr;
    return !u || std::any_of(unnamed.begin(), unnamed.end(), [&](const NamespaceDecl* a) { return a == u || (a->file == u->file && a->ownScope == u->ownScope); });
  };
  if (!l.overloads)
    return found(l.decl);
  size_t kept = size_t(std::count_if(l.overloads->begin(), l.overloads->end(), [&](const Entry& e) { return found(e.decl); }));
  if (kept == l.overloads->size())
    return true;
  if (!kept)
    return false;
  std::vector<const void*> key(unnamed.begin(), unnamed.end());
  std::sort(key.begin(), key.end());
  std::lock_guard lock(adlOverloadsMutex);
  std::unique_ptr<std::vector<Entry>>& set = adlOverloads[{l.overloads, std::move(key)}];
  if (!set)
  {
    set = std::make_unique<std::vector<Entry>>();
    for (const Entry& e : *l.overloads)
      if (found(e.decl))
        set->push_back(e);
  }
  l.overloads = set.get();
  if (!found(l.decl))
    l.decl = set->front().decl;
  return true;
}

auto GlobalScope::Impl::associatedTypes(const Ty* t, std::vector<const Ty*>& out, std::vector<const Ty*>* templates, std::vector<const Ty*>* without) -> void
{
  std::vector<const Ty*> visited;
  associatedTypes(t, out, templates, visited, 0, without);
}

// Until 2026-12-24 the class around brought all that is associated with it, the classes further out, their bases and arguments,
// and so did a base: `found(Outer::Middle::Inner{}, 1)` called Outer's hidden friend, silently, where C++ calls the function that
// it finds without. The arguments of an explicit specialization (`Pick<Key>` with `template<> struct Pick<Key>`), the packs of a
// partial one and the namespace that a lambda is written in brought nothing.
auto GlobalScope::Impl::associatedTypes(const Ty* t, std::vector<const Ty*>& out, std::vector<const Ty*>* templates,
                                        std::vector<const Ty*>& visited, int depth, std::vector<const Ty*>* without) -> void
{
  if (!t || depth > maxNestedLevels)
    return;
  t = types.unqualified(types.stripRef(t));
  while (t && (t->kind == TyKind::Pointer || t->kind == TyKind::Array))
    t = t->inner ? types.unqualified(t->inner) : nullptr;
  // A function's: those of its parameter types and its result type, a pointer to a member's: those of its
  // class and of the member's type ([basic.lookup.argdep] 3.3 to 3.5): `f(&ns::takesX)` finds ns::f
  // (it was "'f' is not declared", thread E's battery a5).
  if (t && (t->kind == TyKind::Function || t->kind == TyKind::MemberPointer))
  {
    for (const Ty* p : t->args)
      associatedTypes(p, out, templates, visited, depth + 1, without);
    associatedTypes(t->inner, out, templates, visited, depth + 1, without);
    return;
  }
  if (!t || !t->decl || (t->kind != TyKind::Class && t->kind != TyKind::Enum && t->kind != TyKind::Lambda))
    return;
  // (The associated classes are a graph, not a tree: `class Robot : Hook<Robot>` is its own base's argument.)
  if (std::find(visited.begin(), visited.end(), t) != visited.end())
    return;
  visited.push_back(t);
  auto add = [](std::vector<const Ty*>& to, const Ty* associated)
  {
    if (std::find(to.begin(), to.end(), associated) == to.end())
      to.push_back(associated);
  };
  // (whose class around is one: an instance, or a class that is no template)
  auto addAround = [&](const Ty* member)
  {
    if (member->decl->parent && member->decl->parent->kind == NodeKind::ClassDecl && !types.isDependent(member))
      add(out, types.unqualified(enclosingInstance(member, depth + 1)));
  };
  add(out, t);
  const bool open = types.isDependent(t);
  // (Until 2026-12-22 the class around was made of the member's arguments as they stand: for `enum { Sizes = sizeof...(Is) };` in
  // `struct Layout<std::Tuple<Ts...>, std::IndexSequence<Is...>>` a Layout whose first pack held every argument, an instance
  // of nothing the program names, whose static assertions could not be evaluated: abseil's layout.h.)
  if (t->kind != TyKind::Lambda)
    addAround(t);
  if (t->kind != TyKind::Class)
    return;
  std::vector<const Ty*> derived{t}; // (and its bases, direct and indirect)
  for (size_t i = 0; i < derived.size(); ++i)
    if (ClassDecl* def = open ? nullptr : classDefinition(derived[i]))
    {
      std::vector<const Ty*> bases;
      bool leftOut = false;
      directBases(derived[i], def, bases, nullptr, associatedBases, &leftOut);
      if (leftOut && without && std::find(without->begin(), without->end(), derived[i]) == without->end())
        without->push_back(derived[i]);
      for (const Ty* b : bases)
        if (b = types.unqualified(b); std::find(derived.begin(), derived.end(), b) == derived.end())
        {
          derived.push_back(b);
          add(out, b);
        }
    }
  // (A template among the arguments, `Of<Row>`, names no instance of it, though the one of no arguments, `Row<>`, is the same type
  // here: it has no bases and no friends, and none of its static assertions is asked.)
  const Span<Decl*> params = primaryInstance(t, depth + 1)->decl->templateParams;
  const std::vector<const Ty*> own = ownArguments(t, depth + 1);
  for (size_t i = 0; i < own.size(); ++i)
  {
    const size_t k = paramOfWritten(params, i);
    if (k == params.size() || params[k]->kind != NodeKind::TemplateParamDecl || static_cast<TemplateParamDecl*>(params[k])->innerParams.empty())
      associatedTypes(own[i], out, templates, visited, depth + 1, without);
    else if (own[i] && own[i]->decl && own[i]->kind == TyKind::Class)
    {
      if (templates)
        add(*templates, own[i]);
      addAround(own[i]);
    }
  }
}

auto GlobalScope::Impl::associatedNamespaces(const Ty* argument, std::vector<Scope*>& out, std::vector<const NamespaceDecl*>* unnamed,
                                             std::vector<const Ty*>* without) -> void
{
  std::vector<const Ty*> associated, templates;
  associatedTypes(argument, associated, &templates, without);
  associated.insert(associated.end(), templates.begin(), templates.end());
  for (const Ty* t : associated)
    namespacesAround(t, out, unnamed);
}

auto GlobalScope::Impl::namespacesAround(const Ty* t, std::vector<Scope*>& out, std::vector<const NamespaceDecl*>* unnamed) -> void
{
  Scope* scope = t->kind == TyKind::Class ? classScopeOf(t) : t->decl->ownScope;
  // (A class only declared has no scope of its own: the scope around its declaration, where a file's private names stand
  // for the namespace they hide unless the class is private to that file, operandScopeOf. Until 2026-12-08 that file's
  // private scope, so that another file's call of a private function of its own, OpenSSL's sk_BIGNUM_num(const
  // STACK_OF(BIGNUM)*) of rsa_gen.c, found the declaring file's too and was ambiguous:
  // kpp/private_functions_of_two_files_for_a_class_only_declared.)
  Scope* s = scope ? scope->parent : operandScopeOf(t->decl);
  while (s && s->kind != ScopeKind::Namespace)
    s = s->parent;
  // (The global namespace is one as any other ([basic.lookup.argdep] 2): a program's `hashOf(Key)` for its global Key, from
  // a namespace with a hashOf of its own, or from std.) A class private to a file or an audience (design.md 15) is in the
  // names those have in a namespace, and in that namespace; an inline namespace's is in the one around it too
  // ([basic.lookup.argdep] 3). Until 2026-12-24 the innermost of the scopes alone: `show(key)` of a `private struct Key` and of a
  // class of an inline namespace did not find the namespace's functions.
  for (bool more = true; s && more; s = s->parent)
    if (s->kind == ScopeKind::Namespace)
    {
      if (std::find(out.begin(), out.end(), s) == out.end())
        out.push_back(s);
      more = s->privateTo || s->audience ||
             (s->parent && std::find(s->parent->inlineScopes.begin(), s->parent->inlineScopes.end(), s) != s->parent->inlineScopes.end());
    }
  if (const NamespaceDecl* u = unnamed ? unnamedNamespaceOf(t->decl) : nullptr; u && std::find(unnamed->begin(), unnamed->end(), u) == unnamed->end())
    unnamed->push_back(u);
}

auto GlobalScope::Impl::noteCall(const std::vector<const Ty*>& without, uint32_t symbol, const ParsedFile* file, const std::vector<Entry>& found,
                                 const std::vector<const Ty*>& argTypes) -> void
{
  std::vector<const void*> functions;
  for (const Entry& e : found)
    functions.push_back(e.decl);
  for (const Ty* cls : without)
    noteQuestion(cls, {BaseQuestion::Of::Function, symbol, file}, functions, argTypes);
}

auto GlobalScope::Impl::hiddenFriendsOf(ClassDecl* def, uint32_t symbol) -> const std::vector<Entry>*
{
  recordName(symbol); // (a hidden friend's changed name is read by name: GlobalScope::changedNameOf)
  // Most classes define no friend function: said without the lock, which argument-dependent lookup
  // took for every class it visits (47 to 62% of the resolve phase's waits at -j 32, 2026-11-03).
  int8_t state = def->hiddenFriendState.load(std::memory_order_acquire);
  if (state == 0)
  {
    bool any = false;
    for (Decl* m : def->members)
      any = any || (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Friend) && (m->flags & DF_Static));
    state = any ? 2 : 1;
    if (def->hiddenFriendState.exchange(state, std::memory_order_acq_rel) == 0)
    {
      std::lock_guard lock(hiddenFriendsMutex); // (once per class)
      hiddenFriendsDecided.push_back(def);
    }
  }
  if (state == 1)
    return nullptr;
  std::lock_guard lock(hiddenFriendsMutex);
  auto [it, added] = hiddenFriendSets.try_emplace({def, symbol});
  if (added)
  {
    std::vector<Entry> found;
    for (Decl* m : def->members)
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Friend) && (m->flags & DF_Static) &&
          functionSymbol(static_cast<FunctionDecl*>(m)->name) == symbol)
        found.push_back({m, nullptr});
    if (!found.empty())
      it->second = std::make_unique<std::vector<Entry>>(std::move(found));
  }
  return it->second.get();
}

auto GlobalScope::Impl::hiddenFriends(const Ty* t, uint32_t symbol, std::vector<HiddenFriends>& out, std::vector<const Ty*>* without) -> void
{
  std::vector<const Ty*> associated;
  associatedTypes(t, associated, nullptr, without);
  for (const Ty* cls : associated)
    if (ClassDecl* def = cls->kind == TyKind::Class && !types.isDependent(cls) ? classDefinition(cls) : nullptr)
      if (const std::vector<Entry>* entries = hiddenFriendsOf(def, symbol))
        if (std::none_of(out.begin(), out.end(), [&](const HiddenFriends& h) { return h.entries == entries && h.cls == cls; }))
          out.push_back({entries, cls});
}

auto GlobalScope::Impl::InstanceArgs::conflicting() const -> bool
{
  for (size_t i = 0; i < substs.size(); ++i)
    for (size_t j = i + 1; j < substs.size(); ++j)
      for (const Subst::Pair& p : substs[i].pairs)
        if (const Ty* other = substs[j].find(p.param); other && other != p.type)
          return true;
  return false;
}

auto GlobalScope::Impl::EntrySubsts::build(const InstanceArgs* instances, const Subst* shared) -> EntrySubsts*
{
  chosen = nullptr;
  chosenClass = nullptr;
  if (!instances || instances->empty())
    return nullptr;
  storage.clear();
  storage.reserve(instances->substs.size()); // (perEntry points into it)
  for (const Subst& own : instances->substs)
  {
    Subst s = own;
    if (shared)
      for (const Subst::Pair& p : shared->pairs)
        if (!s.find(p.param))
          s.pairs.push_back(p);
    storage.push_back(std::move(s));
  }
  perEntry.clear();
  classes.clear();
  for (int32_t k : instances->entry)
  {
    bool own = k >= 0 && size_t(k) < storage.size();
    perEntry.push_back(own ? &storage[k] : nullptr);
    classes.push_back(own && size_t(k) < instances->classes.size() ? instances->classes[k] : nullptr);
  }
  return this;
}

auto GlobalScope::Impl::hiddenFriendLookup(uint32_t symbol, const std::vector<const Ty*>& argTypes, Subst& subst, std::string* conflict,
                                           InstanceArgs* instances) -> Lookup
{
  Lookup out;
  std::vector<HiddenFriends> sets;
  std::vector<const Ty*> without;
  for (const Ty* a : argTypes)
    hiddenFriends(a, symbol, sets, &without);
  if (!without.empty())
  {
    std::vector<const void*> classes;
    for (const HiddenFriends& h : sets)
      classes.push_back(h.cls);
    for (const Ty* cls : without)
      noteQuestion(cls, {BaseQuestion::Of::Friend, symbol, nullptr}, classes, argTypes);
  }
  if (sets.empty())
    return out;
  if (instances)
  {
    // Each set's friends with its class's arguments (InstanceArgs), where two classes bind one parameter to two types: one
    // set of candidates, made here, the arguments the classes share in subst and the others bound to no type there.
    InstanceArgs found;
    for (const HiddenFriends& h : sets)
    {
      found.substs.push_back(substFor(h.cls));
      found.classes.push_back(h.cls);
    }
    if (found.conflicting())
    {
      found.owned = std::make_shared<std::vector<Entry>>();
      for (size_t k = 0; k < sets.size(); ++k)
        for (const Entry& e : *sets[k].entries)
        {
          found.owned->push_back(e);
          found.entry.push_back(int32_t(k));
        }
      for (const Subst& s : found.substs)
        for (const Subst::Pair& p : s.pairs)
          if (const Ty* had = subst.find(p.param); !had)
            subst.pairs.push_back(p);
          else if (had != p.type)
            for (Subst::Pair& q : subst.pairs)
              if (q.param == p.param)
                q.type = types.unknown();
      out.found = Found::Global;
      out.decl = found.owned->front().decl;
      out.overloads = found.owned.get();
      Scope* own = classScopeOf(sets[0].cls);
      for (Scope* sc = own ? own->parent : nullptr; sc; sc = sc->parent)
        if (sc->kind == ScopeKind::Namespace)
        {
          out.foundIn = sc;
          break;
        }
      *instances = std::move(found);
      return out;
    }
  }
  for (const HiddenFriends& h : sets)
    for (const Subst::Pair& p : substFor(h.cls).pairs)
      if (const Ty* had = subst.find(p.param); !had)
        subst.pairs.push_back(p);
      else if (had != p.type)
      {
        if (conflict)
          for (const HiddenFriends& other : sets)
            if (other.cls != h.cls && substFor(other.cls).find(p.param) == had)
            {
              *conflict = "the friend functions " + std::string(symbols.name(symbol)) + " of two instances of one class template, " +
                          types.toString(other.cls, &symbols) + " and " + types.toString(h.cls, &symbols) + ", are not supported in one call";
              break;
            }
        subst = {};
        return out;
      }
  for (const HiddenFriends& h : sets)
  {
    Lookup one;
    one.found = Found::Global;
    one.decl = h.entries->front().decl;
    one.overloads = h.entries;
    Scope* own = classScopeOf(h.cls);
    for (Scope* s = own ? own->parent : nullptr; s; s = s->parent)
      if (s->kind == ScopeKind::Namespace)
      {
        one.foundIn = s; // (a friend is a function of the class's namespace, which no lookup there finds)
        break;
      }
    out = out.decl ? mergeOverloads(out, one) : one;
  }
  return out;
}

auto GlobalScope::Impl::associatedFunctions(uint32_t symbol, Scope* ns, const ParsedFile* file, const std::vector<const NamespaceDecl*>& unnamed,
                                            const std::vector<Entry>** privateOnly) -> Lookup
{
  // In the global namespace, or a namespace the file declares private names in, as ordinary lookup has it: this file's
  // `private` functions first (design.md 15), beside the namespace's own of the name (privateBesideGlobals; until
  // 2026-12-13 those were none where the file had a private function of the name), and a call one of them takes and a
  // global one takes better the walk's error (privateOnly, Walker::reportPrivateTakenOver).
  Scope* in = ns;
  if (ns == &root || anyNamespacePrivate.load(std::memory_order_relaxed))
    if (Scope* own = filePrivateScopeIn(file, ns); own && own->find(symbol))
      in = own;
  // (then its packages' and its library's, design.md 15, the narrowest first; another audience's are no candidates)
  if (in == ns)
    eachAudienceScopeIn(file, ns, [&](Scope* theirs) { return theirs->find(symbol) && (in = theirs); });
  Lookup found;
  // (a conversion: a header's template finds what a source file has for itself where that file's arguments make its instance,
  // whichever file it is; a source file's code its own alone)
  auto every = converting && in == ns ? ownFunctions.find({ns, symbol}) : ownFunctions.end();
  if (Scope* own = every != ownFunctions.end() ? filePrivateScopeIn(file, ns) : nullptr; own && (!own->shards[0].map.empty() || !own->usingDirectives.empty()))
    every = ownFunctions.end();
  if (every != ownFunctions.end())
  {
    found.found = Found::Global;
    found.decl = every->second.front().decl;
    found.overloads = &every->second;
    found.foundIn = ns;
  }
  else if (!lookupInScope(in, symbol, found, 0, false))
    return Lookup{};
  // (the namespace's `using ::count;`: the functions it names. Until 2026-12-22 they were no candidates, so that another
  // namespace's function was called, silently: language/call_finds_functions_of_an_associated_namespaces_using_declaration)
  found = withNamespaceUsings(found, 0);
  if (!found.decl || found.decl->kind != NodeKind::FunctionDecl ||
      !keepArgumentDependent(found, unnamed)) // (not an unnamed namespace's function, unless an argument's class is of it)
    return Lookup{};
  if (privateOnly && !*privateOnly)
    *privateOnly = ofSeveralAudiences(found.overloads);
  if (in != ns)
    if (Lookup both = privateBesideGlobals(found, symbol, 0); both.overloads != found.overloads)
    {
      if (privateOnly && !*privateOnly)
        *privateOnly = both.overloads;
      found = both;
    }
  return found;
}

auto GlobalScope::Impl::functionsAround(uint32_t symbol, Scope* scope, const LocalStack* locals, const std::vector<Entry>** privateOnly) -> Lookup
{
  auto namespaceOf = [](Scope* s) // (a member of the name is no free function, and hides none)
  {
    while (s && s->kind != ScopeKind::Namespace)
      s = s->parent;
    return s;
  };
  // (the file whose private names the search sees, which the code's scope tells where locals do not: a namespace's is every file's)
  LocalStack code = LocalStack::unknown();
  if (!locals || !locals->writtenIn)
  {
    if (locals)
      code = *locals;
    code.writtenIn = privateFileFor(scope, locals);
    locals = &code;
  }
  Lookup l = withNamespaceUsings(lookupUnqualified(symbol, namespaceOf(scope), locals, 0), 0);
  // (a function that a false `when` leaves out hides none)
  for (Scope* s = !l.decl && l.absent && l.foundIn ? namespaceOf(l.foundIn->parent) : nullptr; s && !l.decl; s = namespaceOf(s->parent))
    if (Lookup further; lookupInScope(s, symbol, further, 0))
      l = withNamespaceUsings(further, 0);
  if (privateOnly)
    *privateOnly = ofSeveralAudiences(l.overloads);
  if (besideWider(l))
    if (Lookup both = privateBesideGlobals(l, symbol, 0); both.overloads != l.overloads)
    {
      if (privateOnly)
        *privateOnly = both.overloads;
      l = both;
    }
  return l;
}

auto GlobalScope::Impl::FreeCandidates::add(const Lookup& look) -> void
{
  if (!look.overloads)
  {
    if (look.decl && look.decl->kind == NodeKind::FunctionDecl && seen.insert(look.decl).second)
      all.push_back(Entry{look.decl, nullptr});
    return;
  }
  if (std::find(sets.begin(), sets.end(), look.overloads) != sets.end())
    return;
  sets.push_back(look.overloads);
  for (const Entry& e : *look.overloads)
    if (e.decl && e.decl->kind == NodeKind::FunctionDecl && seen.insert(e.decl).second)
      all.push_back(e);
}

auto GlobalScope::Impl::freeCandidates(uint32_t symbol, const std::vector<const Ty*>& argTypes, Scope* scope, const LocalStack* locals) -> FreeCandidates
{
  FreeCandidates out;
  std::vector<Scope*> namespaces;
  std::vector<const NamespaceDecl*> unnamed;
  std::vector<const Ty*> without;
  for (const Ty* a : argTypes)
    associatedNamespaces(a, namespaces, &unnamed, &without);
  const ParsedFile* file = privateFileFor(scope, locals);
  for (Scope* ns : namespaces)
    out.add(associatedFunctions(symbol, ns, file, unnamed));
  out.add(functionsAround(symbol, scope, locals));
  // The file's private operators (design.md 15), where neither finds them: from a function in a namespace that declares one of
  // its own. (Until 2026-12-01 none of them, "no operator==", and another file's of a class of that file:
  // kpp/private_operators_of_two_files.) What the file's top level brings in by a using-declaration is no operator of the
  // file's: it is found where the lookup gets that far.
  Scope* own = file ? file->privateScope : nullptr;
  if (Lookup look; own && lookupInScope(own, symbol, look, 0, false))
    out.add(look);
  hideGlobalsRedeclared(out.all, own);
  if (!without.empty())
    noteCall(without, symbol, file, out.all, argTypes);
  return out;
}

auto GlobalScope::Impl::addArgumentDependentCandidates(Lookup& l, uint32_t symbol, const std::vector<const Ty*>& argTypes, Scope* scope,
                                                       const LocalStack* locals, Subst& friendArgs, InstanceArgs& instances,
                                                       const std::vector<Entry>** privateOnly) -> void
{
  std::vector<Scope*> namespaces;
  std::vector<const NamespaceDecl*> unnamed;
  std::vector<const Ty*> without;
  for (const Ty* a : argTypes)
    associatedNamespaces(a, namespaces, &unnamed, &without);
  const ParsedFile* file = privateFileFor(scope, locals);
  // (ordinary lookup got that far: a file's `private` names, a package's, a library's stand before the global ones)
  const Scope* ordinary = l.foundIn && (l.foundIn->privateTo || l.foundIn->audience) ? l.foundIn->parent : l.foundIn;
  for (Scope* ns : namespaces)
  {
    if (ns == ordinary)
      continue;
    if (Lookup found = associatedFunctions(symbol, ns, file, unnamed, privateOnly); found.decl)
      l = l.found == Found::No ? found : mergeOverloads(l, found);
  }
  // (what the namespaces declare private to a list of functions and classes, for its code: beside the others' of the name)
  for (Scope* ns : namespaces)
    if (Lookup listed; ns != ordinary && !ns->privateTo && !ns->audience && lookupListed(symbol, ns, scope, locals, listed, 0))
      if (listed = withNamespaceUsings(listed, 0); listed.decl->kind == NodeKind::FunctionDecl && keepArgumentDependent(listed, unnamed))
        l = l.found == Found::No ? listed : mergeOverloads(l, listed);
  if (!without.empty())
    noteCall(without, symbol, file, l.overloads ? *l.overloads : std::vector<Entry>{{l.decl, nullptr}}, argTypes);
  InstanceArgs friendInstances;
  Lookup friends = hiddenFriendLookup(symbol, argTypes, friendArgs, nullptr, &friendInstances);
  if (!friends.decl)
    return;
  if (friendInstances.empty())
  {
    l = l.found == Found::No ? friends : mergeOverloads(l, friends);
    return;
  }
  // The friends of several instances of one class template (InstanceArgs): one set of l's functions and theirs, made here
  // (mergeOverloads keeps one copy of a set two instances share), l's with the call's arguments.
  bool functions = l.found == Found::No || (l.decl && l.decl->kind == NodeKind::FunctionDecl);
  if (functions && l.found != Found::No && l.overloads)
    for (const Entry& e : *l.overloads)
      functions = functions && e.decl && e.decl->kind == NodeKind::FunctionDecl;
  if (!functions)
    return; // (as mergeOverloads: a lookup that found something else keeps its answer)
  auto all = std::make_shared<std::vector<Entry>>();
  std::vector<int32_t> entry;
  if (l.found != Found::No)
  {
    if (l.overloads)
      all->insert(all->end(), l.overloads->begin(), l.overloads->end());
    else
      all->push_back(Entry{l.decl, nullptr});
    entry.assign(all->size(), -1);
  }
  all->insert(all->end(), friendInstances.owned->begin(), friendInstances.owned->end());
  entry.insert(entry.end(), friendInstances.entry.begin(), friendInstances.entry.end());
  if (l.found == Found::No)
    l = friends;
  l.decl = all->front().decl;
  l.overloads = all.get();
  friendInstances.owned = std::move(all);
  friendInstances.entry = std::move(entry);
  instances = std::move(friendInstances);
}

auto GlobalScope::Impl::rangeFunction(uint32_t symbol, const Ty* range, Scope* scope, const LocalStack* locals) -> RangeFunction
{
  RangeFunction out;
  const std::vector<const Ty*> argTypes{types.lref(types.stripRef(range))};
  const LocalStack code = locals ? locals->withoutLocals() : LocalStack::unknown();
  for (bool around : {false, true})
  {
    Lookup l;
    Subst friendArgs;
    InstanceArgs instances;
    const std::vector<Entry>* privateOnly = nullptr;
    if (!around)
      addArgumentDependentCandidates(l, symbol, argTypes, scope, &code, friendArgs, instances, &privateOnly);
    else
      l = functionsAround(symbol, scope, &code, &privateOnly);
    if (!l.decl || l.decl->kind != NodeKind::FunctionDecl)
      continue;
    EntrySubsts entrySubsts;
    const Subst* classArgs = friendArgs.empty() ? nullptr : &friendArgs;
    const std::vector<const Subst*>* each = entrySubsts.build(instances.empty() ? nullptr : &instances, classArgs) ? &entrySubsts.perEntry : nullptr;
    std::vector<FunctionDecl*> candidates;
    std::vector<const Subst*> substs;
    if (l.overloads)
    {
      for (size_t i = 0; i < l.overloads->size(); ++i)
        if (const Entry& e = (*l.overloads)[i]; e.decl && e.decl->kind == NodeKind::FunctionDecl)
        {
          candidates.push_back(static_cast<FunctionDecl*>(e.decl));
          substs.push_back(each && i < each->size() ? (*each)[i] : nullptr);
        }
    }
    else
      candidates.push_back(static_cast<FunctionDecl*>(l.decl));
    bool ambiguous = false;
    size_t chosen = SIZE_MAX;
    std::vector<FunctionDecl*> tied;
    out.function = chooseAmong(candidates, argTypes, classArgs, nullptr, ambiguous, nullptr, nullptr, &tied, nullptr,
                               each && substs.size() == candidates.size() ? &substs : nullptr, &chosen);
    if (!out.function)
      continue;
    if (out.function->flags & DF_Friend)
      out.classArgs = chosen < substs.size() && substs[chosen] ? *substs[chosen] : friendArgs;
    if (ambiguous)
    {
      out.tied = std::move(tied);
      out.function = nullptr;
      return out;
    }
    // (one of a narrower audience, which the code would call where the wider one were not there: as a call's, design.md 15)
    std::vector<FunctionDecl*> narrower;
    for (const Entry& e : privateOnly ? narrowerThan(privateOnly, out.function) : std::vector<Entry>())
      if (e.decl && e.decl->kind == NodeKind::FunctionDecl)
        narrower.push_back(static_cast<FunctionDecl*>(e.decl));
    if (bool tiedToo = false; !narrower.empty())
      out.narrower = chooseAmong(narrower, argTypes, nullptr, nullptr, tiedToo);
    return out;
  }
  return out;
}

auto GlobalScope::Impl::rangeFunctionHiddenBy(uint32_t symbol, const Ty* range, const ParsedFile* file, Scope* scope) -> std::string
{
  const std::vector<const Ty*> argTypes{types.lref(types.stripRef(range))};
  const auto takesIt = [&](const std::vector<Entry>& names) {
    std::vector<FunctionDecl*> functions;
    for (const Entry& e : names)
      if (e.decl && e.decl->kind == NodeKind::FunctionDecl)
        functions.push_back(static_cast<FunctionDecl*>(e.decl));
    bool ambiguous = false;
    return !functions.empty() && (chooseAmong(functions, argTypes, nullptr, nullptr, ambiguous) || ambiguous);
  };
  std::vector<Scope*> namespaces{nullptr}; // (those around the loop first)
  associatedNamespaces(range, namespaces);
  for (Scope* ns : namespaces)
    if (std::string by = hiddenBy(symbol, file, scope, ns, takesIt); !by.empty())
      return by;
  return {};
}

auto GlobalScope::Impl::forgetMergedOverloads() -> void
{
  forgetKeptAnswers(); // (their answers may hold the sets, or entries the change moved)
  {
    std::lock_guard lock(mergedOverloadsMutex);
    for (auto& [key, set] : mergedOverloads)
      retiredOverloads.push_back(std::move(set));
    mergedOverloads.clear();
  }
  {
    std::lock_guard lock(hiddenFriendsMutex);
    for (auto& [key, set] : hiddenFriendSets)
      if (set)
        retiredOverloads.push_back(std::move(set));
    hiddenFriendSets.clear();
    for (ClassDecl* c : hiddenFriendsDecided)
      c->hiddenFriendState.store(0, std::memory_order_relaxed); // (an edit may have added or removed one)
    hiddenFriendsDecided.clear();
  }
  {
    std::lock_guard lock(adlOverloadsMutex);
    for (auto& [key, set] : adlOverloads)
      retiredOverloads.push_back(std::move(set));
    adlOverloads.clear();
  }
  {
    std::lock_guard lock(repeatsMutex);
    repeatsOf.clear();
  }
  {
    std::lock_guard lock(privateBesideGlobalsMutex);
    for (auto& [key, set] : privateBesideGlobalsSets)
      retiredOverloads.push_back(std::move(set));
    privateBesideGlobalsSets.clear();
    privateBesideGlobalsLevels.clear();
  }
  std::lock_guard lock(usingOverloadsMutex);
  for (auto& [key, set] : usingOverloads)
    retiredOverloads.push_back(std::move(set));
  usingOverloads.clear();
  for (auto& [key, set] : partOfUsingOverloads)
    retiredOverloads.push_back(std::move(set));
  partOfUsingOverloads.clear();
}

auto GlobalScope::Impl::mergeOverloads(const Lookup& a, const Lookup& b) -> Lookup
{
  auto functions = [](const Lookup& l)
  {
    if (!l.decl || l.decl->kind != NodeKind::FunctionDecl)
      return false;
    if (l.overloads)
      for (const Entry& e : *l.overloads)
        if (!e.decl || e.decl->kind != NodeKind::FunctionDecl)
          return false;
    return true;
  };
  if (!functions(a) || !functions(b) || !a.overloads || !b.overloads || a.overloads == b.overloads)
    return a;
  std::lock_guard lock(mergedOverloadsMutex);
  std::unique_ptr<std::vector<Entry>>& merged = mergedOverloads[{a.overloads, b.overloads}];
  if (!merged)
  {
    merged = std::make_unique<std::vector<Entry>>(*a.overloads);
    // (of several audiences where one of the two is: those a block's `using ::count;` names beside another's)
    std::vector<AudienceLevel> level = audienceLevels(a.overloads);
    const std::vector<AudienceLevel> levels = audienceLevels(b.overloads);
    for (size_t i = 0; i < b.overloads->size(); ++i)
    {
      const Entry& e = (*b.overloads)[i]; // (one function by two ways, through an inline namespace and as its own, is one candidate)
      if (std::any_of(a.overloads->begin(), a.overloads->end(), [&](const Entry& n) { return n.decl == e.decl; }))
        continue;
      merged->push_back(e);
      level.push_back(levels[i]);
    }
    if (std::any_of(level.begin(), level.end(), [&](const AudienceLevel& one) { return one.of != noLevel; }))
    {
      std::lock_guard levelsLock(privateBesideGlobalsMutex);
      privateBesideGlobalsLevels.emplace(merged.get(), std::move(level));
    }
  }
  Lookup out = a;
  out.overloads = merged.get();
  return out;
}

auto GlobalScope::Impl::preferValue(Lookup& l) -> void
{
  // (a C function beside a namespace of the program, topLevelClashes: `time(nullptr)` beside `time::now()`)
  const bool space = l.decl && l.decl->kind == NodeKind::NamespaceDecl;
  if (!l.decl || !l.overloads || (!space && l.decl->kind != NodeKind::ClassDecl && l.decl->kind != NodeKind::EnumDecl))
    return;
  bool imported = l.decl->file && l.decl->file->isImported;
  const Decl* owner = l.decl->parent && l.decl->parent->kind == NodeKind::ClassDecl ? l.decl->parent : nullptr;
  if (!imported && !owner && !space)
    return;
  for (const Entry& e : *l.overloads)
    if ((space || (owner ? e.decl->parent == owner : e.decl->file && e.decl->file->isImported)) &&
        (e.decl->kind == NodeKind::FunctionDecl || e.decl->kind == NodeKind::EnumeratorDecl ||
         (e.decl->kind == NodeKind::VariableDecl && !(e.decl->flags & DF_Typedef))))
    {
      l.decl = e.decl;
      l.scope = nullptr;
      return;
    }
}

auto GlobalScope::Impl::throughNamespaceUsing(const Lookup& l, int depth) -> Lookup
{
  Lookup named = l;
  for (int hops = 0; hops < 8 && named.decl && named.decl->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(named.decl)->isEnum &&
                     !named.ambiguousWith && named.foundIn && named.foundIn->kind == ScopeKind::Namespace; ++hops)
  {
    Lookup target = usingTarget(static_cast<UsingNameDecl*>(named.decl), depth + 1);
    if (!target.decl)
      return named;
    if (target.decl->kind == NodeKind::FunctionDecl)
      return withNamespaceUsings(named, depth);
    named = target;
  }
  return named;
}

auto GlobalScope::Impl::withNamespaceUsings(const Lookup& l, int depth) -> Lookup
{
  if (!l.overloads || !l.foundIn || l.foundIn->kind != ScopeKind::Namespace || depth > 8)
    return l;
  auto isUsing = [](const Decl* d) { return d && d->kind == NodeKind::UsingNameDecl && !static_cast<const UsingNameDecl*>(d)->isEnum; };
  if (std::none_of(l.overloads->begin(), l.overloads->end(), [&](const Entry& e) { return isUsing(e.decl); }))
    return l;
  std::vector<Entry> merged;
  std::vector<AudienceLevel> level; // (privateBesideGlobalsLevels)
  auto add = [&](const Entry& e, const AudienceLevel& of)
  {
    // (one function by two ways, `using lib::twice;` written twice or beside `using ::twice;`, is one candidate)
    if (std::any_of(merged.begin(), merged.end(), [&](const Entry& m) { return m.decl == e.decl; }))
      return;
    merged.push_back(e);
    level.push_back(of);
  };
  const uint64_t cuts = lookupCuts;
  for (const Entry& e : *l.overloads)
  {
    if (e.decl && e.decl->kind == NodeKind::FunctionDecl)
      add(e, {noLevel});
    else if (isUsing(e.decl))
    {
      // (a using-declaration of a name that another namespace's using-declaration brings in: the functions that one names,
      // `using mid::twice;` with mid's `using lib::twice;`, as std's `using ::tan;` is for `using std::tan;`. Until
      // 2026-12-13 the set held the using-declaration itself, which codegen took for a function's address)
      const uint64_t before = lookupCuts;
      Lookup target = usingTarget(static_cast<UsingNameDecl*>(e.decl), depth);
      // (one that is being followed: `using ::count;` at the top level, of the count declared beside it, brings no other
      // function. Until 2026-12-22 it was followed again and again, and the call named the using-declaration itself)
      if (!target.decl && lookupCuts != before)
        continue;
      if (!target.decl || target.decl->kind != NodeKind::FunctionDecl)
        return l;
      if (!target.overloads)
      {
        add(Entry{target.decl, nullptr}, {noLevel});
        continue;
      }
      const std::vector<AudienceLevel> levels = audienceLevels(target.overloads);
      for (size_t i = 0; i < target.overloads->size(); ++i)
        if (const Entry& te = (*target.overloads)[i]; te.decl && te.decl->kind == NodeKind::FunctionDecl)
          add(te, levels[i]);
    }
    else
      return l;
  }
  if (merged.empty())
    return lookupCuts != cuts ? Lookup{} : l; // (nothing but one whose name is being looked up)
  std::vector<const void*> part; // (not all that l's names, where one is being looked up: kept by what it has)
  if (lookupCuts != cuts)
    for (const Entry& e : merged)
      part.push_back(e.decl);
  const std::vector<Entry>* functions = nullptr;
  {
    std::lock_guard lock(usingOverloadsMutex);
    std::unique_ptr<std::vector<Entry>>& kept = part.empty() ? usingOverloads[l.overloads] : partOfUsingOverloads[std::move(part)];
    if (!kept)
      kept = std::make_unique<std::vector<Entry>>(std::move(merged));
    functions = kept.get();
  }
  if (std::any_of(level.begin(), level.end(), [&](const AudienceLevel& one) { return one.of != noLevel; }) && functions->size() == level.size())
  {
    std::lock_guard lock(privateBesideGlobalsMutex);
    privateBesideGlobalsLevels.emplace(functions, std::move(level));
  }
  Lookup out = l;
  out.decl = functions->front().decl;
  out.overloads = functions;
  return out;
}

auto GlobalScope::Impl::lookupInLocalUsings(uint32_t symbol, const LocalStack& locals, Lookup& out, int depth) -> bool
{
  for (size_t i = locals.items.size(); i-- > 0;)
    if (locals.items[i].symbol == LocalStack::usingDirective && lookupInScope(locals.items[i].decl->ownScope, symbol, out, depth + 1))
      return true;
  return false;
}

auto GlobalScope::Impl::sameArgument(const Ty* a, const Ty* b) -> bool
{
  if (a == b)
    return true;
  if (!a || !b || a->kind != TyKind::Value || b->kind != TyKind::Value || a->value != b->value || a->decl != b->decl)
    return false;
  // A class object is its class and parts, one Ty for each value (TypeTable::objectValue); a function is its class template's
  // instance and its own arguments too (functionValue). Until 2026-12-23 neither was looked at: `template<> struct S<Point{1, 2}>`
  // was taken for S<Point{3, 4}>, and one for &Box<i8>::make for &Box<i16>::make, silently.
  if (a->isObjectValue() || b->isObjectValue() || !std::equal(a->args.begin(), a->args.end(), b->args.begin(), b->args.end()))
    return false;
  // (a floating value's bits (TypeTable::floatBits) are one with another's of its type only: 0.0's are 0's)
  bool floatA = a->inner && a->inner->kind == TyKind::Float, floatB = b->inner && b->inner->kind == TyKind::Float;
  return floatA == floatB && (!floatA || a->inner->bits == b->inner->bits);
}

auto GlobalScope::Impl::mayBeSame(const Ty* a, const Ty* b, int depth) -> bool
{
  if (!a || !b || !a->isKnown() || !b->isKnown() || depth > 16)
    return a == b || (a && !a->isKnown()) || (b && !b->isKnown()) || depth > 16;
  if (sameArgument(a, b))
    return true;
  if (a->kind == b->kind && (a->computedBound() || b->computedBound())) // (`T[i32(sizeof(T))]`: of any bound, but no `T[]`)
    return !a->isUnboundedArray() && !b->isUnboundedArray() && mayBeSame(a->inner, b->inner, depth + 1);
  if (a->kind != b->kind || a->decl != b->decl || a->bits != b->bits || a->isUnsigned != b->isUnsigned || a->isConst != b->isConst ||
      a->isVolatile != b->isVolatile || a->variadic != b->variadic || a->isExpansion != b->isExpansion || a->count != b->count || a->value != b->value)
    return false;
  if ((a->inner || b->inner) && !mayBeSame(a->inner, b->inner, depth + 1))
    return false;
  for (size_t i = 0; i < a->args.size() || i < b->args.size(); ++i)
  {
    const Ty* x = i < a->args.size() ? a->args[i] : nullptr;
    const Ty* y = i < b->args.size() ? b->args[i] : nullptr;
    if ((x && x->isExpansion) || (y && y->isExpansion))
      return true; // (`Nums<i32(sizeof(Ts))...>` and Nums<4, 8>: any number of arguments from here on)
    if (i >= a->args.size() || i >= b->args.size() || !mayBeSame(x, y, depth + 1))
      return false;
  }
  return true;
}

auto GlobalScope::Impl::sameArgumentFor(const Decl* param, const Ty* a, const Ty* b) -> bool
{
  if (!sameArgument(a, b))
    return false;
  if (a == b || !param || param->kind != NodeKind::TemplateParamDecl || !astMentionsAuto(static_cast<const TemplateParamDecl*>(param)->valueType))
    return true;
  return a->inner && b->inner && types.unqualified(a->inner) == types.unqualified(b->inner);
}

auto GlobalScope::Impl::primaryOf(const std::vector<Entry>& entries) -> Decl*
{
  Decl* primary = nullptr;
  for (const Entry& e : entries)
  {
    if (isClassSpecialization(e.decl))
      break; // (no more of the template itself after them)
    if (!e.decl || e.decl->kind != NodeKind::ClassDecl)
      continue;
    if (static_cast<ClassDecl*>(e.decl)->isDefinition)
      return e.decl;
    if (!primary)
      primary = e.decl;
  }
  return primary;
}

auto GlobalScope::Impl::primaryFound(const Lookup& l) -> Decl*
{
  if (l.decl && l.decl->kind == NodeKind::ClassDecl)
    return l.overloads ? primaryOf(*l.overloads) : nullptr;
  return l.decl && l.decl->kind == NodeKind::VariableDecl && !(l.decl->flags & DF_Typedef) ? primaryVariableTemplate(l) : nullptr;
}

auto GlobalScope::Impl::parameterFor(Decl* primary, size_t i) -> Decl*
{
  if (!primary || primary->templateParams.empty())
    return nullptr;
  if (i < primary->templateParams.size())
    return primary->templateParams[i];
  Decl* last = primary->templateParams[primary->templateParams.size() - 1];
  return static_cast<TemplateParamDecl*>(last)->isPack ? last : nullptr;
}

auto GlobalScope::Impl::isPackParam(const Ty* t) -> bool
{
  return t && t->isExpansion && t->kind == TyKind::Param && t->decl && t->args.empty() && !t->isConst && !t->isVolatile;
}

// The arguments that specialization c, a class template's or a variable template's, writes after its name.
static auto specializedName(const Decl* c) -> const NamePart&
{
  return (c->kind == NodeKind::VariableDecl ? static_cast<const VariableDecl*>(c)->name : static_cast<const ClassDecl*>(c)->name).last();
}

auto GlobalScope::Impl::specializationPatterns(Decl* c, Decl* primary, std::vector<const Ty*>& out, int depth, std::vector<size_t>* valueDependent) -> bool
{
  // Until 2026-12-29 every match converted them anew, for each name of the template in the declarations of each class instance too:
  // 44% of the time that a program which solves one linear system with Eigen took.
  std::vector<size_t> ofValues;
  const auto told = [&](bool formed)
  {
    if (valueDependent)
      *valueDependent = std::move(ofValues);
    else // (a value that the parameters decide does not convert for an asker that takes none)
      formed = formed && std::all_of(ofValues.begin(), ofValues.end(), [&](size_t i) { return out[i]->isKnown(); });
    return formed;
  };
  const bool exact = exactLayoutOnly;
  if ((exact && constHooks()) || !answersKept.load(std::memory_order_relaxed) || declaredInFunction(c))
    return told(makePatterns(c, primary, out, depth, ofValues));
  uint64_t h = reinterpret_cast<uintptr_t>(c) * 0x9E3779B97F4A7C15ull;
  h = (h ^ (reinterpret_cast<uintptr_t>(primary) + uint64_t(exact))) * 0xC4CEB9FE1A85EC53ull;
  const size_t hash = size_t(h ^ (h >> 29));
  KeptShard<PatternsAnswer>& shard = patternShards[(hash >> 52) % std::size(patternShards)];
  const auto same = [&](const PatternsAnswer& a) { return a.c == c && a.primary == primary && a.exact == exact; };
  if (const PatternsAnswer* hit = shard.find(hash, same); hit && cachedNestingFits(hit->needed))
  {
    replayUses(hit->uses);
    out = hit->patterns;
    ofValues = hit->valueDependent;
    return told(true);
  }
  if (!usesCollector && initializerChecked()) // (the errors of an instance's initializer are its own: askedOnce)
    return told(makePatterns(c, primary, out, depth, ofValues));
  SignaturesOfItsOwn signatures;
  LayoutOfItsOwn layout;
  CollectUses collected;
  CachedEvaluation level;
  if (!level.ok)
    return false;
  const uint64_t cuts = lookupCuts;
  const uint64_t cycles = valueCycles;
  const bool formed = makePatterns(c, primary, out, 0, ofValues);
  if (formed && !level.tripped() && !level.cutFromOutside() && lookupCuts == cuts && valueCycles == cycles && !(exact && layoutNeeded))
    shard.keep(std::make_unique<PatternsAnswer>(PatternsAnswer{c, primary, exact, hash, out, ofValues, collected.uses, level.needed()}), same);
  return told(formed);
}

auto GlobalScope::Impl::makePatterns(Decl* c, Decl* primary, std::vector<const Ty*>& out, int depth, std::vector<size_t>& valueDependent) -> bool
{
  const NamePart& part = specializedName(c);
  LocalStack own(c);
  // Each parameter as itself, those of a class template around c too: what a written argument names of them, mentionsBound.
  // (Until 2026-12-28 without the class's where c is a variable template's: `v<U, i32(sizeof(T))>` in Holder<T> matched nothing,
  // silently.)
  Subst params;
  for (Decl* p : c->kind == NodeKind::VariableDecl ? classParamsOf(c) : effectiveParams(c))
    params.pairs.push_back({p, types.param(p)});
  for (Decl* p : c->templateParams)
  {
    own.push(static_cast<TemplateParamDecl*>(p)->name, p);
    params.pairs.push_back({p, types.param(p)});
  }
  TypeContext sctx = contextOf(c, own, nullptr);
  sctx.matched = true;
  for (size_t i = 0; i < part.templateArgs.size(); ++i)
  {
    Node* a = part.templateArgs[i];
    EarlierArguments earlier = EarlierArguments::of(primary ? primary->templateParams : Span<Decl*>{}, Span<const Ty* const>{out.data(), uint32_t(out.size())});
    const uint32_t asked = ownSizeAsked.times;
    const Ty* t = asPattern(templateArgument(a, parameterFor(primary, i), sctx, depth, earlier.get()));
    const bool known = t && t->isKnown();
    // `Width<T, EnableIfT<(sizeof(T) > 2)>>`, `Kind<T, Num<i32(sizeof(T))>>`: a value the parameters decide, which no type of the
    // template's own holds; matchPatterns, which asks for these, converts it once they are deduced (a non-deduced context).
    // Until 2026-11-10 such a specialization matched nothing, silently (the primary was taken), and until 2026-12-26 one that has
    // the value inside an argument.
    // (So is one that holds the size of an enumeration whose own values ask for the specialization: only where all else matches does
    // that size decide, sizeNotKnownYet.)
    // (So is a function of several of its name, `template <typename U> struct Pick<U, &run>` of `template <typename U, void (*F)(T)>
    // struct Pick` in Outer<T>, whose parameter's type says which: until 2026-12-29 nothing matched it, silently.)
    if (a && (!known || mentionsUnknown(t)) &&
        (ownSizeAsked.times != asked || mentionsBound(a, params) || ofOpenType(parameterFor(primary, i), earlier.get(), depth)))
      valueDependent.push_back(i);
    else if (!known)
      return false;
    out.push_back(t ? t : types.unknown());
  }
  const size_t written = out.size();
  bool expansion = !part.templateArgs.empty() && part.templateArgs[part.templateArgs.size() - 1] &&
                   part.templateArgs[part.templateArgs.size() - 1]->kind == NodeKind::PackType;
  if (!expansion)
    appendDefaultPatterns(primary, out, depth);
  // (a default that holds such a value, `typename U = Num<i32(sizeof(T))>`: made once the arguments before it are, by matchPatterns)
  out.resize(size_t(std::find_if(out.begin() + written, out.end(), [](const Ty* t) { return mentionsUnknown(t); }) - out.begin()));
  return true;
}

auto GlobalScope::Impl::ofOpenType(Decl* param, const Subst* earlier, int depth) -> bool
{
  auto* p = param && param->kind == NodeKind::TemplateParamDecl ? static_cast<TemplateParamDecl*>(param) : nullptr;
  const Ty* of = p && !p->isType && p->innerParams.empty() && p->valueType ? constantParamType(p, earlier, nullptr, depth) : nullptr;
  return of && types.isDependent(of);
}

auto GlobalScope::Impl::appendDefaultPatterns(Decl* primary, std::vector<const Ty*>& out, int depth, const Subst* enclosing,
                                              TemplateParamDecl** undecided) -> void
{
  // (The template's own parameters, as out has its own arguments, parameterFor's: a member
  // template's effective ones begin with the enclosing class template's, so that `Pick<char*>` of
  // `template<typename U, typename = void> struct Pick` in Wrapper<T> looked for U's default at
  // the second place, found none, and never matched `Pick<V*, void>`.)
  Span<Decl*> params = !primary ? Span<Decl*>{} : !primary->templateParams.empty() ? primary->templateParams : effectiveParams(primary);
  for (size_t i = out.size(); i < params.size(); ++i)
  {
    // (its own default, or another declaration's of the template, in terms of that one's parameters: templateDefaultHolder)
    Decl* holder = static_cast<TemplateParamDecl*>(params[i])->defaultArg ? primary
                 : params.data == primary->templateParams.data ? templateDefaultHolder(primary, i)
                                                               : nullptr;
    Span<Decl*> named = holder == primary ? params : holder ? holder->templateParams : Span<Decl*>{};
    auto* p = holder ? static_cast<TemplateParamDecl*>(named[i]) : nullptr;
    if (!p || !p->defaultArg || p->isPack)
      return;
    // (the parameters before it alone are in its scope, [basic.scope.temp] 2, where all were until 2026-12-23: Eigen's `template
    // <typename Packet, bool is_scalar = is_scalar<Packet>::value> struct pselect_impl;` took itself for the class it names)
    LocalStack own(holder);
    Subst s;
    for (size_t k = 0; k < i; ++k)
    {
      own.push(static_cast<TemplateParamDecl*>(named[k])->name, named[k]);
      s.pairs.push_back({named[k], out[k]});
    }
    s.addAround(enclosing);
    TypeContext dctx = contextOf(holder, own, &s);
    const Ty* t = asPattern(defaultArgument(p, holder, dctx, depth + 1));
    if (!t || !t->isKnown())
    {
      if (undecided)
        *undecided = p;
      return;
    }
    out.push_back(t);
  }
}

auto GlobalScope::Impl::matchPatterns(Decl* c, Decl* primary, const std::vector<const Ty*>& args, std::vector<const Ty*>& deduced, int depth,
                                       const Subst* enclosing) -> bool
{
  const NamePart& part = specializedName(c);
  size_t written = part.templateArgs.size();
  bool expansion = written > 0 && part.templateArgs[written - 1] && part.templateArgs[written - 1]->kind == NodeKind::PackType;
  OrdinaryLayout ordinary; // (a class's size in an argument: a static_assert whose condition asks for the specialization has it too)
  std::vector<const Ty*> patterns;
  std::vector<size_t> valueDependent;
  if (!specializationPatterns(c, primary, patterns, depth, &valueDependent))
    return false;
  size_t n = patterns.size(); // the written ones, then the primary's defaults
  // The primary's defaults that name the specialization's parameters (`int N = sizeof(U)` for
  // `N3<T, T>`) form only once those are deduced: fewer patterns than arguments, the rest checked
  // after the loop. Until 2026-11-07 such a specialization matched nothing (N3<int, int> took the
  // primary).
  bool defaultsLater = !expansion && args.size() > n;
  if (expansion ? args.size() < n - 1 : args.size() != n && !defaultsLater)
    return false;
  // (A member template's specialization may name the enclosing class's parameters, `Pick<T, R>` in Outer<R>: they are the
  // enclosing instance's arguments, as if deduced already, so that Outer<i32>::Pick<f64, f64> is no Pick<T, R>.)
  Subst s = enclosing ? *enclosing : Subst{};
  std::vector<size_t> deferred; // (patterns compared once every parameter is deduced)
  bool valueLeft = false;       // (one of them has no type or no value here: it does not form, or the compiler cannot tell it)
  Node* undecided = nullptr;    // (the first such constant, and why)
  std::string why;
  // What the pattern at i deduces by itself from its argument, the last one of an expansion from all that are left. One that leaves
  // a constant's type to the others (Subst::open: `K<i32[N], T>` of `template<typename T, T N>`) is deduced again with what they give.
  const auto deducedFrom = [&](size_t i, const Subst* others)
  {
    Subst one;
    one.ofSpecialization = true;
    one.others = others;
    const Span<const Ty*> rest{const_cast<const Ty**>(args.data()) + i, uint32_t(args.size() - i)};
    if (!expansion || i + 1 != n)
      deduceArgument(patterns[i], args[i], one, 1);
    else if (isPackParam(patterns[i]))
      deduceRest(patterns[i]->decl, rest, one, 1);
    else
      deduceExpansion(patterns[i], rest, one, 1);
    one.others = nullptr;
    return one;
  };
  const auto deduceFrom = [&](size_t i)
  {
    Subst one = deducedFrom(i, nullptr);
    if (!one.open || one.failed)
      return one;
    Subst known = s;
    for (size_t k = 0; k < n; ++k)
      if (types.isDependent(patterns[k]))
        for (const Subst::Pair& q : deducedFrom(k, nullptr).pairs)
          if (!known.find(q.param))
            known.pairs.push_back(q);
    return deducedFrom(i, &known);
  };
  for (size_t i = 0; i < n; ++i)
  {
    const Ty* pattern = patterns[i];
    // (one that holds a value the parameters decide: what else it names is deduced, `Kind<Opt<T>, Two<T, Num<i32(sizeof(T))>>>`)
    const bool byValue = std::find(valueDependent.begin(), valueDependent.end(), i) != valueDependent.end();
    if (byValue)
      deferred.push_back(i);
    if (expansion && i == n - 1)
    {
      // `V<Box<Ts>...>`, `V<Ts*...>`: each remaining argument matches the pattern, deducing one
      // element of each pack the pattern names ([temp.deduct.type] 9), as a call's `const
      // Vector<Args>&...` does (deduceParams). Until 2026-11-07 such a specialization matched
      // nothing: V<Box<int>, Box<char>> took the primary.
      const bool whole = isPackParam(pattern); // `V<T, Ts...>`
      const Span<const Ty*> rest{const_cast<const Ty**>(args.data()) + i, uint32_t(args.size() - i)};
      for (const Ty* arg : rest)
        if (!whole && !patternFits(types.patternOf(pattern), types.patternOf(arg), true))
          return false;
      const Subst each = deduceFrom(i);
      if (each.failed)
        return false;
      for (const Subst::Pair& q : each.pairs)
        if (const Ty* had = s.find(q.param); !had)
          s.pairs.push_back(q);
        else if (!sameArgumentFor(q.param, had, q.type)) // (`V<K, Two<K, Ts>...>`: K the same in every element)
          return false;
      if (byValue || whole)
        break;
      const Ty* made = substitute(pattern, s);
      if (!made || made->kind != TyKind::Pack || made->args.size() != rest.size())
        return false;
      for (size_t j = 0; j < rest.size(); ++j)
        if (!sameArgumentFor(parameterFor(primary, i + j), made->args[j], rest[j]))
          return false;
      break;
    }
    if (standsForAny(args[i]))
      return false; // (partial ordering: another specialization's `Us...`, or its `Box<Us>...`)
    if (types.isDependent(pattern))
    {
      if (!patternFits(pattern, args[i], true))
        return false; // (`Bitwise<Opt<T>, T*>` given two Big*: no Opt<Big> is made to find that out)
      // Each argument deduces on its own, and a parameter two of them deduce must be the same type
      // from both ([temp.deduct.type] 2): `S<T, const T>` does not match S<const int, const int>
      // (T const int, then int). Until 2026-11-07 the first deduction stood and only the
      // substitution was compared, which a const already there absorbed.
      const Subst one = deduceFrom(i);
      // `S<T, const T>` given S<int(char), int(char)>: deducing `const T` from the function fails,
      // though T from the first argument substitutes back to it (const on a function is dropped).
      if (one.failed)
        return false;
      for (const Subst::Pair& q : one.pairs)
      {
        if (const Ty* had = s.find(q.param))
        {
          if (!sameArgumentFor(q.param, had, q.type))
            return false;
        }
        else
          s.pairs.push_back(q);
      }
      if (byValue)
        continue;
      // (partial ordering: another specialization's argument, which its own names may enter; `AssignOp<typename D::Scalar,
      // typename X::Scalar>` with X deduced as LU<M, I> is the `AssignOp<typename D::Scalar, typename LU<M, I>::Scalar>` that
      // the other writes. Until 2026-12-22 the two compared as each was, one entered, and the pair was ambiguous)
      if (const Ty* sub = substitute(pattern, s);
          !sameArgumentFor(parameterFor(primary, i), sub, args[i]) && !(types.isDependent(args[i]) && settledType(sub) == settledType(args[i])))
      {
        // A pattern whose value the substitution cannot compute (`EnableIfT<(sizeof(T) > 2)>`, the member of an
        // EnableIf<sizeof(T) > 2>; for a constant parameter, `IsSame<T, int>::value`, which the template's own
        // conversion reads as a member type), a non-deduced context: converted anew from its written argument once
        // every parameter is deduced, below. Until 2026-11-10 it matched nothing, silently (the primary was taken).
        auto* param = parameterFor(primary, i);
        bool constant = param && param->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(param)->isType;
        if ((!types.isDependent(sub) && !mentionsUnknown(sub) && !constant) || i >= written)
          return false;
        deferred.push_back(i);
      }
    }
    else if (byValue ? !patternFits(pattern, args[i], true) : !sameArgumentFor(parameterFor(primary, i), pattern, args[i]))
      return false;
  }
  if (defaultsLater)
  {
    std::vector<const Ty*> full(args.begin(), args.begin() + n);
    appendDefaultPatterns(primary, full, depth, enclosing);
    if (full.size() != args.size())
      return false;
    for (size_t i = n; i < args.size(); ++i)
      if (!sameArgumentFor(parameterFor(primary, i), full[i], args[i]))
        return false;
  }
  for (Decl* p : c->templateParams)
  {
    const Ty* t = s.find(p);
    if (!t || openElement(p, t))
      return false;
    deduced.push_back(t);
  }
  bool concrete = true; // (an instance's arguments, not another specialization's patterns in partial ordering)
  for (const Subst::Pair& q : s.pairs)
    concrete = concrete && q.type && q.type->isKnown() && !types.isDependent(q.type);
  if (!deferred.empty())
  {
    LocalStack own(c);
    for (Decl* p : c->templateParams)
      own.push(static_cast<TemplateParamDecl*>(p)->name, p);
    TypeContext sctx = contextOf(c, own, &s);
    bool sizeLeft = false; // (an enumeration's, which its own values ask for)
    constWhy().clear();
    for (size_t i : deferred)
    {
      // (the earlier parameters' arguments the instance's, which the patterns before matched)
      EarlierArguments earlier = EarlierArguments::of(primary ? primary->templateParams : Span<Decl*>{},
                                                      Span<const Ty* const>{args.data(), uint32_t(std::min(i, args.size()))}, enclosing);
      Node* a = part.templateArgs[i];
      const uint32_t asked = ownSizeAsked.times;
      const Ty* retyped = templateArgument(a, parameterFor(primary, i), sctx, depth + 1, earlier.get());
      const bool ofSize = ownSizeAsked.times != asked && (!retyped || mentionsUnknown(retyped));
      // (What another template's parameters decide is a type of its own, which only the same words give. A value of known
      // arguments that the compiler cannot compute is no such type: it may be the argument's.)
      if (!ofSize && !concrete)
        retyped = withComputedNamed(retyped, a, c, s, primary->templateParams[0]);
      if (ofSize && (!retyped || !retyped->isKnown()))
      {
        sizeLeft = true;
        continue;
      }
      std::vector<const Ty*> made;
      if (!spliceIfPack(retyped, made))
        made.push_back(retyped);
      if (made.size() != (expansion && i == n - 1 ? args.size() - i : 1))
        return false;
      for (size_t j = 0; j < made.size(); ++j)
        if (Decl* param = parameterFor(primary, i + j); !sameArgumentFor(param, made[j], args[i + j]))
        {
          if (!mayBeSame(made[j], args[i + j]))
            return false;
          // (one that is no constant, whatever the compiler can compute: `Row<T, T::count>` of a T whose count is a variable)
          auto* asked = param && param->kind == NodeKind::TemplateParamDecl ? static_cast<TemplateParamDecl*>(param) : nullptr;
          if (!ofSize && concrete && asked && !asked->isType && asked->innerParams.empty() && a->kind != NodeKind::PackType &&
              argumentForms(a, made[j], param, earlier.get(), sctx, depth + 1) == Formed::No)
            return false;
          (ofSize ? sizeLeft : valueLeft) = true;
          if (!ofSize && !undecided && asked && !asked->isType)
          {
            undecided = a;
            why = constWhy();
          }
        }
        else if (a->kind == NodeKind::BraceInitExpr && concrete && argumentForms(a, made[j], param, earlier.get(), sctx, depth + 1) == Formed::No)
          return false; // (`Match<Num<N>, {N}>`: a value that narrows, cut to the argument's own)
    }
    if (sizeLeft)
    {
      ownSizeAsked.decides = true; // (all else matches)
      return false;
    }
  }
  // C++'s substitution failure ([temp.class.spec.match] 2, [temp.deduct] 8): a decltype or a qualified
  // type name the arguments write must form under the arguments deduced, or the specialization does
  // not match. `HasSize<T, void_t<decltype(static_cast<T*>(nullptr)->size())>>` (the detection idiom)
  // made its second pattern void, the alias dropping its argument, so that it matched every T: D,
  // 2026-11-06, HasSize<B>::value was true for a B without size(); so did `void_t<typename T::type>`
  // until 2026-11-10 (HasType<int> true). Only for arguments all known (an instance's, not another
  // specialization's patterns in partial ordering). A qualified name written without `typename`, as kpp
  // writes it and the converter writes C++'s (`VoidT<T::type>`, Eigen's `Filter<T, AlwaysVoid<T::Special>::type>`),
  // whose qualifier names the specialization's parameters must name something too, a type or a constant
  // (`EnableIf<T::big>`): until 2026-12-13 only one with `typename` was looked at, so such a specialization matched
  // every T, silently (Filter<double>::type was the specialization's).
  if (concrete)
  {
    LocalStack locals(c);
    for (Decl* p : c->templateParams)
      locals.push(static_cast<TemplateParamDecl*>(p)->name, p);
    const TypeContext named = contextOf(c, locals, &s);
    bool unformed = false; // (or a constant in it cannot be computed, `Has<T, VoidT<decltype(Num<T::value()>())>>`: told below)
    for (Node* a : part.templateArgs)
    {
      Node* read = expressionReading(a, named); // (`S<T, T::give()>`, `S<T, TABLE[T::ONE]>`: types to the parser)
      Node* value = read ? read : isTypeNode(a) ? nullptr : a;
      if (!namesForm(a, c, named, depth + 1) || ((value || holdsOperand(a)) && refusedUnder(value ? value : a, named)))
        unformed = true;
      else if (value && !constantAccessible(value, nullptr, c, named, depth + 1, nullptr))
        return false; // (with `R<T, (sizeof(T) > 0 ? 1 : T::count)>`: until 2026-12-29 its value alone was compared)
    }
    if (unformed && !mayNotForm(writes(c), &s))
      return false;
    // So must a constant they give a template or an array (`Has<T, VoidT<char[sizeof(T::field)]>>`, `Has<T, typename
    // Voider<Helper<Data (*)(), &T::info>>::type>`): until 2026-12-22 one that did not form was looked at only where the
    // pattern itself needed its value, so that such a specialization matched every T, silently. And so must an alias
    // template's type (`VoidT<InfoOf<T>>` with `using InfoOf = Helper<Data (*)(), &T::info>`), and a member any of them names
    // be accessible to the specialization ([temp.deduct] 8): until 2026-12-22 `VoidT<decltype(T::info())>` matched a class
    // whose info is private, silently.
    // (An argument that had no type above writes a constant that the compiler cannot compute, which this tells, or gives none, as
    // `std::EnableIf<requires (T t) { t.log; }>` does for a T without a log.)
    if (valueLeft || mayNotForm(writes(c), &s))
    {
      LocalStack own(c);
      Subst names;
      for (Decl* p : c->templateParams)
      {
        own.push(static_cast<TemplateParamDecl*>(p)->name, p);
        names.pairs.push_back({p, nullptr});
      }
      TypeContext sctx = contextOf(c, own, &s);
      FormingNote note;
      Formed formed = Formed::Yes;
      for (Node* a : part.templateArgs)
        if (formed != Formed::No)
          formed = std::min(formed, isTypeNode(a) ? writtenForms(a, c, &names, sctx, depth + 1, &note)
                                                  : expressionTypesForm(a, c, &names, sctx, depth + 1, &note));
      if (formed == Formed::Undecided)
        reportCheckerError(c->file, (note.undecided ? note.undecided : undecided ? undecided : part.templateArgs[0])->token,
                           "this constant of a partial specialization of " + debugName(part.symbol) + " cannot be evaluated for its arguments" +
                                                 (constWhy().empty() ? std::string() : " (" + constWhy() + ")"));
      if (formed != Formed::Yes || unformed)
        return false;
    }
    // (Until 2026-12-29 such a specialization matched nothing, silently.)
    if (undecided)
      reportCheckerError(c->file, undecided->token, "this constant of a partial specialization of " + debugName(part.symbol) + " cannot be evaluated for its arguments" +
                                                        (why.empty() ? std::string() : " (" + why + ")"));
  }
  return !valueLeft;
}

// The number of arguments a partial specialization writes when the last is a pack expansion
// (`V<T*, Ts...>`: 2), else 0.
static size_t trailingExpansionAt(const Decl* c)
{
  const NamePart& part = specializedName(c);
  size_t written = part.templateArgs.size();
  return written > 0 && part.templateArgs[written - 1] && part.templateArgs[written - 1]->kind == NodeKind::PackType ? written : 0;
}

auto GlobalScope::Impl::atLeastAsSpecialized(Decl* a, Decl* b, Decl* primary, int depth, bool* byPlace) -> bool
{
  std::vector<const Ty*> patterns;
  std::vector<size_t> valueDependent;
  if (!specializationPatterns(a, primary, patterns, depth, &valueDependent))
    return false;
  // What a's parameters decide by value (`EnableIfT<(O == 0)>`, the constant of a `Num<i32(sizeof(T))>`) is, as a's parameters
  // are, a type of its own ([temp.func.order] 3): b's parameter written there deduces it, and anything else b writes there
  // differs from it, but for a value that b computes in the same words: withComputedNamed. (b's own is a non-deduced context,
  // which matchPatterns compares once b's parameters are deduced: unless it is the same, a is not at least as specialized.)
  // Until 2026-12-20 a's patterns did not convert and a was never at least as specialized as another, so that
  // `Pick<Product<L, O>, EnableIfT<(O == 0)>>` tied with `Pick<S, W>` and the first declared was taken silently where the name was
  // met in an instance.
  Subst itself;
  for (Decl* p : a->templateParams)
    itself.pairs.push_back({p, types.param(p)});
  for (size_t i : valueDependent)
    patterns[i] = withComputedNamed(patterns[i], specializedName(a).templateArgs[i], a, itself, primary->templateParams[0]);
  // a's last argument a pack expansion that nothing of b's corresponds to (`V<T*, Us...>` against
  // `V<T>`): it is ignored ([temp.deduct.type] 9), so `V<T*, Ts...>` is at least as specialized as
  // `V<T>` (and more: V<int**> takes it, as clang has it; g++ calls it ambiguous). Until 2026-11-08
  // neither was at least as specialized as the other and the first declared was taken.
  std::vector<const Ty*> own;
  std::vector<size_t> byValue;
  if (!specializationPatterns(b, primary, own, depth, &byValue))
    return false;
  if (size_t at = trailingExpansionAt(a); at && at == patterns.size() && own.size() + 1 == at && !trailingExpansionAt(b))
    patterns.pop_back();
  // (a default of the primary's that a's arguments decide by value where b writes that argument: such a type too)
  if (!trailingExpansionAt(a))
  {
    Subst before;
    for (size_t i = 0; i < own.size() && i < primary->templateParams.size(); ++i)
    {
      auto* p = static_cast<TemplateParamDecl*>(primary->templateParams[i]);
      if (i >= patterns.size() && !p->isPack)
        patterns.push_back(withComputedNamed(nullptr, p->defaultArg, primary, before, primary->templateParams[0]));
      if (i < patterns.size())
        before.pairs.push_back({p, patterns[i]});
    }
  }
  // An expansion of a's stands for any number of arguments, so only an expansion of b's at its place matches it ([temp.deduct.type] 9:
  // a P that is no expansion against an A that is one fails): `V<T, Ts...>` and `V<Box<Us>...>` stay unordered, and `V<Row<T, Ts...>>`
  // is the more specialized beside `V<Row<Ts...>>`.
  if (expansionForOne(Span<const Ty*>{own.data(), uint32_t(own.size())}, Span<const Ty*>{patterns.data(), uint32_t(patterns.size())}))
    return false;
  std::vector<const Ty*> deduced;
  if (!matchPatterns(b, primary, patterns, deduced, depth))
    return false;
  if (byPlace)
  {
    *byPlace = deduced.size() == a->templateParams.size();
    for (size_t i = 0; i < deduced.size() && *byPlace; ++i)
    {
      const Ty* t = deduced[i] && deduced[i]->kind == TyKind::Pack && deduced[i]->args.size() == 1 ? deduced[i]->args[0] : deduced[i];
      *byPlace = t == types.param(a->templateParams[i]);
    }
  }
  return true;
}

auto GlobalScope::Impl::undeducedParams(Decl* c, Decl* primary, int depth) -> std::vector<Decl*>
{
  std::vector<const Ty*> patterns;
  std::vector<size_t> valueDependent;
  if (c->templateParams.empty() || !specializationPatterns(c, primary, patterns, depth, &valueDependent))
    return {};
  // Each written pattern deduced from itself, the parameters standing for themselves: those it binds are deduced from it
  // (the primary's defaults after the written ones deduce nothing, matchPatterns compares them).
  std::vector<Decl*> deduced;
  size_t written = std::min(patterns.size(), specializedName(c).templateArgs.size());
  for (size_t i = 0; i < written; ++i)
  {
    if (!patterns[i]->isKnown())
      continue; // (a value that the parameters decide)
    Subst one;
    one.ofSpecialization = true;
    const Span<const Ty*> alone{&patterns[i], 1};
    deduceClassArgs(nullptr, alone, alone, one, 0); // (`V<Ts...>` and `V<Box<Ts>...>` too: each element deduces its packs)
    for (const Subst::Pair& q : one.pairs)
      deduced.push_back(q.param);
  }
  std::vector<Decl*> out;
  for (Decl* p : c->templateParams)
    if (std::find(deduced.begin(), deduced.end(), p) == deduced.end())
      out.push_back(p);
  return out;
}

auto GlobalScope::Impl::argsDependent(const std::vector<const Ty*>& args) -> bool
{
  for (const Ty* a : args)
    if (!a || !a->isKnown() || types.isDependent(a))
      return true;
  return false;
}

auto GlobalScope::Impl::argsUndecided(const std::vector<const Ty*>& args) -> bool
{
  bool unknown = false;
  for (const Ty* a : args)
    if (!a || !a->isKnown())
      unknown = true;
    else if (types.isDependent(a))
      return false; // (a generic mention, checked as the primary's)
  return unknown;
}

auto GlobalScope::Impl::undecidedClass(const Lookup& l, const NamePart& part, const TypeContext& ctx, int depth) -> const Ty*
{
  Decl* primary = l.overloads ? primaryOf(*l.overloads) : l.decl;
  if (!part.hasTemplateArgs || !primary || primary->kind != NodeKind::ClassDecl || !(primary->attributes & ATTR_Specialized))
    return nullptr;
  std::vector<const Ty*> args;
  EarlierArguments earlier;
  for (size_t i = 0; i < part.templateArgs.size(); ++i)
  {
    const Ty* a = templateArgument(part.templateArgs[i], parameterFor(primary, i), ctx, depth + 1, earlier.get());
    earlier.add(parameterFor(primary, i), a);
    args.push_back(a ? a : types.unknown());
  }
  return argsUndecided(args) ? types.classType(primary, Span<const Ty*>{args.data(), uint32_t(args.size())}) : nullptr;
}

auto GlobalScope::Impl::specializedArguments(Decl* c, Decl* primary, int depth, const Subst* enclosing) -> std::vector<const Ty*>
{
  const NamePart& part = specializedName(c);
  LocalStack own(c);
  // (Until 2026-12-28 without the enclosing instance's arguments: `template<> struct In<Pair<T, i8>>` in Outer<T>, and one that
  // leaves out a default which names T, were never taken, silently.)
  TypeContext sctx = contextOf(c, own, enclosing);
  std::vector<const Ty*> full;
  // (`template<> struct S<int, special>` of `template<class T, void (*F)(T)>`, `template<> struct Num<5>` of `template<T N> struct Num`
  // in Outer<T>, which until 2026-12-29 was never taken, silently)
  EarlierArguments earlier = EarlierArguments::of({}, {}, enclosing);
  for (size_t i = 0; i < part.templateArgs.size(); ++i)
  {
    full.push_back(templateArgument(part.templateArgs[i], parameterFor(primary, i), sctx, depth, earlier.get()));
    earlier.add(parameterFor(primary, i), full.back());
  }
  appendDefaultPatterns(primary, full, depth, enclosing);
  return full;
}

auto GlobalScope::Impl::specializedFor(Decl* c, Decl* primary, const std::vector<const Ty*>& args, int depth, const Subst* enclosing) -> bool
{
  const uint32_t asked = ownSizeAsked.times;
  const std::vector<const Ty*> full = specializedArguments(c, primary, depth, enclosing);
  if (full.size() != args.size())
    return false;
  bool sizeLeft = false; // (matchPatterns')
  for (size_t i = 0; i < args.size(); ++i)
    if (!sameArgumentFor(parameterFor(primary, i), full[i], args[i]))
    {
      if (ownSizeAsked.times == asked || (full[i] && !(mentionsUnknown(full[i]) && mayBeSame(full[i], args[i]))))
        return false;
      sizeLeft = true;
    }
  if (sizeLeft)
    ownSizeAsked.decides = true;
  return !sizeLeft;
}

auto GlobalScope::Impl::mostSpecialized(const std::vector<Decl*>& matching, Decl* primary, int depth, std::vector<Decl*>& tied) -> size_t
{
  // At least as specialised: by the patterns, and where the patterns are the same both ways, by the
  // constraints, the one whose constraints subsume the other's ([temp.func.order] 6.2.2 as
  // [temp.spec.partial.order] applies it: `template<Signed T>` over `template<Integral T>`). The constraints decide only
  // where the parameters of the two are equivalent and stand at the same places in the patterns: until 2026-12-26 also
  // between `template<typename A, typename B> struct S<Two<A, B>>` and `template<typename B, typename A> requires Small<A>
  // struct S<Two<A, B>>`, silently, which are ambiguous.
  auto atLeastAs = [&](Decl* a, Decl* b) -> bool
  {
    bool byPlace = false;
    bool ab = atLeastAsSpecialized(a, b, primary, depth, &byPlace);
    if (!ab || !atLeastAsSpecialized(b, a, primary, depth))
      return ab;
    // Each at least as specialized as the other: the one without a trailing pack expansion, when
    // the other has one ([temp.func.order] 5 as clang and g++ apply it to partial specializations:
    // A<int> takes `A<T>` over `A<T, Ts...>`), then the constraints.
    bool aExpands = trailingExpansionAt(a) != 0;
    if (aExpands != (trailingExpansionAt(b) != 0))
      return !aExpands;
    return byPlace && equivalentHeads(a->templateParams, b->templateParams, nullptr, nullptr) && constraintsSubsume(a, b);
  };
  auto moreThan = [&](Decl* a, Decl* b) { return atLeastAs(a, b) && !atLeastAs(b, a); };
  // The most specialised: more so than every other match (`<T, T, R...>` over `<T, F, R...>` for <B, B, C>). Until 2026-12-26 one
  // that was as specialised as another won, the first declared, silently: `Row<Two<K, Ts>...>` beside `Row<Two<Ks, Ts>...>`.
  for (size_t i = 0; i < matching.size(); ++i)
  {
    bool all = true;
    for (size_t k = 0; k < matching.size() && all; ++k)
      all = k == i || moreThan(matching[i], matching[k]);
    if (all)
      return i;
  }
  for (size_t i = 0; i < matching.size(); ++i)
  {
    bool beaten = false;
    for (size_t k = 0; k < matching.size() && !beaten; ++k)
      beaten = k != i && moreThan(matching[k], matching[i]);
    if (!beaten)
      tied.push_back(matching[i]);
  }
  if (tied.size() < 2)
    tied = matching; // (each less specialised than another, or one more so than some alone: none is taken either)
  return 0;
}

auto GlobalScope::Impl::matchSpecialization(const Lookup& l, const std::vector<const Ty*>& written, int depth, std::vector<Decl*>* tied,
                                             const Subst* enclosing) -> const Ty*
{
  // (No arguments written is a list too: `Helper<>` of a `template<typename... Ts>` is the explicit specialization
  // `template<> class Helper<>`, as the empty pack of `Helper<Rest...>` is. Until 2026-11-30 an empty list matched
  // nothing: such a name was the primary's instance, its members the first specialization's when the primary is only
  // declared, silently (`Helper<>::id` was `Helper<T, Rest...>`'s 1, not 0), and a base `Chain<Tail...>` of an empty
  // Tail was laid out as the primary, `sizeof(Chain<int>)` 40 for clang's 4.)
  if (!l.overloads || depth > 24)
    return nullptr;
  std::vector<const Ty*> args;
  for (const Ty* a : written)
  {
    if (!a || !a->isKnown() || types.isDependent(a))
      return nullptr;
    if (a->kind == TyKind::Pack)
      args.insert(args.end(), a->args.begin(), a->args.end());
    else
      args.push_back(a);
  }
  // (A member template's enclosing instance still a template's own: matched once it is known, as a pattern may name its
  // parameters, `Impl<R, false>` in Outer<R>, and pick another specialization then.)
  if (enclosing)
    for (const Subst::Pair& q : enclosing->pairs)
      if (!q.type || !q.type->isKnown() || types.isDependent(q.type))
        return nullptr;
  Decl* primary = primaryOf(*l.overloads);
  // `Table<char*>::kind` names the arguments it writes; the instance has the defaults too.
  appendDefaultPatterns(primary, args, depth, enclosing);
  for (const Ty* a : args)
    if (!a || !a->isKnown() || types.isDependent(a))
      return nullptr;
  // A specialisation whose pattern names the class being matched (Unreal Engine's IsUECoreType.h:
  // `TIsUECoreVariant<T, TC, enable_if<TIsUECoreVariant<T>::Value && ...>::type>`): that class is incomplete
  // while it is matched, which C++ takes as a substitution failure. Matched again within, it recursed to
  // the nesting limit each time: 28 million matches in 4 minutes of checking the converted Core, which
  // now takes 5 s. Asked again for while it is matched, the arguments pick the primary template, there: a cached
  // computation inside the match keeps nothing it computed (cycleCutAt), as a later asker's match picks the specialisation.
  struct BeingMatched
  {
    std::vector<const void*> key;
    int level;
  };
  static thread_local std::vector<BeingMatched> beingMatched;
  std::vector<const void*> matchKey{primary};
  matchKey.insert(matchKey.end(), args.begin(), args.end());
  for (const BeingMatched& m : beingMatched)
    if (m.key == matchKey)
    {
      cutCycle(m.level);
      ++matchesCut;
      return nullptr;
    }
  beingMatched.push_back({std::move(matchKey), cachedLevels});
  ++matchesUnderWay;
  struct Done
  {
    ~Done()
    {
      beingMatched.pop_back();
      --matchesUnderWay;
    }
  } done;
  // The instance of specialization c: the enclosing instance's arguments where this is a member template, then those of c's own
  // parameters (ClassDecl::instanceParams).
  auto instanceOf = [&](Decl* c, const std::vector<const Ty*>& own) -> const Ty*
  {
    const Span<Decl*> params = effectiveParams(c);
    std::vector<const Ty*> all;
    for (size_t i = 0, outer = enclosingParamCount(c); i < outer && i < params.size(); ++i)
    {
      const Ty* a = enclosing ? enclosing->find(params[i]) : nullptr;
      all.push_back(a ? a : types.param(params[i]));
    }
    all.insert(all.end(), own.begin(), own.end());
    return types.classType(c, Span<const Ty*>{all.data(), uint32_t(all.size())});
  };
  auto specialization = [](const Entry& e) -> ClassDecl*
  {
    auto* c = e.decl && e.decl->kind == NodeKind::ClassDecl && (e.decl->flags & DF_Specialization) ? static_cast<ClassDecl*>(e.decl) : nullptr;
    return c && c->isDefinition && !c->name.empty() ? c : nullptr;
  };
  // `template<> struct is_optional<int>`: the written arguments, then the primary's defaults. No partial one is asked whether it matches
  // then: the constraint of one may ask what is an error to ask there, about a class in its own base clause.
  for (const Entry& e : *l.overloads)
    if (ClassDecl* c = specialization(e); c && c->templateParams.empty() && specializedFor(c, primary, args, depth, enclosing))
      return instanceOf(c, {});
  std::vector<Decl*> partials;
  std::vector<std::vector<const Ty*>> arguments; // (the arguments deduced for the parameters of each)
  for (const Entry& e : *l.overloads)
  {
    ClassDecl* c = specialization(e);
    if (!c || c->templateParams.empty())
      continue;
    std::vector<const Ty*> deduced;
    if (!matchPatterns(c, primary, args, deduced, depth, enclosing))
      continue;
    // Its constrained template parameters' constraints, for the deduced arguments ([temp.spec.partial.match]
    // 2: a partial specialisation whose constraints are not satisfied does not match; until 2026-11-06
    // they were never checked: `template<Floating T> struct Traits<T>` matched an int and a class).
    bool satisfied = true;
    OrdinaryLayout ordinary; // (constraintsHold's)
    Subst own = enclosing ? *enclosing : Subst{};
    for (size_t i = 0; i < c->templateParams.size() && i < deduced.size(); ++i)
      own.pairs.push_back({c->templateParams[i], deduced[i]});
    for (Decl* tp : c->templateParams)
    {
      if (tp->kind != NodeKind::TemplateParamDecl)
        continue;
      std::optional<bool> holds = typeConstraintHolds(static_cast<TemplateParamDecl*>(tp), c, own, depth + 1);
      if (holds && !*holds)
        satisfied = false;
      else if (!holds)
      {
        const Ty* t = own.find(tp);
        if (t && t->isKnown() && !types.isDependent(t) && !mentionsUnknown(t))
        {
          reportCheckerError(c->file, tp->token, "the constraint on " + debugName(static_cast<TemplateParamDecl*>(tp)->name) +
                                                     " of a partial specialization cannot be evaluated for " + types.toString(t, &symbols));
          satisfied = false;
        }
      }
    }
    // Its requires clause (`template<class T> requires Small<T> struct S<T>`), which C++ conjoins after
    // them ([temp.constr.decl] 3); until 2026-11-08 it was never checked: S<double> took it.
    if (satisfied && c->requiresClause)
    {
      std::optional<bool> holds = constraintValue(c->requiresClause, c, own);
      if (holds && !*holds)
        satisfied = false;
      else if (!holds && !argsDependent(deduced))
      {
        reportCheckerError(c->file, c->requiresClause->token, "the requires clause of a partial specialization of " + debugName(c->name.last().symbol) +
                                                                   " cannot be evaluated for its arguments");
        satisfied = false;
      }
    }
    if (satisfied)
    {
      partials.push_back(c);
      arguments.push_back(std::move(deduced));
    }
  }
  if (partials.empty())
    return nullptr;
  std::vector<Decl*> own;
  std::vector<Decl*>& among = tied ? *tied : own;
  const size_t best = mostSpecialized(partials, primary, depth, among);
  // A tie is C++'s error ([temp.spec.partial.match] 1) wherever the name is met: also where only an instance names it (a
  // class template's member, base, data member or default argument, an alias or variable template, a requires clause),
  // which no walk of written code reports (checkSpecializationTie, which reports at the name, the asker with tied).
  // Reported at the first of them, as the instance's arguments say which name it was. Until 2026-12-20 such a name was
  // the first declared, silently (sizeof and layout included).
  if (!tied && among.size() >= 2 && among[0]->file)
  {
    const Ty* named = types.classType(primary, Span<const Ty*>{args.data(), uint32_t(args.size())});
    reportCheckerError(among[0]->file, among[0]->token, "the partial specializations of " + types.toString(named, &symbols) +
                                                           " are ambiguous: " + tiedSpecializationsText(among, primary, depth));
  }
  return instanceOf(partials[best], arguments[best]);
}

auto GlobalScope::Impl::tiedSpecializationsText(const std::vector<Decl*>& tied, Decl* primary, int depth) -> std::string
{
  const std::string unknown = types.toString(types.unknown(), &symbols);
  std::string between;
  for (Decl* c : tied)
  {
    std::vector<const Ty*> patterns;
    std::vector<size_t> valueDependent;
    std::string written = debugName(specializedName(c).symbol) + "<";
    if (specializationPatterns(c, primary, patterns, depth, &valueDependent))
      for (size_t i = 0; i < patterns.size(); ++i)
      {
        std::string argument = types.toString(patterns[i], &symbols);
        for (size_t at = 0; (at = argument.find(unknown, at)) != std::string::npos;) // (`Num<i32(sizeof(T))>`'s)
          argument.replace(at, unknown.size(), "(a value its parameters decide)");
        written += (i ? ", " : "") + argument;
      }
    between += (between.empty() ? "" : " and ") + written + "> (" + locationOf(c->file, c->token) + ")";
  }
  return between;
}

auto GlobalScope::Impl::lookupQualified(const QualifiedName& name, Scope* context, const LocalStack* locals, int depth, const Subst* subst,
                                        const std::vector<Decl*>* elementPacks, uint32_t elementIndex) -> Lookup
{
  Lookup l = lookupWritten(name, context, locals, depth, subst, elementPacks, elementIndex);
  if (l.found == Found::No && l.twoAt == UINT32_MAX && name.parts.size() > 1 && !name.typeQualifier)
    l = lookupThroughTrait(name, context, locals, depth, subst, elementPacks, elementIndex);
  if (Decl* en = usingEnumerator(l.decl, depth))
    l.decl = en, l.overloads = nullptr, l.scope = nullptr;
  // Required `this.` (design.md 23c): here, for every reader of a marked name, the walk, the evaluator, a template
  // argument or a constant the parser read as a type (`Box<limit>`, `sizeof(limit)`).
  return name.requiresThis   ? bareNameOutside(name, l, context, locals, subst)
         : name.laterMembers ? withoutLaterMembers(name, l, context, locals)
                             : l;
}

auto GlobalScope::Impl::lookupThroughTrait(const QualifiedName& name, Scope* context, const LocalStack* locals, int depth, const Subst* subst,
                                           const std::vector<Decl*>* elementPacks, uint32_t elementIndex) -> Lookup
{
  for (uint32_t n = 1; n <= 2 && n < name.parts.size(); ++n) // (`RemovePointer<T>::`, `std::RemovePointer<T>::`)
  {
    NamedType trait{};
    trait.kind = NodeKind::NamedType;
    trait.name = name;
    trait.name.parts.count = n;
    if (!typeTraitPart(trait.name, context, locals, depth + 1))
      continue;
    QualifiedName rest = name;
    rest.global = false;
    rest.typeQualifier = &trait;
    rest.parts.data += n;
    rest.parts.count -= n;
    Lookup l = lookupWritten(rest, context, locals, depth + 1, subst, elementPacks, elementIndex);
    if (l.twoAt != UINT32_MAX)
      l.twoAt += n;
    return l;
  }
  return {};
}

auto GlobalScope::Impl::lookupInScopeOrPrivate(Scope* s, Scope* context, uint32_t symbol, Lookup& out, int depth, const LocalStack* locals,
                                               bool scopesOnly) -> bool
{
  // A using-declaration does not find itself. What `private using ::price;` names is the global price, which the names of its
  // own audience, its own among them, hide in its file (narrower); what `using ::price;` at the top level names is what the
  // others there declare, and nothing where there is none. Until 2026-12-22 both found themselves: the name was then unusable,
  // and nothing was said of one that nothing else declares.
  const Decl* self = locals && locals->code && locals->code->kind == NodeKind::UsingNameDecl ? locals->code : nullptr;
  auto other = [&](bool found, bool narrower = true)
  {
    if (!found || !self)
      return found;
    std::vector<Entry> others;
    bool itself = out.decl == self;
    if (out.overloads)
      for (const Entry& e : *out.overloads)
      {
        itself = itself || e.decl == self;
        if (e.decl != self)
          others.push_back(e);
      }
    if (!itself)
      return true;
    if (narrower || others.empty())
    {
      out = {};
      return false;
    }
    if (const Entry e = pick(others); out.decl == self)
    {
      out.decl = e.decl;
      out.scope = e.scope ? e.scope : scopeOfEntry(e, depth + 1);
    }
    return true;
  };
  auto narrower = [&](Scope* own) { return other(lookupInScope(own, symbol, out, depth, false, false, true, false, scopesOnly)); };
  auto widest = [&]
  {
    if (s == &root || s->library || (s->kind == ScopeKind::Namespace && !s->privateTo && anyNamespacePrivate.load(std::memory_order_relaxed)))
      if (Scope* own = filePrivateScopeIn(privateFileFor(context, locals), s); own && narrower(own))
        return true;
    // (`ns::helper`, `::helper`: a package's or a library's in the namespace, for its code, design.md 15)
    if (s->kind == ScopeKind::Namespace && !s->privateTo && !s->audience && anyAudience.load(std::memory_order_relaxed))
      if (eachAudienceScopeIn(privateFileFor(context, locals), s, narrower))
        return true;
    return other(lookupMember(s, symbol, out, depth, scopesOnly), false); // (`X::name`: a member of X, never X's template parameter of that name)
  };
  const bool found = widest();
  // (what is private to a list of functions and classes there beside it, for their code: it hides nothing, and nothing hides it)
  Lookup listed;
  if (s->kind != ScopeKind::Namespace || !lookupListed(symbol, s, context, locals, listed, depth) || (scopesOnly && !mayNameScope(listed.decl)))
    return found;
  out = found ? sameNameTogether(out, listed, depth) : listed;
  return true;
}

auto GlobalScope::Impl::reportSpecializationsOfNothing(std::vector<std::pair<Scope*, uint32_t>> names) -> void
{
  // (a private name's scope is no namespace of the program's: a specialization there may be one of a wider name's template)
  std::erase_if(names, [](const auto& name)
  {
    const Scope* s = name.first;
    while (s && !s->privateTo && !s->audience)
      s = s->parent;
    return s != nullptr;
  });
  auto first = [](const auto& name) { return name.first->find(name.second)->front().decl; };
  std::sort(names.begin(), names.end(), [&](const auto& a, const auto& b) { return declaredBefore(first(a), first(b)); });
  std::vector<std::pair<Scope*, uint32_t>> ofNothing;
  for (auto [ns, symbol] : names)
  {
    // (one in a named inline namespace of this one is its too)
    if (Lookup l; std::any_of(ns->inlineScopes.begin(), ns->inlineScopes.end(), [&](Scope* s) { return lookupInScope(s, symbol, l, 0); }))
      continue;
    std::string name(symbols.name(symbol));
    for (const Entry& e : *ns->find(symbol))
      if (e.decl->file && !e.decl->file->isLibrary && !e.decl->file->isImported)
      {
        // (private to another file, or to an audience this one is not in, design.md 15)
        std::string hidden = hiddenBy(symbol, e.decl->file, nullptr, ns);
        reportCheckerError(e.decl->file, e.decl->token,
                           "'" + name + "' is " + (hidden.empty() ? "not declared" : "private to " + hidden) +
                             (ns == &root && stdScope && stdScope->find(symbol) ? "; did you mean std::" + name + "?" : "") +
                             " (a specialization names its template)");
        ofNothing.push_back({ns, symbol});
      }
  }
  // (they name nothing: the template that another file or a list of functions and classes has of the name stays alone for its code)
  for (auto [ns, symbol] : ofNothing)
    ns->shardFor(symbol).map.erase(symbol);
}

auto GlobalScope::Impl::namesTemplateAlone(const Decl* d, const Lookup& l, const NamePart& part, Scope* context) -> bool
{
  if (part.hasTemplateArgs || !d || d->templateParams.empty())
    return false;
  if (d->kind == NodeKind::UsingAliasDecl)
    return true;
  return (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl) && !(d->flags & DF_Specialization) && !(l.foundIn && l.foundIn->owner == d) &&
         !l.injectedOf && !inCodeOf(context, l.scope ? l.scope : d->ownScope);
}

auto GlobalScope::Impl::inCodeOf(Scope* context, const Scope* cls) -> bool
{
  if (!cls)
    return false;
  for (Scope* s = context; s; s = s->parent)
    if (s == cls)
      return true;
  return false;
}

auto GlobalScope::Impl::lookupWritten(const QualifiedName& name, Scope* context, const LocalStack* locals, int depth, const Subst* subst,
                                      const std::vector<Decl*>* elementPacks, uint32_t elementIndex) -> Lookup
{
  Lookup out;
  if (name.empty() || depth > 24)
    return out;
  // A name of one part is what the code around it sees: it asks for nothing of what the parts of a qualified name are found by.
  if (name.alone() && name.parts[0].special == 0 && name.parts[0].symbol != UINT32_MAX)
  {
    out = lookupUnqualified(name.parts[0].symbol, context, locals, depth);
    // (one that a `::` follows, cut from a longer name: a variable, a function or an enumerator of the name hides nothing there)
    if (name.parts[0].qualifies && foundNoScope(out))
      if (const Lookup scopes = lookupUnqualified(name.parts[0].symbol, context, locals, depth, true); scopes.found != Found::No)
        out = scopes;
    if (out.found == Found::No)
      return {};
    if (out.found == Found::Dependent)
    {
      out.parameterPart = 0;
      return out;
    }
    out.namedIn = nullptr;
    out.closedPart = false;
    out.openPart = false;
    return out;
  }
  // The name's own nodes (its type qualifier, its template arguments) as a pack expansion's pattern typed
  // for one element sees them: `(IsRef<Ts>::v + ...)` over <int&, int&> is IsRef<int&>'s v, a partial
  // specialization's, for each element (it took the primary's for every one: IsRef<Pack> matched none).
  TypeContext own{context, locals, subst};
  own.elementPacks = elementPacks;
  own.elementIndex = elementIndex;
  // What is declared around such a pattern has the packs whole: the class the name is written in, its bases, its member
  // aliases. Until 2026-12-23 `This::count`, `Same::count` of `using Same = Row<Ts...>;` in a pattern made a class of the one
  // element, whose static assertions were checked, and whose members were found where it picks a specialization.
  Subst wholeSubst;
  const Subst* around = withPacksWhole(own, wholeSubst);
  Scope* current = name.global ? &root : nullptr;
  const Ty* currentTy = nullptr; // the class current is the scope of, when its arguments are known
  bool closedPart = false;       // (Lookup::closedPart)
  bool openPart = false;         // (Lookup::openPart)
  if (name.typeQualifier)
  {
    // `decltype(this->inventories)::mapped_type`: the name inside the class the type names. (A reference has no members: with
    // `Belt& belt`, `decltype(belt)::LIMIT` names nothing.)
    const Ty* q = convertType(name.typeQualifier, own, depth + 1);
    q = q ? types.unqualified(q) : nullptr;
    auto descriptorType = [&](Type* t) {
      Expr* x = t && t->kind == NodeKind::DecltypeType ? static_cast<DecltypeType*>(t)->expr : nullptr;
      auto* m = x && x->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(x) : nullptr;
      return m && m->op == P::Dot && m->base && m->base->kind == NodeKind::NameExpr && m->member.parts.size() == 1 &&
             symbols.name(m->member.parts[0].symbol) == "type" && static_cast<NameExpr*>(m->base)->resolved &&
             static_cast<NameExpr*>(m->base)->resolved->kind == NodeKind::TemplateParamDecl;
    };
    if ((!q || !q->isKnown()) && descriptorType(name.typeQualifier))
    {
      out.found = Found::Dependent; // (`a.type::baseID` where the element a is bound to is not known yet: each element's walk names it)
      return out;
    }
    if (!q || !q->isKnown())
      return out;
    if (types.isDependent(q))
    {
      out.found = Found::Dependent;
      return out;
    }
    if (q->kind == TyKind::Class)
      currentTy = q;
    current = q->kind == TyKind::Class ? classScopeOf(q) : q->kind == TyKind::Enum && q->decl ? q->decl->ownScope : nullptr;
    if (!current)
      return out;
  }
  // The type a plain alias found as a qualifier stands for: what it writes, in its own scope (a local one in the naming
  // code's, with its locals: whereDeclared), under the naming code's arguments. One outside every template and not local names no template
  // parameter, so that is its declared type under any arguments, which declaredTypeOf keeps: converted again at each
  // mention, a chain of aliases whose template arguments name the previous alias's constants (Unreal's TraceLog fields,
  // `typedef TField<Field1_Meta::Index + 1, Field1_Meta::Offset + Field1_Meta::Size, T> Field2_Meta;`) converted every
  // earlier link once per mention, doubling the time with each link.
  auto aliasedType = [&](Decl* alias, bool local, const Subst* under) -> const Ty*
  {
    if (!local && outsideTemplates(alias))
      return declaredTypeOf(alias, nullptr, depth + 1);
    if (local)
    {
      // (in a lambda that an expansion's pattern writes, the element's: `[]() { using Policy = PolicyOf<Ts>; return Policy::LIMIT;
      // }()...`, whose LIMIT was the primary's in each until 2026-12-27, silently)
      TypeContext atAlias{context, locals, under};
      atAlias.elementPacks = elementPacks;
      atAlias.elementIndex = elementIndex;
      std::optional<LocalStack> room;
      whereDeclared(alias, atAlias, room);
      return convertType(plainAliasType(alias), atAlias, depth + 1);
    }
    const LocalStack ofAlias = namesAround(alias);
    // (one of a class that a function's instance declares: that instance's arguments, `using Base = Mine;` with the function's
    // `using Mine = T;`)
    Subst ofInstance;
    if (const Subst* own = instanceSubstOf(alias))
    {
      ofInstance = *own;
      if (under)
        for (const Subst::Pair& p : under->pairs)
          if (!ofInstance.find(p.param))
            ofInstance.pairs.push_back(p);
      under = &ofInstance;
    }
    return convertType(plainAliasType(alias), TypeContext{lexicalScopeOf(alias), &ofAlias, under}, depth + 1);
  };
  for (size_t i = 0; i < name.parts.size(); ++i)
  {
    const NamePart& part = name.parts[i];
    bool last = i + 1 == name.parts.size();
    if (part.special == 1)
    {
      // Destructor name: resolves to the class itself.
      if (!last)
        return {};
      if (current)
        lookupInScopeOrPrivate(current, context, part.symbol, out, depth, locals);
      else
        out = lookupUnqualified(part.symbol, context, locals, depth);
      return out;
    }
    if (part.special == 2 && part.opToken < uint32_t(P::Count))
    {
      if (!last)
        return {};
      // (Not found is not found: `super::operator!=` of a class declaring none names no class.)
      uint32_t symbol = opSymbols[part.opToken];
      out = Lookup{};
      if (current)
        lookupInScopeOrPrivate(current, context, symbol, out, depth, locals);
      else
        out = lookupUnqualified(symbol, context, locals, depth);
      return out;
    }
    if (part.special != 0 || part.symbol == UINT32_MAX)
    {
      // conversion operators and `decltype(...)` components: the class scope is the result.
      if (current)
      {
        out.found = current->kind == ScopeKind::Namespace ? Found::Global : Found::Member;
        out.decl = current->owner;
        out.scope = nullptr;
        return out;
      }
      return {};
    }
    Lookup step;
    if (current)
    {
      const auto inCurrent = [&](Lookup& found, bool scopesOnly)
      {
        lookupInScopeOrPrivate(current, context, part.symbol, found, depth, locals, scopesOnly);
        // `using Context = typename Decoder<T>::Context;` in Decoder: the class does not have the alias yet, whose type this is, so
        // the name is the member that it inherits ([basic.scope.pdecl] 3). (Until 2026-12-22 the alias itself, "nested more than
        // 4096 deep": OpenImageIO's demosaicing.) And a variable's, `decltype(Net::queue) Net::queue;`, is its other declaration.
        const bool own = locals && locals->typeOf && found.decl == locals->typeOf;
        if (const Entry* beside = own && !LocalStack::aliasOf(found.decl) ? besideOwn(found.overloads, found.decl) : nullptr)
          found.decl = beside->decl;
        else if (own && current->kind == ScopeKind::Class)
        {
          found = Lookup{};
          ensureBases(current, depth);
          for (Scope* b : current->baseScopes)
            if (lookupMember(b, part.symbol, found, depth + 1, scopesOnly))
              break;
        }
        if (currentTy)
          lookupThroughBaseInstances(currentTy, part.symbol, found, depth, scopesOnly); // `G<0>::type` with G<N> : E<N> and E<0> a specialisation
      };
      inCurrent(step, false);
      // (before a `::` a variable, a function or an enumerator of the name hides nothing, [basic.lookup.qual] 1: until 2026-12-29
      // `Two::Inner::DEEP` with a class Inner in one base and a function of the name in the other was an error)
      if ((!last || part.qualifies) && foundNoScope(step))
        if (Lookup scopes; inCurrent(scopes, true), scopes.found != Found::No)
          step = scopes;
    }
    else
      step = lookupUnqualified(part.symbol, context, locals, depth, !last);
    if (step.found == Found::No)
      return {};
    if (step.found == Found::Dependent)
    {
      if (!last && subst && step.decl && step.decl->kind == NodeKind::TemplateParamDecl)
      {
        const Ty* sub = elementOf(step.decl, subst->find(step.decl), own); // (`Ts::value` in a pattern: the element's)
        // `L<Ts...>::name` with L a template template parameter: the class its template makes of these arguments, the
        // specialization they pick among them, as the type `L<Ts...>` is. Until 2026-12-22 the template itself, so that the
        // name was the primary's member, silently (spec templates/member_of_a_template_template_parameters_instance).
        if (sub && part.hasTemplateArgs)
        {
          NamedType written{};
          written.kind = NodeKind::NamedType;
          written.name = name;
          written.name.parts.count = uint32_t(i + 1);
          const Ty* applied = convertType(&written, own, depth + 1);
          sub = applied ? types.unqualified(applied) : nullptr;
        }
        if (sub && sub->kind == TyKind::Class && sub->decl)
          if (Scope* inside = classScopeOf(sub))
          {
            current = inside; // `Policy::getCoordinate` with Policy = VerticalPolicy: the rest inside that class
            currentTy = sub;
            openPart = openPart || types.isDependent(sub);
            continue;
          }
        if (sub && sub->kind == TyKind::Enum && sub->decl && sub->decl->ownScope)
        {
          current = sub->decl->ownScope; // `E::values` with E = Direction: the enum's members
          currentTy = nullptr;
          continue;
        }
        // `T::value` with T = short (or a pointer, a reference, an array, a function): no class, so it names nothing,
        // a substitution failure (until 2026-11-10 dependent on T, so the name was T itself: `concept C = T::value;`
        // was "not a constant yet" for C<short>, where C++ has it not satisfied).
        if (sub && sub->isKnown() && sub->kind != TyKind::Class && sub->kind != TyKind::Enum && sub->kind != TyKind::Pack &&
            !types.isDependent(sub) && !mentionsUnknown(sub))
          return {};
      }
      out = step;
      out.found = Found::Dependent;
      out.parameterPart = uint32_t(i);
      return out; // `T::type`: dependent on a template parameter.
    }
    if (!last && step.decl && step.foundIn && step.foundIn->kind == ScopeKind::Class)
      closedPart = closedPart || step.decl->access == Access::Private || step.decl->access == Access::Protected ||
                   step.decl->kind == NodeKind::UsingNameDecl ||
                   (current ? current != step.foundIn && closesMembers(current) : !inCodeOf(context, step.foundIn));
    if (last)
    {
      // A `when` data member of a class template's instance (design.md 19): the instance's own, of several of the name too, and none
      // where it has none.
      if (step.decl && step.decl->when && step.decl->whenKnown < 0 && currentTy && currentTy->kind == TyKind::Class && !types.isDependent(currentTy) &&
          step.foundIn && step.foundIn->kind == ScopeKind::Class)
      {
        int holding = 0;
        bool undecided = false;
        Decl* const there = whenMemberOf(step.decl, memberSubst(currentTy, step.foundIn, depth), holding, undecided, depth + 1);
        if (!there && !undecided)
        {
          out = Lookup{};
          out.absent = step.decl;
          out.foundIn = step.foundIn;
          return out;
        }
        if (there && there != step.decl)
        {
          step.decl = there;
          step.overloads = nullptr;
        }
      }
      step.namedIn = current;
      step.closedPart = closedPart;
      step.openPart = openPart;
      return step;
    }
    // Two classes, enumerations or namespaces of the name, two bases' members or what two using-directives reach: nothing past it is
    // found (Walker::reportUndeclared says why). So is a class template's injected class name, bare, that two bases have (`Box::make()`
    // in `struct Two : Box<i8>, Box<i16>`). Until 2026-12-29 the rest was looked up in the first one's scope, silently.
    if ((step.ambiguousWith || step.twiceIn) && (!current || currentTy || current->kind != ScopeKind::Class) &&
        namesTwo(step, part, currentTy, own, depth))
    {
      out = Lookup{};
      out.twoAt = uint32_t(i);
      return out;
    }
    // A specialization's own name, bare, as a qualifier in its code (`Box::id()` in `template<> struct Box<i32>`): the
    // specialization ([temp.local] 1), where the lookup found the template it specializes, as typeOfTypeDecl takes the bare
    // name as a type. Until 2026-12-02 the rest of the name was looked up in the primary's scope: `Box::id()` there called
    // the primary's id, silently, in a partial specialization's code too.
    if (!part.hasTemplateArgs && step.decl && step.decl->kind == NodeKind::ClassDecl && !(step.decl->flags & DF_Specialization) &&
        !step.decl->templateParams.empty())
      for (Scope* s = context; s; s = s->parent)
        if (s->kind == ScopeKind::Class && s->owner && s->owner->kind == NodeKind::ClassDecl && (s->owner->flags & DF_Specialization) &&
            specializes(static_cast<ClassDecl*>(s->owner), step.decl) && s->owner->ownScope)
        {
          step.decl = s->owner;
          step.scope = s->owner->ownScope;
          step.overloads = nullptr;
          step.found = Found::Member;
          step.foundIn = s;
          break;
        }
    // A specialization's injected class name, bare, found through a class derived from it (`Traits::range` in `struct D :
    // Traits<f32>`, or Traits<i16*> of a partial specialization Traits<T*>): that specialization, as in its own code. Two
    // bases' of one template: two classes, nothing found (Walker::reportUndeclared says so).
    if (!part.hasTemplateArgs && step.injectedAlso)
      return {};
    if (!part.hasTemplateArgs && step.injectedOf && step.decl && step.decl->kind == NodeKind::ClassDecl && step.injectedOf->owner &&
        step.injectedOf->owner->ownScope)
    {
      step.decl = step.injectedOf->owner;
      step.scope = step.injectedOf->owner->ownScope;
      step.overloads = nullptr;
      step.found = Found::Member;
      step.foundIn = step.injectedOf;
    }
    // A template's name without its arguments, outside its own code: no class, so nothing past it is found ([temp.names] 1;
    // Walker::reportUndeclared says so). Until 2026-12-12 the rest was looked up in the primary's scope: `Traits::range` was the
    // primary's member where a specialization's was meant, silently (Blender's conversion wrote one for a template parameter of the
    // name), and so in a class derived from a specialization.
    if (namesTemplateAlone(step.decl, step, part, context))
      return {};
    const Ty* stepTy = nullptr; // the class step names, when its arguments are known
    // An alias that a template's code declares, `using Policy = typename Select<T>::Type;`, and an alias template's instance: the scope
    // that its entry has is the static lookup's, which goes by the primary templates. What the arguments known here make of the alias
    // decides, below. Until 2026-12-27 that only where the static lookup's class is a template's instance: `Container<Item>::Policy::COUNT`
    // was the primary Select's Type's, silently, where Item picks a specialization
    // (templates/name_through_a_member_alias_is_the_instance_s_class_s).
    const bool aliasInTemplate = step.decl && !isNamespaceAlias(step.decl) &&
                                 (plainAliasType(step.decl) ? !outsideTemplates(step.decl) : step.decl->kind == NodeKind::UsingAliasDecl);
    // The rest of the name inside the class or enumeration that an alias stands for (`ResultType::Nothing` with `using ResultType = R;`
    // and R an enum), of a class template's instance the specialization its arguments pick, as the instance written out has it. (Until
    // 2026-12-02 the primary's scope, so that `Base<C>::Impl::template Apply<T>` with `using Impl = SelectIfImpl<C>;` was the
    // primary's Apply where SelectIfImpl<false> is an explicit specialization, silently.)
    auto enter = [&](const Ty* at)
    {
      if (!at || !at->decl || (at->decl->attributes & ATTR_Draft) || types.isDependent(at))
        return false;
      if (at->kind == TyKind::Class)
        at = resolveSpecialization(types.unqualified(at), depth + 1); // (unknown where what picks among its specializations is)
      if (!at || !at->decl)
        return false;
      Scope* const inside = at->kind == TyKind::Class ? classScopeOf(at) : at->kind == TyKind::Enum ? at->decl->ownScope : nullptr;
      if (!inside)
        return false;
      current = inside;
      currentTy = at->kind == TyKind::Class ? at : nullptr;
      out = step;
      return true;
    };
    // Whether what an alias stands for here, which enter did not take, has no members, the arguments of the templates around the
    // alias being known: a type that does not form (Item's Select has no Type), an i32, a pointer, a class only declared. Nothing past
    // it is found then, what the primary's has least of all. local: it is one of the naming code's own, which may be a generic lambda's,
    // whose parameters only a call gives a type.
    auto hasNoMembers = [&](const Ty* at, const Decl* around, const Subst* under, bool local)
    {
      if ((at && at->isKnown() && types.isDependent(at) && !namesMissingMember(at)) || isNamespaceAlias(step.decl))
        return false;
      auto unbound = [&](const LocalStack::Item& item)
      { return item.decl && item.decl->kind == NodeKind::TemplateParamDecl && !(under && under->find(item.decl)); };
      return argumentsKnown(around, under ? *under : Subst{}) &&
             !(local && locals && std::any_of(locals->items.begin(), locals->items.end(), unbound));
    };
    // The arguments under which the instance that has the member step declares it: the qualifier's class's or its base's; for a bare
    // name those of the base that it was found in.
    auto memberArguments = [&]() -> Subst
    {
      if (!step.foundIn || step.foundIn->kind != ScopeKind::Class)
        return {};
      if (currentTy)
        return currentTy->kind == TyKind::Class ? memberSubst(currentTy, step.foundIn, depth) : Subst{};
      return i == 0 ? baseSubstForUnqualified(step, own, depth) : Subst{};
    };
    if (part.hasTemplateArgs && step.decl && step.decl->kind == NodeKind::ClassDecl)
    {
      // `Limits<int>::max`: the specialisation for these arguments, when there is one.
      std::vector<const Ty*> args;
      const TypeContext& actx = own;
      Decl* primary = step.overloads ? primaryOf(*step.overloads) : step.decl;
      // A member template's enclosing instance (Wrapper<int>::Pick3<int>: T is int; a base's, for a member template of a base),
      // or in the enclosing template's own code the instance it is checked for: `Pick<f64, f64>::kind` in a member of Outer<R>,
      // with `template<typename T> struct Pick<T, R>` beside the primary, is the primary's for Outer<i32>. Until 2026-11-30 its
      // specializations were matched by their own arguments alone, R deduced as any parameter, so that it was the
      // specialization's, silently, in both places.
      Subst outer;
      Subst from; // (what binds them)
      if (size_t n = primary ? enclosingParamCount(primary) : 0)
      {
        from = currentTy && currentTy->kind == TyKind::Class ? memberSubst(currentTy, step.foundIn, depth) : baseSubstForUnqualified(step, own, depth);
        Span<Decl*> params = effectiveParams(primary);
        for (size_t i = 0; i < n && i < params.size(); ++i)
        {
          const Ty* a = from.find(params[i]);
          if (!a && !currentTy && around)
            a = around->find(params[i]);
          outer.pairs.push_back({params[i], a ? a : types.param(params[i])});
        }
      }
      // (which the types of its constant parameters may name: until 2026-12-29 `Num<5>::V` of a `template <T N> struct Num` in
      // Outer<T>, with `template <> struct Num<5>` beside it, was the primary's, silently)
      EarlierArguments earlier = EarlierArguments::of({}, {}, &outer);
      for (size_t i = 0; i < part.templateArgs.size(); ++i)
      {
        args.push_back(templateArgument(part.templateArgs[i], parameterFor(primary, i), actx, depth + 1, earlier.get())); // types, and constants for value parameters
        earlier.add(parameterFor(primary, i), args.back());
      }
      // `typename Nest<I - 1, T*>::Type` in a member of Nest's primary: the injected class name,
      // written with arguments, names the template, whose specialisations they may pick (in a file with private names,
      // beyond them: lookupAt; until 2026-12-01 none there, and `Count<I - 1>` was the primary's instance for every I).
      Lookup entries = step;
      if (!entries.overloads && primary && (primary->attributes & ATTR_Specialized))
        if (Lookup home; lookupAtDeclaration(primary, part.symbol, home, depth + 1, false) && home.overloads)
        {
          entries = home;
          if (primary->kind == NodeKind::ClassDecl)
            normalizeValueArgs(primary->templateParams, args, depth + 1);
        }
      // Known arguments of a class template not nested in one: the class they name as typeOfTypeDecl picks it, which keeps
      // the answer (resolveSpecialization's). Until 2026-12-01 matched anew at each mention: `CommandTraits<Tcmd>::CbArgs`
      // compared the 146 explicit specializations' arguments in each of the 3,942 instances OpenTTD's network command
      // dispatch table makes: its check took 38.9 s before this, 12.6 s after.
      // (Of a primary template that is only declared, `template<typename T> struct traits;`, the lookup gives a specialization
      // for its scope: the same there. Until 2026-12-21 each mention of one was matched anew, and what its patterns, default
      // arguments and members name matched within, so that the time grew exponentially with the depth of a type whose traits
      // ask its parts' traits: `a * b * c` of Eigen's matrices did not end.)
      bool known = outer.empty() && step.overloads && step.decl && primary && primary->kind == NodeKind::ClassDecl &&
                   (step.decl == primary || (step.decl->flags & DF_Specialization)) && (primary->attributes & ATTR_Specialized) && !args.empty();
      for (const Ty* a : args)
        known = known && a && a->isKnown() && !types.isDependent(a) && !mentionsUnknown(a);
      if (const Ty* t = known ? typeOfTypeDecl(step.decl, step, part, actx, depth + 1) : nullptr;
          t && t->kind == TyKind::Class && t->decl && (t->decl == primary || (t->decl->flags & DF_Specialization)) && !types.isDependent(t) &&
          !mentionsUnknown(t))
      {
        if (t->decl != step.decl)
        {
          step.decl = t->decl;
          step.scope = t->decl->ownScope;
        }
        stepTy = t;
      }
      else if (const Ty* spec = matchSpecialization(entries, args, depth, nullptr, outer.empty() ? nullptr : &outer))
      {
        step.decl = spec->decl;
        step.scope = spec->decl->ownScope;
      }
      else if (primary && (primary->attributes & ATTR_Specialized) && argsUndecided(args))
        return {}; // (an argument the checker could not work out: which class it names is not known, never the primary's)
      else if ((step.decl->flags & DF_Specialization) && !argsDependent(args))
      {
        // The name picked a specialisation for its scope, the primary template having no
        // definition (`template<typename...> struct IndexInTemplateList;`), and none matches
        // these arguments: an incomplete class, whose members are not found.
        step.decl = primary;
        step.scope = primary ? primary->ownScope : nullptr;
        if (!primary)
          return {};
      }
      // (a member class template's: the instance's of the class around it, `Holder<Item>::Of<i8>::Kept::Policy`)
      if (const Ty* t = stepTy         ? nullptr
                        : from.empty() ? typeOfTypeDecl(step.decl, step, part, actx, depth + 1)
                                       : typeOfTypeDecl(step.decl, step, part, TypeContext{step.foundIn, nullptr, &from}, depth + 1, &own);
          t && t->kind == TyKind::Class && !types.isDependent(t))
        stepTy = t;
    }
    else if (!aliasInTemplate && step.scope && step.scope->kind == ScopeKind::Class && step.scope->owner && effectiveParams(step.scope->owner).empty())
      stepTy = types.classType(step.scope->owner, {});
    else if ((subst || currentTy) && !part.hasTemplateArgs && step.scope && step.scope->kind == ScopeKind::Class && step.scope->owner &&
             step.decl == step.scope->owner && step.decl->kind == NodeKind::ClassDecl)
    {
      // `Outer<false>::Picked::which`, Picked a class of Outer<C>'s with no parameters of its own: the Picked of that instance,
      // so that its bases are the ones Outer<false>'s arguments pick. Until 2026-12-02 no class, and a member found in a base
      // was the static lookup's: the primary's, where the base is a member template of a class with a specialization
      // (`struct Picked : SelectIfImpl<C>::template Apply<T1, T2> {};`), silently.
      // (And `Outside<i32>::Common::kind`, a base by its injected class name: the instance Outside<i32> derives from.)
      if (currentTy && currentTy->kind == TyKind::Class)
        if (const Ty* t = memberTypeOf(currentTy, part.symbol, depth + 1);
            t && t->kind == TyKind::Class && !types.isDependent(t) && classScopeOf(t) == step.scope)
          stepTy = t;
      // `typename G::type` in a member of G<N>, instantiated: the injected class name is the
      // instance whose body this is, G<0>, so that its bases are the ones its arguments pick.
      if (!stepTy && subst)
        if (const Ty* self = selfType(step.decl))
          if (const Ty* sub = types.unqualified(substitute(self, *around, depth + 1)); sub && sub->kind == TyKind::Class && !types.isDependent(sub))
            stepTy = sub;
    }
    else if (step.scope && step.scope->kind != ScopeKind::Namespace && plainAliasType(step.decl))
    {
      // `using HorizontalScrollBar = ScrollBar<HorizontalPolicy>;` then
      // `HorizontalScrollBar::PolicyType::defaultStyle`: the instantiation the alias names, so
      // that a member alias of ScrollBar after it has HorizontalPolicy for Policy.
      Decl* alias = step.decl;
      bool local = step.found == Found::Local;
      // A member alias of a class whose arguments are known, `AliasBase<false>::Impl` with `using Impl = SelectIfImpl<C>;`:
      // under them, not under the arguments of the code naming it, where AliasBase's C is no parameter (until 2026-12-02 so,
      // and the rest of the name was looked up in the primary's scope, silently, where SelectIfImpl<false> is a specialization).
      if (Subst ms = memberArguments(); !ms.empty())
      {
        const Ty* at = declaredTypeOf(alias, &ms, depth + 1);
        if (enter(at))
          continue;
        if (hasNoMembers(at, alias, &ms, false))
          return {};
      }
      const Subst* under = local && locals ? locals->substOf(alias, subst) : around;
      const Ty* at = aliasedType(alias, local, under);
      if (enter(at))
        continue;
      if (hasNoMembers(at, alias, under, local))
        return {};
      if (step.scope->kind == ScopeKind::Class && step.scope->owner && effectiveParams(step.scope->owner).empty())
        stepTy = types.classType(step.scope->owner, {});
    }
    // (a typedef as well: `typedef Types::TrackFollower TrackFollower;` in OpenTTD's CYapfCostRailT, then
    // `TrackFollower::ErrorCode::None`; until 2026-12-02 an alias written so named nothing here, "codegen does not support
    // an unresolved name (None) yet", where `using` named the enumerator)
    if (Type* aliased = step.scope ? nullptr : plainAliasType(step.decl))
    {
      Decl* alias = step.decl;
      const bool local = step.found == Found::Local;
      // An alias a base class template declares, `ItemPrototype::IDType::IndexType` with
      // `using IDType = IDTypeParameter;` in Prototype<ItemID>: its type under that base's
      // arguments, then the rest of the name inside it.
      if (currentTy && step.foundIn && step.foundIn->kind == ScopeKind::Class)
      {
        Subst ms = memberSubst(currentTy, step.foundIn, depth);
        if (enter(ms.empty() ? nullptr : declaredTypeOf(alias, &ms, depth + 1)))
          continue;
      }
      // The same alias inherited and named unqualified, `IDType::IndexType` in CollisionLayerPrototype
      // (no template) deriving from Prototype<CollisionLayerID>: under the arguments of the base it
      // was found in.
      if (!currentTy && i == 0 && step.found == Found::Member)
      {
        Subst bs = baseSubstForUnqualified(step, TypeContext{context, locals, around}, depth);
        if (enter(bs.empty() ? nullptr : declaredTypeOf(alias, &bs, depth + 1)))
          continue;
      }
      // `using X = T::IDType;` in a template body, or `using IDType = IDTypeParameter;` in the class
      // being instantiated, then `X::IndexType` / `IDType::PrototypeType`: the alias's type under the
      // instantiation's arguments (a member alias in its own class's scope).
      const Ty* aliasedUnderSubst = nullptr;
      if (subst && (local || step.found == Found::Member))
      {
        const Subst* under = local && locals ? locals->substOf(alias, subst) : around;
        aliasedUnderSubst = aliasedType(alias, local, under);
        if (enter(aliasedUnderSubst))
          continue;
        if (local && hasNoMembers(aliasedUnderSubst, alias, under, true))
          return {};
      }
      // `using HorizontalScrollBar = ScrollBar<HorizontalPolicy>;` then
      // `HorizontalScrollBar::PolicyType::defaultStyle`: the instantiation the alias names, so
      // that a member alias of ScrollBar after it has HorizontalPolicy for Policy.
      if (!subst)
      {
        const Ty* at = aliasedType(alias, local, nullptr);
        if (enter(at))
          continue;
        if (local && hasNoMembers(at, alias, nullptr, true))
          return {};
      }
      // `using Kind = Token::Special;` (a local alias, say), then `Kind::None`: the rest of the
      // name inside the type the alias stands for.
      const LocalStack ofAlias = namesAround(alias);
      TypeContext atAlias{context, locals, nullptr};
      std::optional<LocalStack> room;
      if (step.found == Found::Local)
        whereDeclared(alias, atAlias, room);
      if (Scope* inside = step.found == Found::Local ? scopeOfType(aliased, atAlias.scope, atAlias.locals, depth + 1)
                                                     : scopeOfType(aliased, lexicalScopeOf(alias), &ofAlias, depth + 1))
      {
        current = inside;
        currentTy = nullptr;
        openPart = openPart || aliasInTemplate;
        out = step;
        continue;
      }
      // `using IDType = IDTypeParameter;` and then `IDType::PrototypeType` in the class template:
      // dependent on the parameter the alias names, the same type as `IDTypeParameter::PrototypeType`
      // (which an out-of-line definition may write instead). So too under arguments that leave the alias's type a
      // parameter: the class's own, as an out-of-line definition's `typename View<M, UpLo>::PlainObject` is read in the
      // class, where `typedef MatrixType::PlainObject PlainObject;` follows `typedef MatrixType_ MatrixType;` (Eigen's
      // SelfAdjointView). Until 2026-12-13 nothing was found there, the type was unknown, and the definition matched no
      // declaration: spec templates/out_of_line_result_through_member_typedefs_of_a_parameter.
      // (Through further aliases, a function's too: `using Mine = T;` in the function, `using Base = Mine;` in a class of its body.
      // Until 2026-12-23 nothing past the first, and `using typename Base::Kind;` there was a type unknown to every instance.)
      if (!subst || (aliasedUnderSubst && types.isDependent(aliasedUnderSubst)))
        if (Lookup target = parameterOfAlias(alias, depth + 1); target.found == Found::Dependent)
        {
          target.parameterPart = uint32_t(i);
          target.parameterAlias = true;
          return target;
        }
    }
    // An alias template with its arguments, Unreal's `TTupleIndex<Type, Tuple>`, an alias of `TCVTupleIndex<Type, const volatile
    // Tuple>`: the rest of the name inside the specialization the instance's arguments pick, as the instance written out finds it.
    // Until 2026-11-22 the primary's scope its entry has, so that `TTupleIndex<...>::Value` was the primary's 0, silently.
    // And inside the class or enumeration that only the arguments give, `template<typename T> using SequenceOf =
    // decltype(toSequence<T>());`, whose entry has no scope: `SequenceOf<f32>::At<0>`. (Until 2026-12-22 nothing was found
    // there, and a member template's instance was a type of no declaration, which the check said nothing of: Blender's
    // soa_component_t.)
    if (part.hasTemplateArgs && step.decl && step.decl->kind == NodeKind::UsingAliasDecl)
    {
      const Subst ms = memberArguments(); // (`Container<Item>::PolicyOf<i8>::COUNT`)
      TemplateUse use;
      use.part = &part;
      TypeContext naming = ms.empty() ? own : TypeContext{step.foundIn, nullptr, &ms};
      naming.templateUse = &use;
      const Ty* at = typeOfTypeDecl(step.decl, step, part, naming, depth + 1, ms.empty() ? nullptr : &own);
      if (enter(at))
        continue;
      const bool formed = use.of && use.arguments != TemplateUse::Arguments::Failed; // (its arguments)
      if (formed ? use.arguments == TemplateUse::Arguments::Known && hasNoMembers(at, use.of->parent, &use.subst, false) : !at || !at->isKnown())
        return {};
    }
    // `using typename Base<T>::Inner;` in a class template, then `This::Inner::tag`, `Holder<i32[4]>::Kind::count` or a bare
    // `Inner::tag` in the instance's code: the class or enum the using-declaration names as the instance has it, in the
    // specialization its qualifier's arguments pick, as `Base<T>::Inner::tag` written out finds it. Until 2026-12-14 the
    // static lookup's, the primary's member: the primary's Inner::tag and Kind::count where the instance's base is a
    // specialization with its own (spec templates/using_declaration_names_the_member_of_the_specialization_its_arguments_pick).
    bool broughtNothing = false; // (the using-declaration names what has none)
    if (step.decl && step.decl->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(step.decl)->isEnum &&
        step.found == Found::Member && step.foundIn && step.foundIn->kind == ScopeKind::Class && step.foundIn->owner)
    {
      const Ty* self = nullptr;
      if (currentTy && currentTy->kind == TyKind::Class)
        self = instantiationOfBase(currentTy, classScopeOf(currentTy), step.foundIn, depth + 1);
      else if (!currentTy && i == 0)
      {
        // (named bare: the instance whose code this is, or the base of it the name was found in)
        Subst bs = baseSubstForUnqualified(step, TypeContext{context, locals, around}, depth);
        self = selfType(step.foundIn->owner);
        if (self && (!bs.empty() || subst))
          self = substitute(self, bs.empty() ? *around : bs, depth + 1);
      }
      self = self ? types.unqualified(self) : nullptr;
      const bool known = self && self->kind == TyKind::Class && self->decl && !types.isDependent(self) && classScopeOf(self) == step.foundIn;
      // (a member template's arguments, `This::Box<i8>::tag`, typed where the name is written)
      const Subst ss = known ? memberSubst(self, step.foundIn, depth) : Subst{};
      const Ty* at = known ? typeOfTypeDecl(step.decl, step, part, TypeContext{step.foundIn, nullptr, ss.empty() ? nullptr : &ss}, depth + 1, &own) : nullptr;
      at = at ? types.unqualified(at) : nullptr;
      if (enter(at))
        continue;
      // (a member template of the class that the using-declaration names here, its own arguments not known yet: `typename
      // Used<Host>::template With<U>::In`)
      if (Scope* inside = at && at->kind == TyKind::Class && at->decl && types.isDependent(at) ? classScopeOf(at) : nullptr)
      {
        current = inside;
        currentTy = at;
        openPart = true;
        out = step;
        continue;
      }
      broughtNothing = known && hasNoMembers(at, nullptr, nullptr, false);
    }
    // `using Super::AllocatorType;` in a class, then `AllocatorType::RequireRangeCheck`: the alias the using-declaration names
    // as the class its qualifier names has it (`using Super = TCompactSetBase<...>;`, under the arguments of the instance whose
    // member this is), then the rest of the name inside the type it stands for, as the alias inherited and named unqualified
    // is followed above (Unreal's TCompactSet::RangeCheck). Until 2026-12-01 no name: the alias was its base template's own
    // parameter, and the checker found only a static data member of the type beside it ("the condition of an if constexpr is
    // not a constant expression" for an enumerator).
    if (!step.scope && step.decl && step.decl->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(step.decl)->isEnum &&
        step.found == Found::Member && step.foundIn && step.foundIn->kind == ScopeKind::Class && step.foundIn->owner)
    {
      auto* u = static_cast<UsingNameDecl*>(step.decl);
      Lookup target = usingTarget(u, depth + 1);
      if (plainAliasType(target.decl) && target.foundIn && target.foundIn->kind == ScopeKind::Class)
      {
        const Ty* self = currentTy && currentTy->kind == TyKind::Class && classScopeOf(currentTy) == step.foundIn ? currentTy : selfType(step.foundIn->owner);
        if (self && subst && self != currentTy)
          self = substitute(self, *around, depth + 1);
        const Ty* named = self && self->kind == TyKind::Class && !types.isDependent(self) ? usingQualifierOf(u, self, step.foundIn, depth + 1) : nullptr;
        Subst ms = named && !types.isDependent(named) ? memberSubst(named, target.foundIn, depth) : Subst{};
        if (enter(ms.empty() ? nullptr : declaredTypeOf(target.decl, &ms, depth + 1)))
          continue;
      }
    }
    if (broughtNothing)
      return {};
    if (!step.scope)
    {
      // `using typename T::Kind;`, then `Kind::two` where T is not known: dependent on it, as `T::Kind::two` is.
      if (step.decl && step.decl->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(step.decl)->isEnum)
        if (Lookup target = usingTarget(static_cast<UsingNameDecl*>(step.decl), depth + 1); target.found == Found::Dependent)
        {
          target.parameterPart = uint32_t(i);
          target.parameterAlias = true;
          return target;
        }
      // A variable/function used as a qualifier, or an alias we could not follow.
      return {};
    }
    openPart = openPart || (!stepTy && step.scope->kind != ScopeKind::Namespace &&
                            (part.hasTemplateArgs || aliasInTemplate || (step.decl && step.decl->kind == NodeKind::UsingNameDecl)));
    current = step.scope;
    currentTy = stepTy;
    out = step;
  }
  return out;
}
