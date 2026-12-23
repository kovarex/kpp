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

auto GlobalScope::Impl::reportNoOwner(const Decl* d, const QualifiedName& name, Scope* context) -> void
{
  // (the first part of the qualifier that names nothing, as `n::Missing` of `void n::Missing::Inner::f() {...}`)
  QualifiedName qualifier = name;
  std::string written = name.global ? "::" : "";
  const LocalStack params(d);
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

auto GlobalScope::Impl::attachLocalTypes(Decl* d, Scope* scope) -> void
{
  // `void A::f() { struct Local { Inner i; }; }`, `const int A::size = [] { struct Local { Inner i; }; ... }();`: A's Inner
  // (until 2026-12-23 the namespace's in a variable's, silently).
  if (auto it = localTypesOfOutOfLine.find(d); it != localTypesOfOutOfLine.end())
    for (Scope* local : it->second)
      local->parent = scope;
}

auto GlobalScope::Impl::attachOutOfLine(std::vector<FunctionDecl*>& attached, std::vector<std::pair<FunctionDecl*, Scope*>>& ownerless) -> void
{
  for (auto& [f, context] : deferredFunctions)
  {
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
    bool member = l.scope && (l.scope->kind == ScopeKind::Class || l.scope->kind == ScopeKind::Enum);
    if (l.scope && (member || l.scope->kind == ScopeKind::Namespace))
    {
      checkDefinedAround(f, f->name, context, l.scope);
      attachLocalTypes(f, l.scope);
    }
    // A kpp enum's method defined outside the enum (`i32 Dir::code(i32 k) const {...}`) is its member as a class's is: its
    // declaration's `static` and the enum's `this` (owningClassOf). Until 2026-12-13 it was attached to nothing and
    // emitted as a free function, so a method's callers passed the value it was called on where its definition took its
    // first parameter (`d.code(3)` printed garbage for 21), silently, and whether a call declared it in every module
    // or one depended on which thread emitted first (kpp/enum_method_defined_after_the_enum_is_called_on_its_value).
    if (member)
    {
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
  std::erase_if(localTypesOfOutOfLine, [](const auto& entry) { return entry.first->kind == NodeKind::FunctionDecl; }); // (finishIndex attaches the variables)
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

// Calls each with the expressions and types that n writes itself: a declaration's, but not those of its members or of its
// function's body (its type, its parameters and template parameters, its bases, its conditions ...); a statement's, but not
// those of a statement in it (of what it declares, a label's values); or with n, an expression or a type.
template<typename Each>
static void forEachWritten(Node* n, const Each& each)
{
  if (!n)
    return;
  auto list = [&](Span<Expr*> written)
  {
    for (Expr* e : written)
      each(e);
  };
  auto declarations = [&](Span<Decl*> written)
  {
    for (Decl* d : written)
      forEachWritten(d, each);
  };
  auto name = [&](const QualifiedName& written) // (its template arguments: `template<> struct Row<N>`)
  {
    for (const NamePart& part : written.parts)
      for (Node* a : part.templateArgs)
        each(a);
  };
  if (n->kind > NodeKind::PackType && n->kind <= NodeKind::ImportDecl)
  {
    declarations(static_cast<Decl*>(n)->templateParams);
    each(static_cast<Decl*>(n)->when);
  }
  switch (n->kind)
  {
    case NodeKind::VariableDecl:
    {
      auto* v = static_cast<VariableDecl*>(n);
      name(v->name);
      each(v->type);
      each(v->init);
      each(v->bitfield);
      each(v->alignment);
      each(v->requiresClause);
      break;
    }
    case NodeKind::FunctionDecl:
    {
      auto* f = static_cast<FunctionDecl*>(n);
      name(f->name);
      each(f->returnType);
      each(f->trailingReturn);
      declarations(f->params);
      for (Expr* condition : {f->requiresClause, f->condition, f->explicitCondition, f->noexceptCondition, f->overrideCondition})
        each(condition);
      list(f->objectArgs);
      break;
    }
    case NodeKind::ParamDecl:
      each(static_cast<ParamDecl*>(n)->type);
      each(static_cast<ParamDecl*>(n)->defaultValue);
      break;
    case NodeKind::TemplateParamDecl:
      each(static_cast<TemplateParamDecl*>(n)->valueType);
      each(static_cast<TemplateParamDecl*>(n)->defaultArg);
      break;
    case NodeKind::ClassDecl:
    {
      auto* c = static_cast<ClassDecl*>(n);
      name(c->name);
      for (const ClassDecl::Base& b : c->bases)
        each(b.type);
      each(c->alignment);
      each(c->requiresClause);
      break;
    }
    case NodeKind::EnumDecl:
      each(static_cast<EnumDecl*>(n)->underlying);
      declarations(static_cast<EnumDecl*>(n)->enumerators);
      break;
    case NodeKind::EnumeratorDecl: each(static_cast<EnumeratorDecl*>(n)->value); break;
    case NodeKind::UsingAliasDecl: each(static_cast<UsingAliasDecl*>(n)->type); break;
    case NodeKind::UsingNameDecl: name(static_cast<UsingNameDecl*>(n)->name); break;
    case NodeKind::FriendDecl:
      each(static_cast<FriendDecl*>(n)->type);
      forEachWritten(static_cast<FriendDecl*>(n)->decl, each);
      break;
    case NodeKind::StaticAssertDecl:
      each(static_cast<StaticAssertDecl*>(n)->cond);
      each(static_cast<StaticAssertDecl*>(n)->message);
      break;
    case NodeKind::DeductionGuideDecl:
      declarations(static_cast<DeductionGuideDecl*>(n)->params);
      each(static_cast<DeductionGuideDecl*>(n)->target);
      each(static_cast<DeductionGuideDecl*>(n)->requiresClause);
      break;
    case NodeKind::ExplicitInstantiationDecl:
      each(static_cast<ExplicitInstantiationDecl*>(n)->type);
      each(static_cast<ExplicitInstantiationDecl*>(n)->variable);
      break;
    case NodeKind::DeclStmt: declarations(static_cast<DeclStmt*>(n)->decls); break;
    case NodeKind::CaseStmt:
      each(static_cast<CaseStmt*>(n)->value);
      each(static_cast<CaseStmt*>(n)->rangeEnd);
      list(static_cast<CaseStmt*>(n)->moreValues);
      break;
    case NodeKind::ExprStmt: each(static_cast<ExprStmt*>(n)->expr); break;
    case NodeKind::ReturnStmt: each(static_cast<ReturnStmt*>(n)->value); break;
    case NodeKind::AssertStmt: each(static_cast<AssertStmt*>(n)->cond); break;
    default: each(n); break; // (a statement or a declaration of another kind writes none itself: forEachLambda)
  }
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
            ++scopes;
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
            indexLambdaBodies(static_cast<EnumeratorDecl*>(en)->value, own);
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
  // Until 2026-12-24 only the lambdas of a variable's initializer and of a parameter's default argument: a class declared
  // in the body of one in an alias, a base class, a default template argument, an alignas ... was the program's class of
  // its name.
  forEachWritten(d, [&](Node* written) { indexLambdaBodies(written, scope); });
}

auto GlobalScope::Impl::indexLambdaBodies(Node* e, Scope* scope, const Subst* instance) -> void
{
  // A lambda with a function of its own (LambdaExpr::ownFunction: a global's or a member's initializer, a default argument,
  // an enumerator's value): the classes and enumerations of its body, as a function's body has them indexed (the function
  // its declarations belong to). Until 2026-12-01 none was: a class its body declared was only declared to every use, or
  // the program's class of its name where there was one.
  forEachLambda(e, [&](LambdaExpr* l)
  {
    if (!l->body)
      return;
    // (or of its body's, which a copy typed apart of one written in a function has: InstanceCopier::makeBodyFunction)
    auto* own = static_cast<FunctionDecl*>(l->ownFunction ? l->ownFunction : l->templateParams.empty() ? l->bodyFunction : nullptr);
    if (!own)
    {
      // In a function's code, a copy of which is typed apart. (The function's own lambdas: indexLocalTypes; what is indexed
      // already stays.)
      for (Decl* d = l->closure ? l->closure->parent : nullptr; d; d = d->parent)
        if (d->kind == NodeKind::FunctionDecl)
          return indexLocalTypes(l->body, scope, static_cast<FunctionDecl*>(d));
      return;
    }
    // (`struct Box { T a = T(7); };` in Holder<T>'s member default: Holder<i16>'s T. Once: a private copy of the initializer keeps
    // its closures, which other threads read, GlobalScope::privateInitializer.)
    if (instance && !instance->empty() && !(own->attributes & ATTR_InstanceCopy))
    {
      own->attributes |= ATTR_InstanceCopy;
      recordInstanceSubst(own, *instance);
      // (which their names tell, as those of a function's instance. Until 2026-12-24 not: `struct Own { T v; };` in a
      // lambda of a class template's member default had one name in all instances, so one function served them all,
      // silently: a static member function of Own, or `sizeOf(Own())` of a function template)
      own->instanceMark = instanceMarkOf(*instance);
    }
    indexLocalTypes(l->body, scope, own);
  });
}

auto GlobalScope::Impl::indexFunctionLocalTypes(FunctionDecl* f, Scope* scope) -> void
{
  if (f->body)
    indexLocalTypes(f->body, scope, f);
  // (a constructor initializer's lambda is the constructor's, as one in its body is: parser.cpp's ctorInits)
  for (const FunctionDecl::CtorInit& init : f->ctorInits)
    for (Expr* a : init.args)
      forEachLambda(a, [&](LambdaExpr* l) { indexLocalTypes(l->body, scope, f); });
  forEachWritten(f, [&](Node* written) { indexLambdaBodies(written, scope); });
}

auto GlobalScope::Impl::indexLambdaInstance(LambdaExpr* l, Scope* scope, const Subst& args) -> void
{
  // (Until 2026-12-23 no instance's were indexed: a class was only declared to every use there, and an unnamed enumeration ended the
  // compiler.)
  if (!l->bodyFunction)
    return;
  auto* own = static_cast<FunctionDecl*>(l->bodyFunction);
  own->instanceMark = instanceMarkOf(args);
  recordInstanceSubst(own, args);
  indexLocalTypes(l->body, scope, own);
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
  const LambdaExpr* l = static_cast<ClassDecl*>(context)->lambda;
  for (const EmittedLambda* e = EmittedLambda::innermost; e; e = e->around)
    if (e->lambda->closure == context)
    {
      l = e->lambda;
      break;
    }
  if (!l)
    return;
  pushLambdaNames(l, at, out);
  if (l->body && l->body->token < at)
    collectVisibleLocalAliases(l->body, at, out);
}

auto GlobalScope::Impl::pushLambdaNames(const LambdaExpr* l, uint32_t at, LocalStack& out, bool variables) -> void
{
  // Until 2026-12-24 a declaration in the body of a lambda outside any function did not see them, silently: `X y = x;` in
  // `i32 made = []<typename X>(X x) { ... }(1);` was of the program's X, where there was one, `i32 cells[N];` of its constant N.
  for (Decl* p : l->templateParams)
    if (p->token < at)
      out.push(static_cast<TemplateParamDecl*>(p)->name, p);
  if (!l->body || l->body->token > at)
    return;
  for (const LambdaCapture& capture : l->captures)
    if (capture.decl && (variables || out.find(capture.symbol)))
      out.push(capture.symbol, capture.decl);
  for (Decl* p : l->params)
    pushNamesOf(p, out, variables);
}

auto GlobalScope::Impl::initializerLambdaAround(FunctionDecl* f, uint32_t at) -> LambdaExpr*
{
  LambdaExpr* around = nullptr;
  if (f && !(f->body && f->body->token <= at))
    for (const FunctionDecl::CtorInit& init : f->ctorInits)
      for (Expr* a : init.args)
        forEachLambda(a, [&](LambdaExpr* l)
        {
          if (!around && l->body && l->body->kind == NodeKind::BlockStmt && l->token <= at && at <= static_cast<BlockStmt*>(l->body)->endToken)
            around = l;
        });
  return around;
}

auto GlobalScope::Impl::collectInitializerLambdaAliases(FunctionDecl* f, uint32_t at, LocalStack& out, uint32_t element, bool variables) -> bool
{
  LambdaExpr* l = initializerLambdaAround(f, at);
  if (!l)
    return false;
  pushLambdaNames(l, at, out, variables);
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

// each(symbol) for the names of a parameter, a template parameter or a variable (of structured bindings all of theirs).
template<typename Each> static auto forEachNameOf(Decl* d, const Each& each) -> void
{
  if (!d)
    return;
  if (d->kind == NodeKind::ParamDecl)
    each(static_cast<ParamDecl*>(d)->name);
  else if (d->kind == NodeKind::TemplateParamDecl)
    each(static_cast<TemplateParamDecl*>(d)->name);
  else if (d->kind == NodeKind::VariableDecl)
  {
    auto* v = static_cast<VariableDecl*>(d);
    if (!v->name.empty())
      each(v->name.last().symbol);
    for (Expr* b : v->structuredBindings)
      each(static_cast<NameExpr*>(b)->name.parts[0].symbol);
  }
}

auto GlobalScope::Impl::pushNamesOf(Decl* d, LocalStack& out, bool variables) -> void
{
  forEachNameOf(d, [&](uint32_t symbol)
  {
    if (variables || out.find(symbol))
      out.push(symbol, d);
  });
}

auto GlobalScope::Impl::hidesAName(Decl* d, const LocalStack& around) -> bool
{
  bool hides = false;
  forEachNameOf(d, [&](uint32_t symbol) { hides = hides || around.find(symbol); });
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
  auto declared = [&](Stmt* st)
  {
    if (st && st->kind == NodeKind::DeclStmt)
      for (Decl* d : static_cast<DeclStmt*>(st)->decls)
        if (d->endToken && d->endToken <= at)
        {
          if (d->kind != NodeKind::VariableDecl || (d->flags & DF_Typedef))
            pushVisibleLocalAlias(d, out);
          else
            pushNamesOf(d, out, variables);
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
  // The body of a lambda in the statement's own expressions (an initializer, an argument, a condition) that `at` is in:
  // what it declares before `at` is seen there too, after what is declared around the lambda, as a function's body
  // declares it (its classes indexed with the body: indexLocalTypes). Until 2026-12-01 none was, so `Box box;` in a
  // lambda whose body declares `struct Box` was of the program's Box, which the lookup found instead, silently: its
  // layout, its members and their default initializers (a lambda's aliases had the walk's own, convertType). After the lambda's
  // own template parameters: until 2026-12-23 none were seen, and in `[]<typename T>() { using C = Traits<T>; using Made =
  // C::Made; Made x; }` x had the general Traits's Made for every T, silently (Cycles' AttributeConverter).
  auto lambdaBodies = [&](Node* e)
  {
    // (One in a class or an enumeration that the statement declares has a function of its own, LambdaExpr::ownFunction.)
    bool found = false;
    forEachWritten(e, [&](Node* written)
    {
      forEachLambda(written, [&](LambdaExpr* l)
      {
        if (!l->body || l->body->kind != NodeKind::BlockStmt || at > static_cast<BlockStmt*>(l->body)->endToken)
          return;
        pushLambdaNames(l, at, out, variables); // (from its header on, whose parameters' types name them)
        if (l->body->token <= at)
        {
          inner(l->body);
          found = true;
        }
      });
    });
    return found;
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
        condition(i->cond);
        inner(branch);
      }
      else
      {
        lambdaBodies(i->init);
        lambdaBodies(i->cond);
      }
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
      {
        lambdaBodies(f->init);
        lambdaBodies(f->cond);
        lambdaBodies(f->step);
      }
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
        lambdaBodies(f->range);
      break;
    }
    case NodeKind::ForConstexprStmt:
    {
      // In one element's copy of the body: that copy, whose classes the name sees, or the one that holds the nested loop whose
      // element's copy it is in. (Not in one, the bodies are not looked at: until 2026-12-24 a thread that walked a member
      // function of a class of the body as written read them while the loop's walk set them, and kpp crashed, once in some
      // thousand builds.)
      auto* f = static_cast<ForConstexprStmt*>(s);
      Stmt* body = f->body;
      const Span<Stmt*> bodies = element ? elementBodiesOf(f) : Span<Stmt*>{};
      auto indexIn = [&](const ForConstexprStmt* loop, size_t count) // (count: in none)
      {
        size_t i = 0;
        while (i < count && elementMarkOf(loop->elementMark, i) != element)
          ++i;
        return i;
      };
      if (const size_t i = indexIn(f, bodies.size()); i < bodies.size())
        body = bodies[i];
      else
        for (Stmt* each : bodies)
          forEachNode(each, [&](Node* n)
          {
            if (n->kind != NodeKind::ForConstexprStmt)
              return;
            auto* nested = static_cast<ForConstexprStmt*>(n);
            if (const size_t count = elementBodiesOf(nested).size(); indexIn(nested, count) < count)
              body = each;
          });
      if (!body || body->token > at)
      {
        lambdaBodies(f->list);
        break;
      }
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
        lambdaBodies(static_cast<WhileStmt*>(s)->cond);
      break;
    case NodeKind::DoStmt:
      if (!lambdaBodies(static_cast<DoStmt*>(s)->cond)) // (the condition after the body; a call's token is its `(`)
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
      {
        lambdaBodies(w->init);
        lambdaBodies(w->cond);
      }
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
    default: lambdaBodies(s); break;
  }
}

auto GlobalScope::Impl::pushEnclosingLocals(const Decl* d, LocalStack& out) -> void
{
  if (!d)
    return;
  std::vector<Decl*> chain; // the declarations around d, the innermost first
  for (Decl* p = d->parent; p && p->kind != NodeKind::NamespaceDecl; p = p->parent)
    chain.push_back(p);
  uint32_t element = elementMarkAround(d);
  // (a class the walk of a body enters: its members find the class's own before the locals below its frame; a lambda's
  // closure is none, its body sees the function's locals first, Walker::walkDecl)
  auto frame = [&](const Decl* c)
  {
    if (c->kind == NodeKind::ClassDecl && c->ownScope && !static_cast<const ClassDecl*>(c)->isClosure)
      out.classFrames.push_back({out.mark(), c->ownScope});
  };
  // (a lambda's own template parameters, for its parameters' types: declContextFor)
  auto around = [&](const Decl* c)
  {
    frame(c);
    if (c->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(c)->isClosure)
      for (Decl* p : c->templateParams)
        out.push(static_cast<TemplateParamDecl*>(p)->name, p);
  };
  bool inBody = false;
  for (size_t i = chain.size(); i-- > 0;)
  {
    // (a lambda's body declares for the function it is written in, LambdaExpr::ownFunction)
    if (chain[i]->kind != NodeKind::FunctionDecl)
      continue;
    auto* f = static_cast<FunctionDecl*>(chain[i]);
    const Decl* nested = i > 0 ? chain[i - 1] : d; // the declaration in f's body that holds d
    const bool ofBody = f->body && f->body->token <= nested->token;
    if ((f->endToken && nested->token >= f->endToken) || (!ofBody && !initializerLambdaAround(f, nested->token)))
      continue; // (a lambda's in a default argument)
    inBody = true;
    if (ofBody && f->ofLambda)
      pushLambdaNames(f->ofLambda, nested->token, out, true);
    for (Decl* p : f->params)
      pushNamesOf(p, out, true);
    if (ofBody)
      collectVisibleLocalAliases(f->body, nested->token, out, 0, element, true);
    else
      collectInitializerLambdaAliases(f, nested->token, out, element, true);
    for (size_t j = i; j-- > 0 && chain[j]->kind != NodeKind::FunctionDecl;)
      around(chain[j]);
  }
  if (inBody)
    frame(d); // (d a class of the body itself, whose members a walk of it reaches)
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

auto GlobalScope::Impl::namesAround(Decl* d) -> LocalStack
{
  LocalStack out(d);
  if (declaredInFunction(d))
  {
    pushEnclosingTemplateParams(d->parent, out);
    pushEnclosingLocals(d, out);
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

auto GlobalScope::Impl::indexLocalTypes(Stmt* s, Scope* scope, FunctionDecl* f, std::unordered_map<uint32_t, std::vector<ClassDecl*>>* forward) -> void
{
  if (!s)
    return;
  std::unordered_map<uint32_t, std::vector<ClassDecl*>> declaredAhead; // `struct Support;` before its definition
  if (!forward)
    forward = &declaredAhead;
  auto indexLocalTypes = [&](Stmt* inner, Scope* sc, FunctionDecl* fn) { this->indexLocalTypes(inner, sc, fn, forward); };
  // The lambdas of a statement's own expressions (a condition, a loop's step and range): their bodies' classes and enums
  // are the function's too. Until 2026-12-01 only those of a declaration's initializer, an expression statement and a
  // return were indexed, so a class declared in a lambda called in a `while` condition was the program's of its name.
  auto lambdasOf = [&](Node* e)
  { forEachWritten(e, [&](Node* written) { forEachLambda(written, [&](LambdaExpr* l) { indexLocalTypes(l->body, scope, f); }); }); };
  switch (s->kind)
  {
    case NodeKind::BlockStmt:
      for (Stmt* inner : static_cast<BlockStmt*>(s)->stmts)
        indexLocalTypes(inner, scope, f);
      break;
    case NodeKind::DeclStmt:
      for (Decl* d : static_cast<DeclStmt*>(s)->decls)
      {
        if (d->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(d)->isDefinition && static_cast<ClassDecl*>(d)->name.parts.size() == 1 &&
            !(d->flags & DF_Friend))
          (*forward)[static_cast<ClassDecl*>(d)->name.parts[0].symbol].push_back(static_cast<ClassDecl*>(d));
        Scope* own = (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl) && !d->ownScope ? indexLocalType(d, scope) : nullptr;
        // The body's earlier declarations of the class are the same class: they name its scope.
        if (own && d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->name.parts.size() == 1)
          if (auto it = forward->find(static_cast<ClassDecl*>(d)->name.parts[0].symbol); it != forward->end())
          {
            for (ClassDecl* ahead : it->second)
              ahead->ownScope = own;
            forward->erase(it);
          }
        // (f the function that a lambda's body in a variable's initializer has: the variable's code, LambdaExpr::ownFunction)
        auto* v = f->parent && f->parent->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(f->parent) : nullptr;
        if (own && (f->name.parts.size() > 1 || (v && v->name.parts.size() > 1)))
        {
          std::lock_guard lock(deferredMutex);
          localTypesOfOutOfLine[f->name.parts.size() > 1 ? static_cast<Decl*>(f) : v].push_back(own);
        }
        lambdasOf(d);
      }
      break;
    case NodeKind::IfStmt:
    {
      auto* i = static_cast<IfStmt*>(s);
      indexLocalTypes(i->init, scope, f);
      lambdasOf(i->cond);
      indexLocalTypes(i->then, scope, f);
      indexLocalTypes(i->else_, scope, f);
      break;
    }
    case NodeKind::ForStmt:
      indexLocalTypes(static_cast<ForStmt*>(s)->init, scope, f);
      lambdasOf(static_cast<ForStmt*>(s)->cond);
      lambdasOf(static_cast<ForStmt*>(s)->step);
      indexLocalTypes(static_cast<ForStmt*>(s)->body, scope, f);
      break;
    case NodeKind::RangeForStmt:
      lambdasOf(static_cast<RangeForStmt*>(s)->range);
      indexLocalTypes(static_cast<RangeForStmt*>(s)->body, scope, f);
      break;
    case NodeKind::ForConstexprStmt:
      lambdasOf(static_cast<ForConstexprStmt*>(s)->list);
      indexLocalTypes(static_cast<ForConstexprStmt*>(s)->body, scope, f);
      break;
    case NodeKind::WhileStmt:
      lambdasOf(static_cast<WhileStmt*>(s)->cond);
      indexLocalTypes(static_cast<WhileStmt*>(s)->body, scope, f);
      break;
    case NodeKind::DoStmt:
      indexLocalTypes(static_cast<DoStmt*>(s)->body, scope, f);
      lambdasOf(static_cast<DoStmt*>(s)->cond);
      break;
    case NodeKind::SwitchStmt:
      indexLocalTypes(static_cast<SwitchStmt*>(s)->init, scope, f);
      lambdasOf(static_cast<SwitchStmt*>(s)->cond);
      indexLocalTypes(static_cast<SwitchStmt*>(s)->body, scope, f);
      break;
    case NodeKind::TryStmt:
    {
      auto* t = static_cast<TryStmt*>(s);
      indexLocalTypes(t->body, scope, f);
      for (const TryStmt::Handler& h : t->handlers)
        indexLocalTypes(h.body, scope, f);
      break;
    }
    default: lambdasOf(s); break;
  }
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
