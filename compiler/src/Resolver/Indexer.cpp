// GlobalScope::Impl, phase 1, indexing (its declarations in Indexer.hpp, part of GlobalScopeImpl.hpp): a translation unit
// of its own since 2026-11-05 (resolver.cpp split, stage 2), moved without a change.
#include "GlobalScopeImpl.hpp"

auto GlobalScope::Impl::simpleName(const QualifiedName& name) -> uint32_t
{
  return name.parts.size() == 1 && name.parts[0].special == 0 ? name.parts[0].symbol : UINT32_MAX;
}

auto GlobalScope::Impl::functionSymbol(const QualifiedName& name) const -> uint32_t
{
  const NamePart& part = name.parts[name.parts.size() - 1];
  if (part.special == 0)
    return part.symbol;
  if (part.special == 2 && part.opToken < uint32_t(P::Count))
    return opSymbols[part.opToken];
  return UINT32_MAX;
}

auto GlobalScope::Impl::noteOutOfLineParams(const Decl* d, Scope* cls) -> void
{
  // One list of parameters per class template around the member, the outermost first, then the member template's own.
  std::vector<Scope*> classes;
  for (Scope* c = cls; c && c->kind == ScopeKind::Class; c = c->parent)
    classes.insert(classes.begin(), c);
  size_t i = 0;
  bool renamed = false;
  for (Scope* c : classes)
    for (size_t k = 0; k < c->templateParams.size() && i < d->templateParams.size(); ++k)
    {
      renamed = renamed || !cls->headerParams.empty() || static_cast<TemplateParamDecl*>(d->templateParams[i])->name != static_cast<TemplateParamDecl*>(c->templateParams[k])->name;
      static_cast<TemplateParamDecl*>(d->templateParams[i])->forItsClass = true;
      outOfLineParamClass[d->templateParams[i++]] = c;
    }
  if (renamed)
    renamedHeaders.insert(d->templateParams[0]);
}

auto GlobalScope::Impl::sameNames(Span<Decl*> header, Span<Decl*> params) -> bool
{
  for (size_t i = 0; i < header.size() && i < params.size(); ++i)
    if (static_cast<TemplateParamDecl*>(header[i])->name != static_cast<TemplateParamDecl*>(params[i])->name)
      return false;
  return true;
}

auto GlobalScope::Impl::specializesMemberTemplate(const FunctionDecl* f, const Decl* cls) const -> bool
{
  // (an explicit specialization of the class is no instance: no header is written for it)
  int instances = 0;
  for (const Decl* c = cls; c && c->kind == NodeKind::ClassDecl; c = c->parent)
    instances += !c->templateParams.empty();
  if (!(f->flags & DF_Specialization) || !f->templateParams.empty() || 1 + f->outerSpecializations <= instances || cls->kind != NodeKind::ClassDecl)
    return false;
  const uint32_t special = DF_Constructor | DF_Conversion;
  const Span<Decl*>& members = static_cast<const ClassDecl*>(cls)->members;
  return std::any_of(members.begin(), members.end(), [&](const Decl* m)
  {
    return m && m->kind == NodeKind::FunctionDecl && !m->templateParams.empty() && (m->flags & special) == (f->flags & special) &&
           ((f->flags & special) || functionSymbol(static_cast<const FunctionDecl*>(m)->name) == functionSymbol(f->name));
  });
}

auto GlobalScope::Impl::partialSpecializationMembers(Decl* d, const QualifiedName& name, Scope* cls) -> Scope*
{
  if (!(d->flags & DF_Specialization) || !d->templateParams.empty())
    return nullptr;
  bool partial = false;
  for (Scope* s = cls; s && s->kind == ScopeKind::Class && s->owner && s->parent && !partial; s = s->parent)
    if (s->owner->kind == NodeKind::ClassDecl && !s->owner->templateParams.empty())
      if (const std::vector<Entry>* entries = s->parent->find(static_cast<ClassDecl*>(s->owner)->name.last().symbol))
        partial = std::any_of(entries->begin(), entries->end(), [](const Entry& e)
        {
          return e.decl && e.decl->kind == NodeKind::ClassDecl && (e.decl->flags & DF_Specialization) && !e.decl->templateParams.empty();
        });
  if (!partial)
    return nullptr;
  TokenScope tokenScope(d->file ? d->file->tokens : nullptr, d->file ? d->file->text : std::string_view());
  const Ty* instance = specializedClassOf(d, name);
  Scope* members = instance && instance->decl ? instance->decl->ownScope : nullptr;
  return members && members != cls ? members : nullptr;
}

auto GlobalScope::Impl::qualifiedByTwo(const Lookup& l, const QualifiedName& name, Scope* context, const LocalStack& locals) -> bool
{
  return (l.ambiguousWith || l.twiceIn || l.twoAt != UINT32_MAX) && lookupQualified(name, context, &locals, 0).twoAt != UINT32_MAX;
}

auto GlobalScope::Impl::reportTwoQualifiers(const Decl* d, const QualifiedName& name, Scope* context, const LocalStack& locals) -> bool
{
  const Lookup l = lookupQualified(name, context, &locals, 0);
  if (l.twoAt == UINT32_MAX || !d->file)
    return false;
  ResolveStats scratch;
  Walker w(*this, scratch, locals, *d->file->tokens, d->file->text);
  w.file = d->file;
  w.scope = context;
  w.reportAmbiguousName(l, name, d->token);
  return true;
}

auto GlobalScope::Impl::reportNoOwner(const Decl* d, const QualifiedName& name, Scope* context) -> void
{
  // (the first part of the qualifier that names nothing, as `n::Missing` of `void n::Missing::Inner::f() {...}`)
  QualifiedName qualifier = name;
  std::string written = name.global ? "::" : "";
  const LocalStack params(d);
  if (reportTwoQualifiers(d, name, context, params))
    return;
  Lookup l;
  Scope* in = name.global ? &root : nullptr;
  for (uint32_t parts = 1; parts < name.parts.size(); ++parts)
  {
    const uint32_t symbol = name.parts[parts - 1].symbol;
    written += (parts > 1 ? "::" : "") + std::string(symbol == UINT32_MAX ? "?" : symbols.name(symbol));
    qualifier.parts.count = parts;
    l = lookupQualified(qualifier, context, &params, 0);
    if (l.found == Found::No)
    {
      std::string hidden = symbol == UINT32_MAX ? std::string() : hiddenBy(symbol, d->file, context, in);
      return reportCheckerError(d->file, d->token,
                                "'" + written + "' is " + (hidden.empty() ? "not declared" : "private to " + hidden) + " (a member's definition names its class)");
    }
    in = l.scope;
  }
  const bool onlyDeclared = l.decl && l.decl->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(l.decl)->isDefinition;
  reportCheckerError(d->file, d->token,
                     "'" + written + "' is " + (onlyDeclared ? "only declared" : "no class, enum or namespace") + " (a member's definition names its class)");
}

auto GlobalScope::Impl::namespaceAround(const Scope* s) -> const Scope*
{
  while (s->parent && (s->kind != ScopeKind::Namespace || s->privateTo || s->audience))
    s = s->parent;
  return s;
}

auto GlobalScope::Impl::checkDefinedAround(Decl* d, const QualifiedName& name, const Scope* context, const Scope* of) -> void
{
  const Scope* written = namespaceAround(context);
  if (!written->owner)
    return; // (the global namespace is around every other)
  for (const Scope* s = namespaceAround(of); s; s = s->parent)
    if (s == written)
      return;
  // (until 2026-12-23 it was accepted silently: the isnan that Eigen defines for its arrays, which the converter had given
  // std's name, was an overload of std::isnan's, and Eigen had none)
  const std::string home = of->owner ? outer->writtenName(of->owner) : "the global namespace";
  reportCheckerError(d->file, d->token,
                     (of->owner ? home : "") + "::" + namePartText(name.last()) + " is defined in namespace " + outer->writtenName(written->owner) +
                       ", which is not around " + home + " (a definition outside its namespace or class stands in a namespace around it)");
}

auto GlobalScope::Impl::attachOutOfLine(std::vector<FunctionDecl*>& attached, std::vector<std::pair<FunctionDecl*, Scope*>>& ownerless) -> void
{
  for (auto& [f, context] : deferredFunctions)
  {
    std::optional<PlacedBy> place(std::in_place, *this);
    QualifiedName qualifier = f->name;
    qualifier.parts.count -= 1;
    LocalStack params(f);
    for (Decl* p : f->templateParams)
      params.push(static_cast<TemplateParamDecl*>(p)->name, p);
    Lookup l;
    if (qualifier.parts.empty())
      l.scope = &root; // (`void ::f() {...}`: namesTheGlobal)
    else
      l = lookupQualified(qualifier, context, &params, 0);
    if (qualifiedByTwo(l, f->name, context, params)) // (neither's member; until 2026-12-29 one's, silently)
    {
      ownerless.emplace_back(f, context);
      continue;
    }
    bool tied = false;
    if (!l.scope || l.scope->kind == ScopeKind::Class)
    {
      // `int Flag<true>::value() {...}`, `template<typename T> int Holder<T, true>::load(int)`: a member of the
      // specialisation, or of a class nested in it
      if (Scope* special = specializationScope(qualifier, l, context, &params, f, f->file, f->token, &tied))
        l.scope = specializationMembers[f] = special;
      // (until 2026-12-22 one for an instance that a partial specialization gives was the template's own member, which no such
      // instance has: `template<> int Box<int*>::size() {...}` never ran, silently)
      else if (Scope* partial = l.scope ? partialSpecializationMembers(f, f->name, l.scope) : nullptr)
        l.scope = specializationMembers[f] = partial;
      if (l.scope && l.scope->owner)
        f->ofMemberTemplate = specializesMemberTemplate(f, l.scope->owner);
      if (l.scope && (f->flags & DF_Specialization) && f->isTemplate && f->templateParams.empty() && !f->ofMemberTemplate && !isMemberSpecialization(f) &&
          l.scope->owner && !effectiveParams(l.scope->owner).empty())
      {
        // `template<> Vector<int> UpdateBuffer::generate()` with `using UpdateBuffer =
        // Buffer<Update>;`: that instance's member, as `Buffer<Update>::generate` writes it (not
        // a definition of the template's member, which every instance would run).
        TokenScope tokenScope(f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view());
        if (const Ty* written = specializedClassOf(f); written && TypeTable::ofInstance(written))
          f->attributes |= ATTR_MemberSpecialization;
      }
      if (tied)
        reportTiedSpecializations(f, f->name);
    }
    PlacedBy::in(place, l.scope);
    bool member = l.scope && (l.scope->kind == ScopeKind::Class || l.scope->kind == ScopeKind::Enum);
    if (l.scope && (member || l.scope->kind == ScopeKind::Namespace))
    {
      checkDefinedAround(f, f->name, context, l.scope);
      if (auto it = localTypesOfOutOfLine.find(f); it != localTypesOfOutOfLine.end())
        for (Scope* local : it->second)
          local->parent = l.scope; // a class declared in `void A::f() {...}` sees A's members
    }
    // A kpp enum's method defined outside the enum (`i32 Dir::code(i32 k) const {...}`) is its member as a class's is: its
    // declaration's `static` and the enum's `this` (owningClassOf). Until 2026-12-13 it was attached to nothing and
    // emitted as a free function, so a method's callers passed the value it was called on where its definition took its
    // first parameter (`d.code(3)` printed garbage for 21), silently, and whether a call declared it in every module
    // or one depended on which thread emitted first (kpp/enum_method_defined_after_the_enum_is_called_on_its_value).
    if (member)
    {
      f->flags &= ~DF_ExternC; // (in an `extern "C"` block too: C's linkage is no member's, Parser::membersHaveNoCLinkage)
      l.scope->outOfLineMembers.push_back(f);
      outOfLineScope[f] = l.scope; // (a compile server's later build may take it out again)
      noteOutOfLineParams(f, l.scope);
      attached.push_back(f);
    }
    else if (l.scope && l.scope->kind == ScopeKind::Namespace)
    {
      // `void StringUtil::f() {}` outside its namespace: the same as written inside it (its name
      // is found there, its body sees the namespace), as C++ has it.
      QualifiedName simple;
      simple.parts.data = f->name.parts.data + (f->name.parts.size() - 1);
      simple.parts.count = 1;
      f->name = simple;
      if (simple.last().hasTemplateArgs && context != l.scope)
        nameWrittenIn[f] = context;
      declaredIn(f, l.scope);
      indexDecl(f, l.scope);
    }
    else if (!l.scope)
      ownerless.emplace_back(f, context);
  }
  deferredFunctions.clear();
  localTypesOfOutOfLine.clear();
}

auto GlobalScope::Impl::declareElaborated(ParsedFile& file, ParsedFile::ElaboratedName& e) -> void
{
  e.declared = nullptr;
  uint32_t symbol = e.type->name.parts[0].symbol;
  if (symbol == UINT32_MAX)
    return;
  elaboratedSymbols.insert(symbol);
  // Looked up from where it is written (a class's scope, a namespace's, the file's), declared in the namespace around it.
  Scope* top = file.libraryNamespace && file.libraryNamespace->ownScope ? file.libraryNamespace->ownScope : &root;
  Scope* from = nullptr;
  NamespaceDecl* around = nullptr;
  for (Decl* d = e.where; d && !around; d = d->parent)
  {
    if (d->kind == NodeKind::FunctionDecl)
      return; // (in a function: its block's, which the walk declares)
    if (!from && d->ownScope && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl))
      from = d->ownScope;
    if (d->kind == NodeKind::NamespaceDecl)
    {
      around = static_cast<NamespaceDecl*>(d);
      if (!from) // (the file's view of it, as lexicalScopeOf has it)
        from = around->view ? around->view : d->ownScope;
    }
  }
  if (!from)
    from = file.privateScope ? file.privateScope : top;
  // (a class that the imported C headers name so is theirs, the global namespace's: a lookup from here finds it in C++)
  const bool imported = importedTags.count(symbol) != 0;
  if (imported)
    around = nullptr;
  Scope* target = around ? around->ownScope : imported ? &root : top;
  if (!target)
    return;
  // A class, an enumeration, a namespace or a template parameter of the name is what it names. An alias is none (convertType:
  // `using ThrowOnError = NamedBool<class ThrowOnError>;` in a class names the namespace's class), unless it is the
  // namespace's own, where C++ has the class and the alias clash.
  const Decl* in = declarationAt(file, e.where, e.type->token);
  const LocalStack code = in ? LocalStack(in) : LocalStack(&file);
  Lookup l = lookupTypeName(e.type, from, &code, 0, nullptr);
  bool alias = l.decl && (l.decl->kind == NodeKind::UsingAliasDecl || (l.decl->kind == NodeKind::VariableDecl && (l.decl->flags & DF_Typedef)));
  if (l.absent || l.ambiguousWith || (l.found != Found::No && (!alias || l.foundIn == target || aliasOfItsTag(l.decl, e.type))))
    return;
  if (const std::vector<Entry>* entries = target->find(symbol); entries && !entries->empty())
    return; // (a function or a variable of the name in that namespace: left to the walk, as before)
  // A type the program needed before this, while its names were still being declared, may have made the class for the name
  // already (getOrCreateTag): finding the class whose member `template <> i32 Registry<StationID>::count()` (attachOutOfLine)
  // or `template <> i32 Registry<SignID>::made = 5;` defines converts `using StationID = ID<u16, struct StationTag>;` and
  // keeps its type. That class is the one declared here, and only declared, as the others are (it was a complete empty
  // class of its own): until 2026-12-01 the alias named another class than `StationTag` and the alias under an instance's
  // arguments did, so OpenTTD's StationClassID, `PoolID<uint16_t, struct StationClassIDTag, UINT16_MAX, UINT16_MAX>`
  // (newgrf_station.cpp's `template <> void StationClass::InsertDefaults()`), "did not convert to" itself, and std::isSame
  // of the two was false.
  ClassDecl* c = madeTag(target, symbol);
  if (c)
  {
    c->isDefinition = false;
    c->ownScope = nullptr;
  }
  else
  {
    c = file.arena.make<ClassDecl>();
    c->kind = NodeKind::ClassDecl;
  }
  c->token = e.type->token;
  c->endToken = e.type->token + 1;
  c->file = &file;
  c->keyword = e.keyword;
  c->parent = around ? static_cast<Decl*>(around) : imported ? nullptr : file.libraryNamespace;
  c->name.parts = Span<NamePart>{e.type->name.parts.data, 1};
  indexDecl(c, target);
  adoptTag(target, symbol, c);
  e.declared = c;
}

auto GlobalScope::Impl::absentName(const Decl* d) -> uint32_t
{
  switch (d->kind)
  {
    case NodeKind::VariableDecl:
      return static_cast<const VariableDecl*>(d)->name.parts.size() == 1 ? static_cast<const VariableDecl*>(d)->name.parts[0].symbol : UINT32_MAX;
    case NodeKind::FunctionDecl:
    {
      auto* f = static_cast<const FunctionDecl*>(d);
      return f->name.parts.size() == 1 && !(f->flags & (DF_Constructor | DF_Destructor | DF_Conversion | DF_Friend)) ? functionSymbol(f->name) : UINT32_MAX;
    }
    case NodeKind::ClassDecl:
      return static_cast<const ClassDecl*>(d)->name.parts.size() == 1 ? static_cast<const ClassDecl*>(d)->name.parts[0].symbol : UINT32_MAX;
    case NodeKind::EnumDecl:
      return static_cast<const EnumDecl*>(d)->name.parts.size() == 1 ? static_cast<const EnumDecl*>(d)->name.parts[0].symbol : UINT32_MAX;
    case NodeKind::UsingAliasDecl: return static_cast<const UsingAliasDecl*>(d)->name;
    default: return UINT32_MAX;
  }
}

// `This` written in a class's own base clause (`class Widget : public Counter<This>`, CRTP; kovarex, 2026-11-09): the
// class itself, as `This` is in its body (design.md 23c). The base clause is looked up outside the class, where `This` is
// an outer class or nothing, so each such `This`, in a template argument, a decltype or an operand alike (a `This::x`'s
// too: the parser made its first part a type), is marked with the class here (NamedType::resolved), which
// lookupTypeName takes first.
static void markThisInBaseClause(Type* t, ClassDecl* c, uint32_t thisSymbol)
{
  forEachNode(t, [&](Node* n)
  {
    if (n->kind != NodeKind::NamedType)
      return;
    auto* named = static_cast<NamedType*>(n);
    if (named->name.parts.size() == 1 && !named->name.global && !named->name.typeQualifier && named->name.parts[0].symbol == thisSymbol &&
        !named->name.parts[0].hasTemplateArgs)
      named->resolved = c;
  });
}

auto GlobalScope::Impl::indexDecls(Span<Decl*> decls, Scope* scope) -> void
{
  for (Decl* d : decls)
    indexDecl(d, scope);
}

auto GlobalScope::Impl::indexDecl(Decl* d, Scope* scope) -> void
{
  switch (d->kind)
  {
    case NodeKind::NamespaceDecl:
    {
      auto* ns = static_cast<NamespaceDecl*>(d);
      Scope* target = scope;
      if (ns->name != UINT32_MAX)
      {
        // A scope's owner is what a declaration found there gets for its parent, whose lexical scope is its owner's own
        // (lexicalScopeOf): a definition written outside it (`i32 a::get() { ... }`, `template<> i32 a::id<i32>()`,
        // `struct a::Point`). A nested namespace definition (`namespace a::b {`) that makes a before b owns b; a is
        // owned by a namespace made for it, as `namespace a { namespace b {` would declare it. Until 2026-12-07 the
        // definition owned a too, whose lexical scope was then a::b: a::get's `value()` called a::b::value, silently, a
        // specialization found no template, and in a program of several files whichever file's definition came first
        // decided, from one run to the next (Blender's makesdna: `namespace blender::dna::array {` beside
        // `template<> int dna::sdna_struct_id_get<T>()` written in namespace blender). The one made for b in `namespace
        // a::b::c {` is in a, by whose name its members are told from another b's: until 2026-12-22 it was in what the
        // whole definition is in, so `struct a::b::Point` had the name of a class b::Point, and an instance of a template
        // made for the one was called for the other.
        for (size_t k = 0; k < ns->nested.parts.size(); ++k)
        {
          bool made = false;
          bool last = k + 1 == ns->nested.parts.size();
          target = target->getOrCreateNamespaceWith(ns->nested.parts[k].symbol, [&](Scope* scope) -> Decl*
          {
            made = true;
            if (last)
              return ns;
            NamespaceDecl* own = ns->file->arena.make<NamespaceDecl>();
            own->kind = NodeKind::NamespaceDecl;
            own->token = ns->token;
            own->endToken = ns->endToken;
            own->file = ns->file;
            own->parent = k == 0 ? ns->parent : scope->parent->owner;
            own->name = ns->nested.parts[k].symbol;
            own->nested.parts = Span<NamePart>{&ns->nested.parts[k], 1};
            own->ownScope = scope;
            own->view = namespaceViewMade(*ns->file, scope);
            return own;
          });
          if (made)
          {
            ++scopes;
            std::lock_guard lock(deferredMutex);
            namespaces.push_back(target);
          }
        }
      }
      // An anonymous namespace is flattened into the parent; a named inline one is a namespace of
      // its own whose names are the enclosing namespace's too (Scope::inlineScopes).
      if (ns->isInline && ns->name != UINT32_MAX && target != scope && target->parent)
      {
        std::lock_guard lock(target->parent->shards[0].mutex);
        std::vector<Scope*>& in = target->parent->inlineScopes;
        if (std::find(in.begin(), in.end(), target) == in.end())
          in.push_back(target);
      }
      ns->ownScope = target;
      if (ns->file)
        ns->view = namespaceViewMade(*ns->file, target);
      // A file's private names in a named namespace (design.md 15) are a scope of the file's own whose parent is the
      // namespace's: the file's view of the namespace, as its top-level private names are its view of the global scope.
      // A package's or a library's names there (design.md 15) are the scope of that audience's names in the namespace, made
      // as a file's.
      for (Decl* m : ns->decls)
        if (const Audience* a = target != scope ? audienceMade(m, target) : nullptr)
        {
          Scope* own = audienceScopeMade(a, target);
          linkInlineAudience(a, own);
          indexDecl(m, own);
        }
        else
          indexDecl(m, m->filePrivate && target != scope && ns->file ? namespacePrivateScopeMade(*ns->file, target) : target);
      break;
    }
    case NodeKind::ClassDecl:
    {
      auto* c = static_cast<ClassDecl*>(d);
      if (c->flags & DF_Friend)
        break; // `friend class Other;` names no nested class and no member
      if (c->name.parts.size() > 1)
      {
        // `struct A::B { ... }`: attach once A exists.
        if (c->isDefinition)
        {
          std::lock_guard lock(deferredMutex);
          deferredQualified.push_back({c, scope});
        }
        break;
      }
      Scope* own = nullptr;
      if (c->isDefinition)
      {
        own = new Scope(ScopeKind::Class, scope, c, 1);
        own->templateParams = c->templateParams;
        for (const ClassDecl::Base& b : c->bases)
        {
          own->baseTypes.push_back(b.type);
          if (!(c->file && c->file->isImported))
            markThisInBaseClause(b.type, c, symThisType);
        }
        c->ownScope = own;
        ++scopes;
        indexDecls(c->members, own);
        for (Decl* a : c->absentMembers) // (the scope is this thread's until the index is done)
          if (uint32_t symbol = absentName(a); symbol != UINT32_MAX)
            own->absent.emplace(symbol, a);
      }
      if (c->name.empty())
      {
        // Anonymous struct/union: its members belong to the enclosing scope.
        if (own)
          indexDecls(c->members, scope);
      }
      else
      {
        scope->add(c->name.parts[0].symbol, c, own);
        ++entries;
      }
      break;
    }
    case NodeKind::EnumDecl:
    {
      auto* e = static_cast<EnumDecl*>(d);
      if (e->name.parts.size() > 1)
      {
        if (e->isDefinition)
        {
          std::lock_guard lock(deferredMutex);
          deferredQualified.push_back({e, scope});
        }
        break;
      }
      Scope* own = nullptr;
      if (e->isDefinition)
      {
        own = new Scope(ScopeKind::Enum, scope, e, 1);
        e->ownScope = own;
        ++scopes;
        for (Decl* en : e->enumerators)
          if (en->kind == NodeKind::EnumeratorDecl)
          {
            uint32_t name = static_cast<EnumeratorDecl*>(en)->name;
            own->add(name, en, nullptr);
            ++entries;
            if (!e->isClass)
              scope->add(name, en, nullptr); // Unscoped enumerators leak into the enclosing scope.
          }
        indexDecls(e->members, own);
      }
      if (!e->name.empty())
      {
        scope->add(e->name.parts[0].symbol, e, own);
        ++entries;
      }
      break;
    }
    case NodeKind::FunctionDecl:
    {
      auto* f = static_cast<FunctionDecl*>(d);
      if (isHiddenFriend(f))
        noteFriendDefinition(f);
      // Out-of-line definitions (`void A::f()`) are not new names. Constructors/destructors
      // are reachable through the class name.
      if (!(f->flags & DF_Friend) && namesTheGlobal(f->name, scope))
      {
        // (until 2026-12-23 `void ::f() {...}` in a namespace declared the namespace's own f, silently)
        std::lock_guard lock(deferredMutex);
        deferredFunctions.push_back({f, scope});
      }
      else if (f->name.parts.size() == 1 && !(f->flags & (DF_Constructor | DF_Destructor | DF_Conversion)) &&
               !(f->flags & DF_Friend))
      {
        uint32_t symbol = functionSymbol(f->name);
        if (symbol != UINT32_MAX)
        {
          scope->add(symbol, f, nullptr);
          ++entries;
        }
        if (!f->objectArgs.empty() && !f->body)
        {
          std::lock_guard lock(deferredMutex);
          objectCandidates.push_back({f, scope}); // `Pair<int, Mode> five(a, m);`: decided by finishIndex
        }
      }
      else if (f->name.parts.size() > 1 && (f->body || (f->flags & (DF_Default | DF_Delete)) ||
                                            ((f->flags & DF_Specialization) && f->isTemplate && f->templateParams.empty() && f->objectArgs.empty())))
      {
        // An out-of-line definition, `Flow::~Flow() = default;` included, or an explicit specialization that is only declared,
        // in whose place the template's member never runs (`template<> i32 Box<i32>::size();`, defined nowhere: until
        // 2026-12-23 it was, silently): attached to its class by finishIndex.
        std::lock_guard lock(deferredMutex);
        deferredFunctions.push_back({f, scope});
      }
      else if (f->name.parts.size() > 1 && !f->objectArgs.empty() && f->templateParams.empty() && !(f->flags & (DF_Friend | DF_Specialization)))
      {
        std::lock_guard lock(deferredMutex);
        memberObjectCandidates.push_back({f, scope}); // `const Style Widget::style(base, Mode::Plain);`: decided by finishIndex
      }
      indexFunctionLocalTypes(f, scope);
      break;
    }
    case NodeKind::VariableDecl:
    {
      auto* v = static_cast<VariableDecl*>(d);
      if (namesTheGlobal(v->name, scope))
      {
        std::lock_guard lock(deferredMutex);
        deferredVariables.push_back({v, scope});
      }
      else if (v->name.parts.size() == 1)
      {
        uint32_t symbol = simpleName(v->name);
        if (symbol != UINT32_MAX)
        {
          scope->add(symbol, v, nullptr);
          ++entries;
        }
      }
      else if (v->name.parts.size() > 1)
      {
        // `const Style& Widget::defaultWidgetStyle = Widget::getStyleStatic();`: the definition
        // of a static data member, attached to its declaration by finishIndex.
        std::lock_guard lock(deferredMutex);
        deferredVariables.push_back({v, scope});
      }
      for (Expr* b : v->structuredBindings)
      {
        scope->add(simpleName(static_cast<NameExpr*>(b)->name), v, nullptr);
        ++entries;
      }
      break;
    }
    case NodeKind::DeductionGuideDecl:
    {
      // Not a name of its own: the class template it guides is found by finishIndex.
      std::lock_guard lock(deferredMutex);
      deferredGuides.push_back({static_cast<DeductionGuideDecl*>(d), scope});
      break;
    }
    case NodeKind::UsingAliasDecl:
    {
      auto* u = static_cast<UsingAliasDecl*>(d);
      scope->add(u->name, u, nullptr);
      ++entries;
      break;
    }
    case NodeKind::UsingNameDecl:
    {
      auto* u = static_cast<UsingNameDecl*>(d);
      if (u->isEnum)
      {
        {
          std::lock_guard lock(scope->shards[0].mutex);
          scope->usingEnums.push_back(u);
        }
        std::lock_guard lock(deferredMutex);
        scopesWithUsingEnums.push_back(scope); // resolved by finishIndex
      }
      else if (!u->name.empty() && u->name.last().special == 0 &&
               !inheritsConstructors(u, scope->owner && scope->owner->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(scope->owner) : nullptr))
      {
        // (`using Base::Base;` inherits Base's constructors and names no member: `Base::` inside
        // the class still reaches the base class.)
        scope->add(u->name.last().symbol, u, nullptr);
        ++entries;
      }
      else if (!u->name.empty() && u->name.last().special == 2)
      {
        // `using Base::operator();`, `using Ts::operator()...;`: the operator's entry, as a
        // member function of the class declares it (it was left out: `o(4)` then found both
        // bases' operator() and was ambiguous).
        if (uint32_t symbol = functionSymbol(u->name); symbol != UINT32_MAX)
        {
          scope->add(symbol, u, nullptr);
          ++entries;
        }
      }
      break;
    }
    case NodeKind::UsingDirectiveDecl:
    {
      std::lock_guard lock(scope->shards[0].mutex);
      scope->usingDirectives.push_back(static_cast<UsingDirectiveDecl*>(d));
      break;
    }
    default:
      break;
  }
}

auto GlobalScope::Impl::indexCopy(const InstanceCopier& copier, Node* copy, Scope* scope, const Subst* instance, FunctionDecl* f) -> void
{
  if (instance && !instance->empty())
    for (LambdaExpr* l : copier.outsideLambdas)
    {
      // (`struct Box { T a = T(7); };` in Holder<T>'s member default: Holder<i16>'s T. Once: a private copy of the initializer keeps
      // its closures, which other threads read, GlobalScope::privateInitializer.)
      auto* own = static_cast<FunctionDecl*>(l->ownFunction);
      if (own->attributes & ATTR_InstanceCopy)
        continue;
      own->attributes |= ATTR_InstanceCopy;
      // (in the names of what its body declares, as an instance's of a function template: until 2026-12-25 the `struct Local { T c[2]; };` of
      // `static inline i32 size = [] { ... }();` had one name in Box<i8> and Box<i64>, and std::Vector<Local> was one class for both)
      own->instanceMark = instanceMarkOf(*instance);
      recordInstanceSubst(own, *instance);
    }
  if (!copier.declaresTypes)
    return;
  if (!f && !copier.keepClosures)
    ownLambdaFunctions(copy);
  indexLocalTypes(copy, scope, f);
}

auto GlobalScope::Impl::noteSignatureLambdas(Node* written, Node* copy) -> void
{
  // (the outermost ones, in the order in which both have them)
  auto lambdasOf = [](Node* n)
  {
    std::vector<LambdaExpr*> found;
    forEachNodeExcept(n, [&](Node* part)
    {
      if (part->kind == NodeKind::LambdaExpr)
        found.push_back(static_cast<LambdaExpr*>(part));
    }, [](Node* part) { return part->kind == NodeKind::LambdaExpr; });
    return found;
  };
  const std::vector<LambdaExpr*> from = lambdasOf(written), to = lambdasOf(copy);
  std::lock_guard lock(signatureLambdasMutex);
  for (size_t i = 0; i < from.size() && i < to.size(); ++i)
    signatureLambdas.push_back({to[i], from[i]->closure});
}

void GlobalScope::forEachSignatureLambda(const ParsedFile& file, const std::function<bool(LambdaExpr* copy, const Decl* written)>& stays)
{
  std::lock_guard lock(impl->signatureLambdasMutex);
  std::erase_if(impl->signatureLambdas, [&](const Impl::SignatureLambda& l)
  {
    return l.copy->closure && l.copy->closure->file == &file && !stays(l.copy, l.written);
  });
}

auto GlobalScope::Impl::ownLambdaFunctions(Node* copy, Decl* in) -> void
{
  // Until 2026-12-28 what they declare was the function's around, whose body has the lambda that the copy is made of: a name in
  // the copy found that one's class, another type, so that `requires { [] { struct Row {}; Row row = Row(); }(); }` never held.
  auto own = [&](Node* n)
  {
    if (n->kind != NodeKind::LambdaExpr)
      return;
    auto* l = static_cast<LambdaExpr*>(n);
    for (const LambdaCapture& capture : l->captures)
      ownLambdaFunctions(capture.init, in);
    Decl* const writer = l->closure ? l->closure->parent : nullptr;
    Decl* const around = l->instanceFunction ? l->instanceFunction : writer;
    if (l->ownFunction || !around || around->kind != NodeKind::FunctionDecl)
      return;
    auto* f = instanceArena().make<FunctionDecl>();
    f->kind = NodeKind::FunctionDecl;
    f->token = l->token;
    f->file = l->closure->file;
    f->parent = in ? in : around;
    f->elementMark = l->closure->elementMark;
    f->name = static_cast<ClassDecl*>(l->closure)->name;
    f->templateParams = l->templateParams;
    f->lambda = l;
    f->params = l->params;
    f->body = l->body;
    f->lambdaInstance = true;
    auto take = [&](Node* part)
    {
      forEachNode(part, [&](Node* inner)
      {
        if (inner->kind == NodeKind::LambdaExpr)
        {
          auto* nested = static_cast<LambdaExpr*>(inner);
          if (!nested->ownFunction && nested->closure && nested->closure->parent == writer)
            nested->instanceFunction = f;
        }
        else if (inner->kind > NodeKind::PackType && inner->kind <= NodeKind::ImportDecl)
          if (auto* d = static_cast<Decl*>(inner); d->parent == around && !(d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isClosure))
            d->parent = f;
      });
    };
    for (Decl* p : l->params)
      take(p);
    take(l->requiresClause);
    take(l->returnType);
    take(l->body);
    l->instanceFunction = f;
    for (Decl* p : l->params) // (a default argument's lambda is not in the body)
      ownLambdaFunctions(p, f);
  };
  forEachNodeExcept(copy, own, [](Node* n) { return n->kind == NodeKind::LambdaExpr; });
}

auto GlobalScope::Impl::takeElementCopy(LambdaExpr* l, int64_t mark, const Subst& element, Scope* scope, PatternPlace place) -> LambdaExpr*
{
  Arena& arena = instanceArena();
  if (!l->elementCopies)
  {
    // (a generic lambda's call operator is typed for a call, and emitted, when the pattern may have been walked for another element,
    // whose types its nodes and its captures' variables have then: until 2026-12-25 `([value = values](auto by) { return
    // i32(sizeof(value)); }(1) + ...)` measured the last of the pack's elements for each)
    // (nor is a constant that a lambda in it reads by its name in the program one for all elements: until 2026-12-25 `([] { constexpr
    // Point at{sizeOf(Ts()), 1}; return [] { return at.x; }(); }() + ...)` read the first element's for each)
    bool own = !l->templateParams.empty(), variables = false, lambdas = false;
    auto look = [&](Node* n)
    {
      own = own || n->kind == NodeKind::EnumDecl || (n->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(n)->isClosure) ||
            (n->kind == NodeKind::LambdaExpr && !static_cast<LambdaExpr*>(n)->templateParams.empty());
      variables = variables || n->kind == NodeKind::VariableDecl;
      lambdas = lambdas || n->kind == NodeKind::LambdaExpr;
    };
    for (Decl* p : l->params)
      forEachNode(p, look);
    forEachNode(l->requiresClause, look);
    forEachNode(l->returnType, look);
    for (const LambdaCapture& cap : l->captures)
      forEachNode(cap.init, look);
    forEachNode(l->body, look);
    if (!own && !(variables && lambdas))
      return nullptr;
    auto* written = arena.make<LambdaExpr>(*l);
    l->elementCopies = arena.make<LambdaExpr::ElementCopy>();
    l->elementCopies->lambda = written;
  }
  LambdaExpr::ElementCopy* copy = l->elementCopies;
  while (copy->mark != mark && copy->next)
    copy = copy->next;
  if (copy->mark != mark)
  {
    const LambdaExpr* written = l->elementCopies->lambda;
    InstanceCopier copier(arena);
    auto* made = arena.make<LambdaExpr::ElementCopy>();
    made->mark = mark;
    made->lambda = copier.elementLambda(written);
    const uint32_t inNames = uint32_t(mark) ^ uint32_t(uint64_t(mark) >> 32);
    for (PatternLambda& around : place.lambdas)
      if (around.lambda == l)
        around.lambda = made->lambda; // (l takes another copy's code at the next element)
    indexLambdaCopy(made->lambda, written, copier, scope, element, place, inNames ? inNames : 1);
    copy->next.store(made, std::memory_order_release);
    copy = made;
  }
  l->takeCode(*copy->lambda);
  return copy->lambda;
}

auto GlobalScope::Impl::indexLambdaCopy(LambdaExpr* l, const LambdaExpr* copied, const InstanceCopier& copier, Scope* scope, const Subst& instance,
                                        const PatternPlace& place, uint32_t mark) -> void
{
  if ((!copier.declaresTypes && !(copier.declaresConstants && copier.holdsLambda) && !mark) || !copied->closure)
    return;
  // What the lambda's declarations belong to, and what is written in it as its closures have it: these stay that function's, which
  // code generation reads as the one whose code writes them.
  Decl* const around = copied->instanceFunction ? copied->instanceFunction : copied->ownFunction ? copied->ownFunction : copied->closure->parent;
  Decl* const writer = copied->ownFunction ? copied->ownFunction : copied->closure->parent;
  // (it stands for the lambda copied: one written outside any function, or an instance that a private copy is made of. Told by the closure:
  // a copy of a global's initializer that a walk in another file types for itself has the lambda's closure and function, and a body of its
  // own. Until 2026-12-30 that one's function counted as a function around it, so that what an instance's code declares was
  // `__lambda_1::Local` or `__lambda_1::__lambda_1::Local` as either walk came first: spec
  // kpp/server_class_in_a_generic_lambda_has_one_name_whichever_walk_types_it)
  FunctionDecl* replaced = around && around->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(around) : nullptr;
  if (replaced && !(replaced->lambda && replaced->lambda->closure == copied->closure))
    replaced = nullptr;
  auto* own = instanceArena().make<FunctionDecl>();
  own->kind = NodeKind::FunctionDecl;
  own->token = l->token;
  own->file = copied->closure->file;
  own->parent = replaced ? replaced->parent : around;
  own->elementMark = copied->closure->elementMark;
  own->attributes = ATTR_InstanceCopy;
  own->name = static_cast<ClassDecl*>(copied->closure)->name;
  own->templateParams = l->templateParams;
  if (replaced && replaced->lambdaInstance)
    own->templateParams = replaced->templateParams;
  else if (replaced && !replaced->templateParams.empty())
  {
    // (one in a class's base clause or in a template's header: the parameters that it sees there, then its own `auto` ones)
    const uint32_t count = replaced->templateParams.count + l->templateParams.count;
    auto** params = static_cast<Decl**>(instanceArena().allocate(sizeof(Decl*) * count, alignof(Decl*)));
    std::copy(l->templateParams.begin(), l->templateParams.end(), std::copy(replaced->templateParams.begin(), replaced->templateParams.end(), params));
    own->templateParams = Span<Decl*>{params, count};
  }
  own->lambda = l;
  own->params = l->params;
  own->body = l->body;
  own->instanceMark = mark ? mark : replaced && l->templateParams.empty() ? replaced->instanceMark : instanceMarkOf(instance);
  own->lambdaInstance = true;
  recordInstanceSubst(own, instance, place);
  // (not the variables of its captures, which are initialized where the lambda is)
  auto captured = [&](const Decl* d) { return std::any_of(l->captures.begin(), l->captures.end(), [&](const LambdaCapture& c) { return c.decl == d; }); };
  copier.forEachCopied([&](Decl* d)
  {
    if (d->parent == around && !(d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isClosure) && !captured(d))
      d->parent = own;
  });
  auto written = [&](Node* n)
  {
    auto* nested = n->kind == NodeKind::LambdaExpr ? static_cast<LambdaExpr*>(n) : nullptr;
    if (nested && !nested->ownFunction && nested->closure && nested->closure->parent == writer)
      nested->instanceFunction = own;
  };
  for (Decl* p : l->params)
    forEachNode(p, written);
  forEachNode(l->requiresClause, written);
  forEachNode(l->returnType, written);
  forEachNode(l->body, written);
  l->instanceFunction = own;
  indexCopy(copier, l, scope, &instance, own);
}

// What f's constructor initializers hold, each part given to look: their arguments, and the template arguments of the bases they
// name.
template<typename Look>
static void forEachInitializerPart(const FunctionDecl* f, const Look& look)
{
  for (const FunctionDecl::CtorInit& init : f->ctorInits)
  {
    for (const NamePart& part : init.member.parts)
      for (Node* a : part.templateArgs)
        look(a);
    for (Expr* a : init.args)
      look(a);
  }
}

auto GlobalScope::Impl::indexFunctionLocalTypes(FunctionDecl* f, Scope* scope) -> void
{
  if (!f->declaresTypes)
    return;
  std::vector<Scope*> made;
  indexLocalTypes(f->body, scope, f, &made);
  // (a constructor initializer's lambda is the constructor's, as one in its body is: parser.cpp's ctorInits)
  forEachInitializerPart(f, [&](Node* part) { indexLocalTypes(part, scope, f, &made); });
  for (Decl* p : f->params)
    if (p->kind == NodeKind::ParamDecl)
      indexLocalTypes(static_cast<ParamDecl*>(p)->defaultValue, scope, f, &made);
  // (a copy's templates have their parameters told with those they are copied from)
  auto holdsTemplates = [](const Scope* s)
  {
    auto isTemplate = [](const Decl* m) { return !m->templateParams.empty() || m->kind == NodeKind::ClassDecl; };
    const Decl* c = s->owner;
    return c->kind == NodeKind::ClassDecl && std::any_of(static_cast<const ClassDecl*>(c)->members.begin(), static_cast<const ClassDecl*>(c)->members.end(), isTemplate);
  };
  std::erase_if(made, [&](const Scope* s) { return !holdsTemplates(s); });
  if (made.empty())
    return;
  std::lock_guard lock(deferredMutex);
  localTemplateScopes.insert(localTemplateScopes.end(), made.begin(), made.end());
}

auto GlobalScope::Impl::localUsingTarget(UsingNameDecl* u, Scope* scope, const LocalStack* locals) -> Decl*
{
  Lookup l = lookupQualified(u->name, scope, locals, 0);
  // (functions that the namespace's own using-declaration names are functions too, and others may stand beside it,
  // `namespace relay { using one::pick; int pick(char); }`: until 2026-12-22 `using relay::pick;` in a block brought in
  // one's alone, and `pick('c')` called one's pick(int) without a word)
  const Decl* named = throughUsing(l.decl, 0);
  return named && named->kind != NodeKind::FunctionDecl ? l.decl : nullptr;
}

auto GlobalScope::Impl::usingEnumerator(Decl* d, int depth) -> Decl*
{
  if (!d || d->kind != NodeKind::UsingNameDecl)
    return nullptr;
  auto* u = static_cast<UsingNameDecl*>(d);
  if (u->isEnum || (u->name.parts.size() < 2 && !u->name.global)) // (`using ::Busy;`: an unscoped enumeration's of the global namespace)
    return nullptr;
  // The lookup of the target may find this using-declaration again: `using BaseType::TFutureBase;` (Unreal
  // Engine's Future.h, a base's constructors by the base's name) declares TFutureBase in the class whose
  // BaseType the lookup reads, and each round looked the target up anew down to the depth limit, about
  // 20 rounds a lookup and 437 million in all, 92% of the resolve converting Core (43 s). Its target being
  // looked up, it names no enumerator to the lookups within that one.
  static thread_local std::vector<const UsingNameDecl*> targetsLookedUp;
  if (std::find(targetsLookedUp.begin(), targetsLookedUp.end(), u) != targetsLookedUp.end())
    return ++lookupCuts, nullptr;
  targetsLookedUp.push_back(u);
  Lookup l = namedByUsing(u, depth + 1);
  targetsLookedUp.pop_back();
  return l.decl && l.decl->kind == NodeKind::EnumeratorDecl ? l.decl : nullptr;
}

auto GlobalScope::Impl::collectLambdaBodyAliases(Decl* context, uint32_t at, LocalStack& out) -> void
{
  if (!context || context->kind != NodeKind::ClassDecl || !static_cast<ClassDecl*>(context)->isClosure)
    return;
  LambdaExpr* l = static_cast<ClassDecl*>(context)->lambda;
  if (l && l->body && l->body->token < at)
  {
    pushLambdaNames(l, out, false);
    collectVisibleLocalAliases(l->body, at, out);
  }
}

auto GlobalScope::Impl::pushLambdaNames(LambdaExpr* l, LocalStack& out, bool variables) -> void
{
  for (Decl* p : l->templateParams)
    out.push(static_cast<TemplateParamDecl*>(p)->name, p);
  for (const LambdaCapture& capture : l->captures)
    if (capture.decl && (variables || out.find(capture.symbol)))
      out.push(capture.symbol, capture.decl);
  for (Decl* p : l->params)
    pushNamesOf(p, out, variables);
}

auto GlobalScope::Impl::pushLambdaHead(const LambdaExpr* l, uint32_t at, LocalStack& out) -> void
{
  // Until 2026-12-28 without the template parameters: `X y = x;` in `i32 made = []<typename X>(X x) { ... }(i64(1));` outside a
  // function was of the program's X, where there was one, and `i8 cells[N];` had the length of its constant N, silently.
  for (Decl* p : l->templateParams)
    if (p->token < at)
      out.push(static_cast<TemplateParamDecl*>(p)->name, p);
  for (const LambdaCapture& capture : l->captures)
    pushNamesOf(capture.decl, out, true);
}

auto GlobalScope::Impl::lambdaAround(Node* root, uint32_t at) -> LambdaExpr*
{
  if (!root)
    return nullptr;
  LambdaExpr* found = nullptr;
  auto look = [&](Node* n)
  {
    if (found || n->kind != NodeKind::LambdaExpr)
      return;
    auto* l = static_cast<LambdaExpr*>(n);
    if (!l->ownFunction && l->body && l->body->kind == NodeKind::BlockStmt && l->body->token <= at && at <= static_cast<BlockStmt*>(l->body)->endToken)
      found = l;
  };
  // (a block in it: the body of a lambda that `at` is not in, or of a member function)
  forEachNodeExcept(root, look, [&](Node* n) { return found || n->kind == NodeKind::BlockStmt; });
  return found;
}

auto GlobalScope::Impl::initializerLambda(const FunctionDecl* f, uint32_t at) -> LambdaExpr*
{
  if (!f || f->ctorInits.empty() || (f->body && f->body->token <= at))
    return nullptr;
  if (const Decl* last = f->params.empty() ? nullptr : f->params[f->params.size() - 1]; last && at <= last->token)
    return nullptr; // (the initializers stand between the parameters and the body)
  LambdaExpr* found = nullptr;
  forEachInitializerPart(f, [&](Node* part) { found = found ? found : lambdaAround(part, at); });
  return found;
}

auto GlobalScope::Impl::collectInitializerLambdaAliases(FunctionDecl* f, uint32_t at, LocalStack& out, uint32_t element, bool variables) -> bool
{
  LambdaExpr* l = initializerLambda(f, at);
  if (!l)
    return false;
  pushLambdaNames(l, out, variables);
  collectVisibleLocalAliases(l->body, at, out, 0, element, variables);
  return true;
}

auto GlobalScope::Impl::pushLocalUsingEnum(UsingNameDecl* u, Scope* scope, LocalStack& locals) -> void
{
  if (!u || u->name.empty())
    return;
  Lookup l = lookupQualified(u->name, scope, &locals, 0);
  Decl* e = l.scope && l.scope->owner && l.scope->owner->kind == NodeKind::EnumDecl ? l.scope->owner : l.decl;
  if (!e || e->kind != NodeKind::EnumDecl)
    return;
  for (Decl* en : enumeratorsRead(static_cast<EnumDecl*>(e))) // (what its names find is no lookup that records them)
    if (en->kind == NodeKind::EnumeratorDecl)
      locals.push(static_cast<EnumeratorDecl*>(en)->name, en, u->token);
}

auto GlobalScope::Impl::elementMarkAround(const Decl* d) -> uint32_t
{
  for (; d; d = d->parent)
    if (d->elementMark)
      return d->elementMark;
  return 0;
}

auto GlobalScope::Impl::elementMarkOf(uint32_t around, size_t index) -> uint32_t
{
  const uint32_t mark = (((around ^ 2166136261u) * 16777619u) ^ uint32_t(index + 1)) * 16777619u;
  return mark ? mark : 1;
}

auto GlobalScope::Impl::elementBodyOf(const ForConstexprStmt* f, uint32_t element) -> Stmt*
{
  const Span<Stmt*> bodies = elementBodiesOf(f);
  for (size_t i = 0; i < bodies.size(); ++i)
    if (elementMarkOf(f->elementMark, i) == element)
      return bodies[i];
  const Span<ForConstexprStmt*> inner = bodies.empty() ? Span<ForConstexprStmt*>{} : f->innerLoops;
  for (size_t i = 0; i < inner.size(); ++i)
    if (elementBodyOf(inner[i], element))
      return bodies[i / (inner.size() / bodies.size())];
  return nullptr;
}

// each(symbol, named) for the names of a parameter, a template parameter or a variable (of structured bindings all of theirs).
// named: d, but for the names of a tuple-like binding its hidden variables, as the walk has them (Walker::declareLocal).
template<typename Each> static auto forEachNameOf(Decl* d, const Each& each) -> void
{
  if (!d)
    return;
  if (d->kind == NodeKind::ParamDecl)
    each(static_cast<ParamDecl*>(d)->name, d);
  else if (d->kind == NodeKind::TemplateParamDecl)
    each(static_cast<TemplateParamDecl*>(d)->name, d);
  else if (d->kind == NodeKind::VariableDecl)
  {
    auto* v = static_cast<VariableDecl*>(d);
    if (!v->name.empty())
      each(v->name.last().symbol, d);
    for (Expr* b : v->structuredBindings)
    {
      Decl* hidden = static_cast<NameExpr*>(b)->resolved;
      const bool tuple = hidden && hidden->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(hidden)->tupleBinding;
      each(static_cast<NameExpr*>(b)->name.parts[0].symbol, tuple ? hidden : d);
    }
  }
}

auto GlobalScope::Impl::pushNamesOf(Decl* d, LocalStack& out, bool variables) -> void
{
  forEachNameOf(d, [&](uint32_t symbol, Decl* named)
  {
    if (!variables && !out.find(symbol))
      return;
    out.push(symbol, named);
    if (named != d) // (a tuple-like binding's)
      out.items.back().type = named->cachedType.load(std::memory_order_acquire);
  });
}

auto GlobalScope::Impl::hidesAName(Decl* d, const LocalStack& around) -> bool
{
  bool hides = false;
  forEachNameOf(d, [&](uint32_t symbol, Decl*) { hides = hides || around.find(symbol); });
  return hides;
}

auto GlobalScope::Impl::pushVisibleLocalAlias(Decl* d, LocalStack& out) -> void
{
  if (d->kind == NodeKind::UsingAliasDecl)
    out.push(static_cast<UsingAliasDecl*>(d)->name, d);
  else if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef) && !static_cast<VariableDecl*>(d)->name.empty())
    out.push(static_cast<VariableDecl*>(d)->name.last().symbol, d);
  else if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->name.parts.size() == 1)
    out.push(static_cast<ClassDecl*>(d)->name.parts[0].symbol, d); // `struct Point { float x, y; };` then `sizeof(Point)`
  else if (d->kind == NodeKind::EnumDecl)
  {
    auto* e = static_cast<EnumDecl*>(d);
    if (e->name.parts.size() == 1)
      out.push(e->name.parts[0].symbol, d);
    for (Decl* en : e->isClass ? Span<Decl*>{} : e->enumerators) // `enum { Count = 4 };`
      if (en->kind == NodeKind::EnumeratorDecl)
        out.push(static_cast<EnumeratorDecl*>(en)->name, en);
  }
  else if (d->kind == NodeKind::UsingNameDecl && static_cast<UsingNameDecl*>(d)->isEnum)
    pushLocalUsingEnum(static_cast<UsingNameDecl*>(d), lexicalScopeOf(d), out); // `using enum Desc::Type;`
  else if (d->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(d)->isEnum && !static_cast<UsingNameDecl*>(d)->name.empty())
  {
    auto* u = static_cast<UsingNameDecl*>(d);
    if (Decl* target = localUsingTarget(u, lexicalScopeOf(d), &out))
      out.push(u->name.last().symbol, target, d->token); // `using Graphics::Architecture;`
    else
      out.push(functionSymbol(u->name), d, d->token); // functions, as the walk has them (Walker::declareLocal)
  }
  else if (d->kind == NodeKind::UsingDirectiveDecl)
  {
    if (Scope* named = namespaceNamed(static_cast<UsingDirectiveDecl*>(d)->name, lexicalScopeOf(d), &out, 0); named && named->owner)
      out.push(LocalStack::usingDirective, named->owner, d->token); // `using namespace Verse;`, as the walk has it
  }
}

auto GlobalScope::Impl::collectVisibleLocalAliases(Stmt* s, uint32_t at, LocalStack& out, int depth, uint32_t element, bool variables) -> void
{
  if (!s || s->token > at || depth > 64)
    return;
  const size_t block = out.mark();
  auto declared = [&](Stmt* st)
  {
    if (st && st->kind == NodeKind::DeclStmt)
      for (Decl* d : static_cast<DeclStmt*>(st)->decls)
        if (d->endToken && d->endToken <= at)
        {
          const size_t before = out.mark();
          if (d->kind != NodeKind::VariableDecl || (d->flags & DF_Typedef))
            pushVisibleLocalAlias(d, out);
          else
            pushNamesOf(d, out, variables);
          if (!LocalStack::exists(d))
            out.keepWhatExists(block, before); // (as the walk has them: Walker::walkLocalDecl)
        }
  };
  // (`if (i32 Count = ...)`: a declaration as the condition)
  auto condition = [&](Node* c)
  {
    if (c && c->kind == NodeKind::DeclStmt)
      for (Decl* d : static_cast<DeclStmt*>(c)->decls)
        pushNamesOf(d, out, variables);
  };
  // Of statements in source order, the one `at` is in: the last that starts at or before it.
  auto enclosing = [&](std::initializer_list<Stmt*> candidates)
  {
    Stmt* found = nullptr;
    for (Stmt* c : candidates)
      if (c && c->token <= at)
        found = c;
    return found;
  };
  auto inner = [&](Stmt* st) { collectVisibleLocalAliases(st, at, out, depth + 1, element, variables); };
  // The body of a lambda in what the statement holds itself (a declaration, a condition, a returned value, a case's) that `at` is
  // in: what it declares before `at` is seen there too, after what is declared around the lambda, as a function's body
  // declares it (its classes indexed with the body: indexLocalTypes). Until 2026-12-01 none was, so `Box box;` in a
  // lambda whose body declares `struct Box` was of the program's Box, which the lookup found instead, silently: its
  // layout, its members and their default initializers (a lambda's aliases had the walk's own, convertType). After the lambda's
  // own template parameters: until 2026-12-23 none were seen, and in `[]<typename T>() { using C = Traits<T>; using Made =
  // C::Made; Made x; }` x had the general Traits's Made for every T, silently (Cycles' AttributeConverter).
  auto inLambda = [&](std::initializer_list<Node*> held)
  {
    for (Node* n : held)
      if (LambdaExpr* l = lambdaAround(n, at))
      {
        pushLambdaNames(l, out, variables);
        inner(l->body);
        return true;
      }
    return false;
  };
  switch (s->kind)
  {
    case NodeKind::BlockStmt:
    {
      Span<Stmt*> stmts = static_cast<BlockStmt*>(s)->stmts;
      for (size_t i = 0; i < stmts.size(); ++i)
      {
        if (!stmts[i] || stmts[i]->token > at)
          break;
        declared(stmts[i]);
        if (i + 1 == stmts.size() || !stmts[i + 1] || stmts[i + 1]->token > at)
          inner(stmts[i]);
      }
      break;
    }
    case NodeKind::IfStmt:
    {
      auto* i = static_cast<IfStmt*>(s);
      declared(i->init);
      if (Stmt* branch = enclosing({i->then, i->else_}))
      {
        condition(i->cond); // (in scope in both)
        inner(branch);
      }
      else
        inLambda({i->init, i->cond});
      break;
    }
    case NodeKind::ForStmt:
    {
      auto* f = static_cast<ForStmt*>(s);
      declared(f->init);
      if (f->body && f->body->token <= at)
      {
        condition(f->cond);
        inner(f->body);
      }
      else
        inLambda({f->init, f->cond, f->step});
      break;
    }
    case NodeKind::RangeForStmt:
    {
      auto* f = static_cast<RangeForStmt*>(s);
      if (f->body && f->body->token <= at)
      {
        pushNamesOf(f->var, out, variables);
        inner(f->body);
      }
      else
        inLambda({f->var, f->range});
      break;
    }
    case NodeKind::ForConstexprStmt:
    {
      // In one element's copy of the body: that copy, whose classes the name sees, or the one that holds the nested loop whose
      // element's copy it is in. (Not in one, the bodies are not looked at, which the loop's own walk may be making.)
      auto* f = static_cast<ForConstexprStmt*>(s);
      Stmt* body = f->body;
      if (!body || at < body->token)
      {
        inLambda({f->list});
        break;
      }
      if (Stmt* own = element ? elementBodyOf(f, element) : nullptr)
        body = own;
      pushNamesOf(f->var, out, true); // (always: it is a type or a constant, which hides the program's too)
      inner(body);
      break;
    }
    case NodeKind::WhileStmt:
      if (Stmt* body = static_cast<WhileStmt*>(s)->body; body && body->token <= at)
      {
        condition(static_cast<WhileStmt*>(s)->cond);
        inner(body);
      }
      else
        inLambda({static_cast<WhileStmt*>(s)->cond});
      break;
    case NodeKind::DoStmt:
      if (!inLambda({static_cast<DoStmt*>(s)->cond})) // (the condition after the body; a call's token is its `(`)
        inner(static_cast<DoStmt*>(s)->body);
      break;
    case NodeKind::SwitchStmt:
    {
      auto* w = static_cast<SwitchStmt*>(s);
      declared(w->init);
      if (w->body && w->body->token <= at)
        condition(w->cond);
      if (w->body && w->body->token <= at && w->body->kind == NodeKind::BlockStmt && noImplicitFallthroughOn() && !w->cRules)
      {
        // kpp's switch, whose groups are scopes of their own (design.md "No implicit fallthrough" 4), as the walk has them
        // (walkSwitchBody): what the body declares before its first label, then the group `at` is in. Until 2026-12-14 every
        // declaration before `at`, an earlier group's too: `return Level;` in `case 2:` after `case 1: using enum Unused;
        // fallthrough;` was Unused::Level's 50 to code generation where the walk had the global Level's 7, silently.
        Span<Stmt*> stmts = static_cast<BlockStmt*>(w->body)->stmts;
        size_t reached = 0; // the statements that start at or before `at`
        while (reached < stmts.size() && stmts[reached] && stmts[reached]->token <= at)
          ++reached;
        auto label = [&](size_t i) { return stmts[i]->kind == NodeKind::CaseStmt || stmts[i]->kind == NodeKind::DefaultStmt; };
        size_t group = reached; // the label of the group `at` is in (reached: `at` is in the head)
        for (size_t i = reached; i-- > 0 && group == reached;)
          if (label(i))
            group = i;
        bool head = true;
        for (size_t i = 0; i < reached; ++i)
        {
          head = head && !label(i);
          if (head || i >= group)
            declared(stmts[i]);
        }
        if (reached)
          inner(stmts[reached - 1]);
      }
      else if (w->body && w->body->token <= at)
        inner(w->body);
      else
        inLambda({w->init, w->cond});
      break;
    }
    case NodeKind::CaseStmt:
    {
      auto* c = static_cast<CaseStmt*>(s);
      if (!inLambda({c->value, c->rangeEnd}))
        for (Expr* v : c->moreValues)
          if (inLambda({v}))
            break;
      break;
    }
    case NodeKind::TryStmt:
    {
      auto* t = static_cast<TryStmt*>(s);
      Stmt* found = t->body && t->body->token <= at ? t->body : nullptr;
      Decl* caught = nullptr;
      for (const TryStmt::Handler& h : t->handlers)
        if (h.body && h.body->token <= at)
        {
          found = h.body;
          caught = h.param;
        }
      pushNamesOf(caught, out, variables);
      inner(found);
      break;
    }
    case NodeKind::DeclStmt:
    {
      // (a declaration's own token, where the type of a local variable is asked for, stands in no lambda that its statement holds)
      const Span<Decl*>& decls = static_cast<DeclStmt*>(s)->decls;
      if (std::any_of(decls.begin(), decls.end(), [&](const Decl* d) { return d && d->token == at; }))
        break;
      for (Decl* d : decls)
        if (inLambda({d}))
          break;
      break;
    }
    case NodeKind::ExprStmt: inLambda({static_cast<ExprStmt*>(s)->expr}); break;
    case NodeKind::ReturnStmt: inLambda({static_cast<ReturnStmt*>(s)->value}); break;
    case NodeKind::AssertStmt: inLambda({static_cast<AssertStmt*>(s)->cond}); break;
    case NodeKind::AsmStmt: inLambda({s}); break; // (its operands' expressions)
    default:
      break;
  }
}

auto GlobalScope::Impl::pushEnclosingLocals(const Decl* d, LocalStack& out, bool inside, const LambdaExpr* of) -> void
{
  if (!d)
    return;
  // (a lambda in the copy of a generic lambda for one instance: what that copy declares, not the lambda it is a copy of)
  const LambdaExpr* closureOf = of ? of : d->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(d)->lambda : nullptr;
  std::vector<Decl*> chain; // the declarations around d, the innermost first
  for (Decl* p = closureOf && closureOf->instanceFunction ? closureOf->instanceFunction : d->parent; p && p->kind != NodeKind::NamespaceDecl; p = p->parent)
    chain.push_back(p);
  uint32_t element = elementMarkAround(d);
  // The parameters of a template that a class of a body declares hide what that body declares: until 2026-12-24 `using T = i64;
  // struct Local { template<typename T> i32 size() const { return i32(sizeof(T)); } };` had 8 for every T, silently.
  auto parameters = [&](const Decl* c)
  {
    for (Decl* p : c->templateParams)
      out.push(static_cast<TemplateParamDecl*>(p)->name, p);
  };
  bool inBody = false;
  for (size_t i = chain.size(); i-- > 0;)
  {
    // (a lambda's body declares for the function it is written in, LambdaExpr::ownFunction)
    if (chain[i]->kind != NodeKind::FunctionDecl)
      continue;
    parameters(chain[i]);
    auto* f = static_cast<FunctionDecl*>(chain[i]);
    const Decl* nested = i > 0 ? chain[i - 1] : d; // the declaration in f's body that holds d
    Stmt* body = f->body;
    LambdaExpr* inInitializer = !body || body->token > nested->token ? initializerLambda(f, nested->token) : nullptr;
    if (!body || body->token > nested->token)
      body = inInitializer ? inInitializer->body : nullptr;
    if (!body || (f->endToken && nested->token >= f->endToken))
      continue; // (a lambda's in a default argument)
    inBody = true;
    if (f->lambda)
      pushLambdaHead(f->lambda, nested->token, out);
    for (Decl* p : f->params)
      pushNamesOf(p, out, true);
    if (inInitializer)
      pushLambdaNames(inInitializer, out, true);
    collectVisibleLocalAliases(body, nested->token, out, 0, element, true);
    for (size_t j = i; j-- > 0 && chain[j]->kind != NodeKind::FunctionDecl;)
    {
      parameters(chain[j]);
      out.enterFor(chain[j], j > 0 ? chain[j - 1] : d);
    }
  }
  if (!inBody)
    return;
  parameters(d);
  if (inside || d->kind == NodeKind::EnumDecl)
    out.enterFor(d, nullptr); // (d a class of the body itself, whose members a walk of it reaches)
}

auto GlobalScope::Impl::pushEnumeratorsBefore(const EnumDecl* e, const Decl* until, LocalStack& out) -> void
{
  if (!declaredInFunction(e))
    return;
  for (Decl* m : e->enumerators)
  {
    if (m == until)
      return;
    if (m->kind == NodeKind::EnumeratorDecl)
      out.push(static_cast<EnumeratorDecl*>(m)->name, m);
  }
}

auto GlobalScope::Impl::namesAround(Decl* d, const LambdaExpr* of) -> LocalStack
{
  LocalStack out(d);
  if (declaredInFunction(d))
  {
    pushEnclosingTemplateParams(d->parent, out);
    pushEnclosingLocals(d, out, true, of);
    out.around = d;
  }
  return out;
}

auto GlobalScope::Impl::pushInstanceParams(LocalStack& names, const Subst& instance) -> void
{
  const size_t around = names.mark();
  for (const Subst::Pair& p : instance.pairs)
  {
    if (!p.param || p.param->kind != NodeKind::TemplateParamDecl)
      continue;
    // (the parameter itself or, in a copy of the code, the one at its place: Subst::find)
    const auto itself = [&](const LocalStack::Item& item)
    { return item.decl && item.decl->kind == NodeKind::TemplateParamDecl && item.decl->token == p.param->token && item.decl->file == p.param->file; };
    if (std::none_of(names.items.begin(), names.items.begin() + around, itself))
      names.push(static_cast<TemplateParamDecl*>(p.param)->name, p.param);
  }
}

auto GlobalScope::Impl::putEnclosingLocals(const Decl* d, LocalStack& names) -> void
{
  if (!d || names.around == d || !declaredInFunction(d))
    return;
  LocalStack around = names.withoutLocals();
  pushEnclosingLocals(d, around, false);
  names.putAround(std::move(around));
  names.around = d;
}

// The classes that a block declares without defining them (`struct Support;`), each with the definition beside it in the block,
// which is of the same class: added to out.
static void classesDefinedBeside(const BlockStmt* block, std::vector<std::pair<ClassDecl*, ClassDecl*>>& out)
{
  std::vector<ClassDecl*> classes;
  for (Stmt* s : block->stmts)
    if (s && s->kind == NodeKind::DeclStmt)
      for (Decl* d : static_cast<DeclStmt*>(s)->decls)
        if (d->kind == NodeKind::ClassDecl && !(d->flags & DF_Friend) && static_cast<ClassDecl*>(d)->name.parts.size() == 1)
          classes.push_back(static_cast<ClassDecl*>(d));
  for (ClassDecl* c : classes)
    if (!c->isDefinition)
      if (auto it = std::find_if(classes.begin(), classes.end(), [&](ClassDecl* other)
          { return other->isDefinition && other->name.parts[0].symbol == c->name.parts[0].symbol; }); it != classes.end())
        out.push_back({c, *it});
}

auto GlobalScope::Impl::indexLocalTypes(Node* root, Scope* scope, FunctionDecl* f, std::vector<Scope*>* made) -> void
{
  // Every one there is, wherever an expression holds the lambda whose body declares it. Until 2026-12-24 the lambdas looked at
  // were those that calls, operators, casts and lists hold: a class declared in one of a capture's initializer, a new-expression,
  // a fold, a template argument or an array's bound was the program's class of its name, silently, or declared nowhere.
  std::vector<std::pair<ClassDecl*, ClassDecl*>> beside;
  forEachNode(root, [&](Node* n)
  {
    if (n->kind == NodeKind::BlockStmt)
      classesDefinedBeside(static_cast<BlockStmt*>(n), beside);
    if (n->kind != NodeKind::DeclStmt)
      return;
    for (Decl* d : static_cast<DeclStmt*>(n)->decls)
    {
      if ((d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl) || d->ownScope)
        continue;
      // (in a class that f declares, whose member function's body or member's initializer it is in: that class's scope)
      Scope* in = scope;
      for (Decl* p = d->parent; p && p != f; p = p->parent)
        if ((p->kind == NodeKind::ClassDecl || p->kind == NodeKind::EnumDecl) && p->ownScope)
        {
          in = p->ownScope;
          break;
        }
      Scope* own = indexLocalType(d, in);
      if (own && made)
        made->push_back(own);
      if (own && in == scope && f && f->name.parts.size() > 1)
      {
        std::lock_guard lock(deferredMutex);
        localTypesOfOutOfLine[f].push_back(own);
      }
    }
  });
  // The block's other declarations of the class are the same class: they name its scope.
  for (auto& [c, definition] : beside)
    c->ownScope = definition->ownScope;
}

auto GlobalScope::Impl::indexLocalType(Decl* d, Scope* scope) -> Scope*
{
  const NotedEntries none(nullptr); // (no scope lists it, so that sortEntries never comes to its names)
  Scope* own = nullptr;
  if (d->kind == NodeKind::ClassDecl)
  {
    auto* c = static_cast<ClassDecl*>(d);
    if (!c->isDefinition || c->name.parts.size() > 1 || (c->flags & DF_Friend))
      return nullptr;
    own = new Scope(ScopeKind::Class, scope, c, 1);
    own->templateParams = c->templateParams;
    for (const ClassDecl::Base& b : c->bases)
    {
      own->baseTypes.push_back(b.type);
      if (!(c->file && c->file->isImported))
        markThisInBaseClause(b.type, c, symThisType);
    }
    c->ownScope = own;
    // The class's name inside it (`bool operator<(const Key&) const`): the enclosing scope does
    // not have it.
    if (!c->name.empty())
      own->add(c->name.parts[0].symbol, c, own);
    indexDecls(c->members, own);
    for (Decl* a : c->absentMembers)
      if (uint32_t symbol = absentName(a); symbol != UINT32_MAX)
        own->absent.emplace(symbol, a);
  }
  else
  {
    auto* e = static_cast<EnumDecl*>(d);
    if (!e->isDefinition || e->name.parts.size() > 1)
      return nullptr;
    own = new Scope(ScopeKind::Enum, scope, e, 1);
    e->ownScope = own;
    for (Decl* en : e->enumerators)
      if (en->kind == NodeKind::EnumeratorDecl)
        own->add(static_cast<EnumeratorDecl*>(en)->name, en, nullptr);
    indexDecls(e->members, own);
  }
  ++scopes;
  return own;
}
